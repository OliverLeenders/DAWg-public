#include "TestUtils.h"
#include "dawg/AnalogTables.h"
#include "dawg/AudioSource.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/LadderTables.h"
#include "dawg/Model.h"
#include "dawg/NodeRegistry.h"
#include "dawg/VarUtils.h"
#include "dawg/VoicedTables.h"
#include "dawg/Vowels.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <span>
#include <vector>

using namespace dawg;
using namespace dawg::wavetable;
using Catch::Matchers::WithinAbs;

// Drawn and table waveforms (docs/design/voice-instrument-roadmap.md, A7).

namespace
{
constexpr double twoPi = 2.0 * std::numbers::pi;

// One cycle of a sum of sines, harmonic n at amplitude amplitude(n).
template <typename Amplitude>
[[nodiscard]] std::vector<float> cycle (int harmonics, Amplitude amplitude, int length = frameLength)
{
    std::vector<float> result (static_cast<size_t> (length));

    for (int i = 0; i < length; ++i)
        for (int n = 1; n <= harmonics; ++n)
            result[static_cast<size_t> (i)] += static_cast<float> (
                amplitude (n) * std::sin (twoPi * n * static_cast<double> (i) / static_cast<double> (length)));

    return result;
}

// The magnitude of each harmonic of a stored cycle.
[[nodiscard]] std::vector<double> harmonicsOf (const float* samples)
{
    const juce::dsp::FFT fft (11);
    std::vector<float> data (2 * frameLength);
    std::copy_n (samples, frameLength, data.begin());
    fft.performFrequencyOnlyForwardTransform (data.data(), true);
    std::vector<double> result (frameLength / 2);

    for (size_t k = 0; k < result.size(); ++k)
        result[k] = static_cast<double> (data[k]) * 2.0 / frameLength;

    return result;
}

// A WAV file with an optional 'clm ' chunk before its samples.
[[nodiscard]] juce::File wavWithChunk (const juce::String& name, const juce::String& clm)
{
    juce::MemoryOutputStream body;
    body.write ("WAVE", 4);
    body.write ("fmt ", 4);
    body.writeInt (16);
    body.writeShort (1);   // PCM
    body.writeShort (1);   // mono
    body.writeInt (48000); // rate
    body.writeInt (96000); // bytes a second
    body.writeShort (2);   // block align
    body.writeShort (16);  // bits

    if (clm.isNotEmpty())
    {
        body.write ("clm ", 4);
        const auto text = clm.toStdString();
        body.writeInt (static_cast<int> (text.size()));
        body.write (text.data(), text.size());

        if (text.size() % 2 != 0)
            body.writeByte (0);
    }

    body.write ("data", 4);
    body.writeInt (4);
    body.writeInt (0);

    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    juce::FileOutputStream out (file);
    out.setPosition (0);
    out.truncate();
    out.write ("RIFF", 4);
    out.writeInt (static_cast<int> (body.getDataSize()));
    out.write (body.getData(), body.getDataSize());
    return file;
}
} // namespace

TEST_CASE ("a built table keeps a sine at every level", "[wavetable]")
{
    const auto sine = cycle (1, [] (int) { return 1.0; });
    const auto table = build (sine, false);
    REQUIRE (table->frames == 1);

    for (int level = 0; level < levelCount; ++level)
    {
        const auto* stored = table->cycle (0, level);
        auto error = 0.0f;

        for (size_t i = 0; i < sine.size(); ++i)
            error = std::max (error, std::abs (stored[i] - sine[i]));

        INFO ("level " << level);
        CHECK (error < 1.0e-4f);
        CHECK_THAT (stored[frameLength], WithinAbs (stored[0], 1.0e-6)); // the guard sample
    }
}

TEST_CASE ("each level keeps only its harmonics, without DC", "[wavetable]")
{
    // A saw with every harmonic up to 1000, offset by 0.5.
    auto saw = cycle (1000, [] (int n) { return 1.0 / n; });

    for (auto& sample : saw)
        sample += 0.5f;

    const auto table = build (saw, false);

    for (int level = 0; level < levelCount; ++level)
    {
        const auto kept = topHarmonics >> level;
        const auto magnitudes = harmonicsOf (table->cycle (0, level));
        INFO ("level " << level);
        CHECK (magnitudes[0] < 1.0e-4);
        CHECK_THAT (magnitudes[static_cast<size_t> (kept)], WithinAbs (1.0 / kept, 1.0e-4));

        auto above = 0.0;

        for (size_t k = static_cast<size_t> (kept) + 1; k < magnitudes.size(); ++k)
            above = std::max (above, magnitudes[k]);

        CHECK (above < 1.0e-4);
    }
}

TEST_CASE ("the level keeps every harmonic from folding below 18 kHz", "[wavetable]")
{
    for (const auto rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (auto frequency = 20.0; frequency < 12000.0; frequency *= 1.13)
        {
            const auto step = frequency / rate;
            const auto level = levelFor (step, rate);
            const auto top = static_cast<double> (topHarmonics >> level) * frequency;
            INFO (rate << " Hz, " << frequency << " Hz: level " << level);

            // Folded back, the top harmonic lands above 18 kHz (or stays below Nyquist).
            if (level < levelCount - 1)
                CHECK ((top <= rate / 2.0 || rate - top >= 18000.0 - 1.0e-6));

            // And the level above it would not: no harmonic is dropped that could have stayed.
            if (level > 0)
            {
                const auto brighter = 2.0 * top;
                CHECK ((brighter > rate / 2.0 && rate - brighter < 18000.0));
            }
        }
    }
}

TEST_CASE ("reading a table interpolates between frames and samples", "[wavetable]")
{
    // A sine and its inverse: halfway, they cancel.
    auto cycles = cycle (1, [] (int) { return 1.0; });
    const auto first = cycles;

    for (const auto sample : first)
        cycles.push_back (-sample);

    const auto table = build (cycles, false);
    REQUIRE (table->frames == 2);

    for (const auto phase : { 0.1, 0.25, 0.6, 0.99999 })
    {
        const auto expected = std::sin (twoPi * phase);
        CHECK_THAT (read (*table, 0, 0.0, phase), WithinAbs (expected, 1.0e-3));
        CHECK_THAT (read (*table, 0, 1.0, phase), WithinAbs (-expected, 1.0e-3));
        CHECK_THAT (read (*table, 0, 0.5, phase), WithinAbs (0.0, 1.0e-6));
    }
}

namespace
{
// How many frames each built-in table has: the ladder tables and Folded sine need more, and Analog waves has 61.
[[nodiscard]] size_t framesOf (int builtin)
{
    constexpr std::array<size_t, builtinNames.size()> frames { 64, 64, 64, 64, 64, 64, 128, 128, 61, 64, 64, 128 };
    return frames.at (static_cast<size_t> (builtin));
}
} // namespace

TEST_CASE ("built-in tables and drawn cycles become cycles", "[wavetable]")
{
    for (int builtin = 0; std::cmp_less (builtin, builtinNames.size()); ++builtin)
    {
        Recipe recipe;
        recipe.kind = Kind::builtin;
        recipe.builtin = builtin;
        const auto cycles = cyclesOf (recipe);
        const auto frames = framesOf (builtin);
        CHECK (cycles.size() == frames * static_cast<size_t> (frameLength));

        const auto table = build (cycles, true);
        CHECK (std::cmp_equal (table->frames, frames));
    }

    // No curve is the LFO's sine.
    Recipe drawn;
    const auto sine = cyclesOf (drawn);
    REQUIRE (sine.size() == static_cast<size_t> (frameLength));
    CHECK_THAT (sine[frameLength / 4], WithinAbs (1.0, 1.0e-3));
    CHECK_THAT (sine[frameLength * 3 / 4], WithinAbs (-1.0, 1.0e-3));

    // A drawn ramp from -1 to 1.
    drawn.curve = { { 0, -1.0 }, { modulationShapeTicks, 1.0 } };
    const auto ramp = cyclesOf (drawn);
    CHECK_THAT (ramp[0], WithinAbs (-1.0, 1.0e-6));
    CHECK_THAT (ramp[frameLength / 2], WithinAbs (0.0, 1.0e-6));
}

namespace
{
// A harmonic's level in a cycle.
template <typename Value>
[[nodiscard]] double harmonicOf (std::span<const Value> cycle, int harmonic)
{
    std::complex<double> sum;

    for (size_t i = 0; i < cycle.size(); ++i)
        sum += static_cast<double> (cycle[i])
               * std::polar (1.0, -juce::MathConstants<double>::twoPi * harmonic * static_cast<double> (i)
                                      / static_cast<double> (cycle.size()));

    return 2.0 * std::abs (sum) / static_cast<double> (cycle.size());
}

// The loudest of some harmonics.
[[nodiscard]] int loudest (std::span<const float> cycle, int from, int to)
{
    auto best = from;

    for (int n = from; n <= to; ++n)
        if (harmonicOf (cycle, n) > harmonicOf (cycle, best))
            best = n;

    return best;
}
} // namespace

TEST_CASE ("the Vowels table has the Formant node's vowels, and Growl's mouth opens and shuts", "[wavetable]")
{
    const auto frameOf = [] (const std::vector<float>& cycles, int frame)
    { return std::span (cycles).subspan (static_cast<size_t> (frame) * frameLength, frameLength); };

    // One frame for each vowel. At 82 Hz their first formants are the harmonics next to these.
    const auto voice = vowelCycles (5);
    REQUIRE (voice.size() == size_t { 5 } * frameLength);

    for (int v = 0; v < 5; ++v)
    {
        INFO ("vowel " << v);
        const auto expected = vowels[static_cast<size_t> (v)].frequencies[0] / 82.0;
        CHECK_THAT (static_cast<double> (loudest (frameOf (voice, v), 2, 12)), WithinAbs (expected, 0.6));
    }

    // "ee", "o", "a", "e", "ee": the first formant rises to the middle and falls again, at 65 Hz. The source
    // falls with frequency, which can bring the harmonic below a formant to the front.
    const auto growl = growlCycles (5);
    REQUIRE (growl.size() == size_t { 5 } * frameLength);
    const std::array firsts { 270.0, 380.0, 780.0, 480.0, 300.0 };

    for (int f = 0; f < 5; ++f)
    {
        INFO ("frame " << f);
        CHECK_THAT (static_cast<double> (loudest (frameOf (growl, f), 3, 14)),
                    WithinAbs (firsts[static_cast<size_t> (f)] / 65.406, 1.2));
    }
}

TEST_CASE ("the Growl and Vowels tables are as loud in every frame, and move without a jump", "[wavetable]")
{
    for (const auto& cycles : { growlCycles (64), vowelCycles (64) })
    {
        const auto levelOf = [] (std::span<const float> values)
        {
            auto sum = 0.0;

            for (const auto value : values)
                sum += static_cast<double> (value) * static_cast<double> (value);

            return std::sqrt (sum / static_cast<double> (values.size()));
        };

        for (size_t f = 0; f < 64; ++f)
        {
            INFO ("frame " << f);
            const auto frame = std::span (cycles).subspan (f * frameLength, frameLength);
            CHECK_THAT (levelOf (frame), WithinAbs (1.0, 0.02));

            // What a Position between two frames plays keeps its level: the two don't cancel.
            if (f < 63)
            {
                const auto next = std::span (cycles).subspan ((f + 1) * frameLength, frameLength);
                std::vector<float> between (frameLength);

                for (size_t i = 0; i < between.size(); ++i)
                    between[i] = 0.5f * (frame[i] + next[i]);

                CHECK (levelOf (between) > 0.93);
            }
        }
    }
}

TEST_CASE ("a quiet ladder table's cycle is the saw through the ladder's formula", "[wavetable][ladder]")
{
    constexpr double quiet = 0.001;
    const auto cutoff = GENERATE (3.0, 20.0, 80.0);
    INFO ("cutoff at harmonic " << cutoff);
    const auto cycle = ladderCycle (cutoff, { 2.6, quiet }, frameLength);
    std::vector<double> saw (cycle.size());

    for (size_t i = 0; i < saw.size(); ++i)
        saw[i] = quiet * analogSaw (static_cast<double> (i) / static_cast<double> (saw.size()));

    const std::span<const double> output { cycle };
    const std::span<const double> input { saw };

    // Up to two octaves above the cutoff, but not where the saw itself has next to nothing.
    for (int n = 1; n <= std::min (static_cast<int> (4.0 * cutoff), 90); ++n)
    {
        const std::complex<double> s { 1.0, n / cutoff };
        const auto expected = 1.0 / std::abs (s * s * s * s + 2.6);
        INFO ("harmonic " << n);
        CHECK_THAT (juce::Decibels::gainToDecibels (harmonicOf (output, n) / harmonicOf (input, n) / expected),
                    WithinAbs (0.0, 0.1));
    }
}

TEST_CASE ("a ladder table is solved finely enough, and long enough to repeat", "[wavetable][ladder]")
{
    const auto settings = GENERATE (ladderSweep, drivenLadder);
    const auto cutoff = GENERATE (2.0, 20.0, 100.0);
    INFO ("resonance " << settings.resonance << ", cutoff at harmonic " << cutoff);
    const auto cycle = ladderCycle (cutoff, settings, frameLength);
    const auto finer = ladderCycle (cutoff, settings, 4 * frameLength);
    const std::span<const double> coarseView { cycle };
    const std::span<const double> finerView { finer };
    const auto fundamental = harmonicOf (finerView, 1);

    for (int n = 1; n <= 150; ++n)
    {
        const auto expected = harmonicOf (finerView, n);

        if (expected < 0.001 * fundamental)
            continue;

        INFO ("harmonic " << n);
        CHECK_THAT (juce::Decibels::gainToDecibels (harmonicOf (coarseView, n) / expected), WithinAbs (0.0, 0.1));
    }

    // Its end leads into its start.
    auto steepest = 0.0;

    for (size_t i = 1; i < cycle.size(); ++i)
        steepest = std::max (steepest, std::abs (cycle[i] - cycle[i - 1]));

    CHECK (std::abs (cycle.front() - cycle.back()) <= steepest);
}

TEST_CASE ("the ladder tables open with Position, without a jump", "[wavetable][ladder]")
{
    const auto settings = GENERATE (ladderSweep, drivenLadder);
    INFO ("resonance " << settings.resonance);
    const auto cycles = ladderCycles (128, settings);
    REQUIRE (cycles.size() == size_t { 128 } * frameLength);
    const auto frameOf = [&] (const std::vector<float>& values, size_t frame)
    { return std::span<const float> (values).subspan (frame * frameLength, frameLength); };
    const auto levelOf = [] (std::span<const float> values)
    {
        auto sum = 0.0;

        for (const auto value : values)
            sum += static_cast<double> (value) * static_cast<double> (value);

        return std::sqrt (sum / static_cast<double> (values.size()));
    };

    // Brighter with every seventh of the way, and closed at first.
    const auto brightnessOf = [&] (size_t frame)
    {
        auto high = 0.0;

        for (int n = 3; n <= 160; ++n)
            high += std::pow (n * harmonicOf (frameOf (cycles, frame), n), 2.0);

        return std::sqrt (high) / harmonicOf (frameOf (cycles, frame), 1);
    };

    CHECK (harmonicOf (frameOf (cycles, 0), 20) < 0.001 * harmonicOf (frameOf (cycles, 0), 1));

    for (size_t f = 18; f < 128; f += 18)
    {
        INFO ("frame " << f);
        CHECK (brightnessOf (f) > 1.1 * brightnessOf (f - 18));
    }

    for (size_t f = 0; f < 127; ++f)
    {
        INFO ("frame " << f);
        const auto here = frameOf (cycles, f);
        const auto next = frameOf (cycles, f + 1);
        std::vector<float> between (frameLength);

        for (size_t i = 0; i < between.size(); ++i)
            between[i] = 0.5f * (here[i] + next[i]);

        CHECK_THAT (levelOf (between) / (0.5 * (levelOf (here) + levelOf (next))), WithinAbs (1.0, 0.01));
    }
}

namespace
{
[[nodiscard]] std::span<const float> frameIn (const std::vector<float>& cycles, size_t frame)
{
    return std::span (cycles).subspan (frame * frameLength, frameLength);
}

[[nodiscard]] double rmsOf (std::span<const float> values)
{
    auto sum = 0.0;

    for (const auto value : values)
        sum += static_cast<double> (value) * static_cast<double> (value);

    return std::sqrt (sum / static_cast<double> (values.size()));
}

// The share of a cycle that lies above the middle between its lowest and highest value.
template <typename Value>
[[nodiscard]] double widthOf (std::span<const Value> cycle)
{
    const auto [low, high] = std::ranges::minmax (cycle);
    const auto middle = 0.5 * (static_cast<double> (low) + static_cast<double> (high));
    const auto above =
        std::ranges::count_if (cycle, [middle] (Value value) { return static_cast<double> (value) > middle; });
    return static_cast<double> (above) / static_cast<double> (cycle.size());
}
} // namespace

TEST_CASE ("the analog wave tables move without a jump", "[wavetable][analog]")
{
    struct Case
    {
        const char* name;
        std::vector<float> cycles;
        bool even; // every frame equally loud
    };

    const std::array cases { Case { "Analog waves", analogWaveCycles (analogWaveFrames), true },
                             Case { "Chopped saw", choppedSawCycles (64), false },
                             Case { "Acid square", acidSquareCycles (64), true },
                             Case { "Folded sine", foldedSineCycles (128), true } };

    for (const auto& [name, cycles, even] : cases)
    {
        const auto frames = cycles.size() / frameLength;

        for (size_t f = 0; f + 1 < frames; ++f)
        {
            INFO (name << ", frame " << f);
            const auto here = frameIn (cycles, f);
            const auto next = frameIn (cycles, f + 1);

            if (even)
                CHECK_THAT (rmsOf (here), WithinAbs (1.0, 0.001));

            // Halfway between two frames the level is about theirs: the two don't cancel.
            std::vector<float> between (frameLength);

            for (size_t i = 0; i < between.size(); ++i)
                between[i] = 0.5f * (here[i] + next[i]);

            CHECK_THAT (rmsOf (between) / (0.5 * (rmsOf (here) + rmsOf (next))), WithinAbs (1.0, 0.03));
        }
    }
}

TEST_CASE ("Analog waves has its six waves a fifth of the way apart", "[wavetable][analog]")
{
    const auto cycles = analogWaveCycles (analogWaveFrames);
    const auto wave = [&] (size_t index) { return frameIn (cycles, 12 * index); };

    // The triangle is the only one without a step where the cycle starts again.
    const auto stepOf = [] (std::span<const float> cycle)
    { return static_cast<double> (std::abs (cycle[frameLength - 24] - cycle[0])); };
    CHECK (stepOf (wave (0)) < 0.02);
    CHECK (stepOf (wave (1)) > 0.3);

    // The third is the measured saw itself, at an RMS level of 1.
    const auto saw = wave (2);
    const auto gain = static_cast<double> (saw[frameLength / 4]) / analogSaw (0.25);

    for (size_t i = 0; i < frameLength; i += 37)
        CHECK_THAT (static_cast<double> (saw[i]),
                    WithinAbs (gain * analogSaw (static_cast<double> (i) / frameLength), 1.0e-3));

    CHECK_THAT (widthOf (wave (3)), WithinAbs (0.5, 0.01));
    CHECK_THAT (widthOf (wave (4)), WithinAbs (0.3, 0.01));
    CHECK_THAT (widthOf (wave (5)), WithinAbs (0.15, 0.01));
}

TEST_CASE ("Chopped saw starts whole and is off for longer and longer", "[wavetable][analog]")
{
    const auto cycles = choppedSawCycles (64);
    const auto whole = frameIn (cycles, 0);

    for (int n = 2; n <= 20; ++n)
        CHECK_THAT (harmonicOf (whole, 1) / harmonicOf (whole, n), WithinAbs (n, 0.02 * n));

    // Off is one level, the lowest, and it takes up what the slices leave.
    for (const auto f : { size_t { 16 }, size_t { 32 }, size_t { 63 } })
    {
        INFO ("frame " << f);
        const auto cycle = frameIn (cycles, f);
        const auto off = std::ranges::min (cycle);
        const auto resting = std::ranges::count_if (cycle, [off] (float value) { return value < off + 1.0e-4f; });
        const auto open = 1.0 - 0.9 * static_cast<double> (f) / 63.0;
        CHECK_THAT (static_cast<double> (resting) / frameLength, WithinAbs (1.0 - open, 0.02));
    }
}

TEST_CASE ("the acid square is as wide as published, and solved finely enough", "[wavetable][analog]")
{
    // From a simulation of the same stage with the parts of the service manual (analog-tables.md, section 4).
    struct Case
    {
        double frequency;
        double width;
    };

    const auto [frequency, width] =
        GENERATE (Case { 32.703, 0.58 }, Case { 65.406, 0.5 }, Case { 261.63, 0.417 }, Case { 523.25, 0.36 });
    INFO (frequency << " Hz");
    const auto cycle = acidSquareCycle (frequency, frameLength);
    const auto finer = acidSquareCycle (frequency, 8 * frameLength);
    const std::span<const double> coarseView { cycle };
    const std::span<const double> finerView { finer };
    CHECK_THAT (widthOf (coarseView), WithinAbs (width, 0.015));
    CHECK_THAT (widthOf (finerView), WithinAbs (width, 0.015));

    // The transistor can't pull the collector past the supplies.
    CHECK (std::ranges::min (cycle) > 5.3);
    CHECK (std::ranges::max (cycle) < 12.0);

    const auto fundamental = harmonicOf (finerView, 1);

    for (int n = 1; n <= 40; ++n)
    {
        INFO ("harmonic " << n);
        CHECK_THAT (harmonicOf (coarseView, n) / fundamental,
                    WithinAbs (harmonicOf (finerView, n) / fundamental, 0.01));
    }
}

TEST_CASE ("a fold stage obeys its diodes, and folds more often as the sine gets louder", "[wavetable][analog]")
{
    // The node between the diodes stands at the middle of what goes in and what comes out. What the 33 k lets in, the
    // diode lets out.
    for (const auto volts : { -4.0, -0.7, -0.3, 0.05, 0.3, 0.5, 1.0, 3.0 })
    {
        INFO (volts << " V");
        const auto node = 0.5 * (volts + foldStage (volts));
        const auto through = 2.52e-9 * std::exp (std::abs (node) / (1.752 * 0.025864));
        CHECK_THAT ((std::abs (volts) - std::abs (node)) / 33.0e3 / through, WithinAbs (1.0, 1.0e-5));
    }

    CHECK_THAT (foldStage (0.05), WithinAbs (0.05, 0.001));

    // It changes sign once within a cycle at first, and more and more often after that.
    const auto cycles = foldedSineCycles (128);
    const auto crossings = [&] (size_t f)
    {
        const auto cycle = frameIn (cycles, f);
        auto count = 0;
        auto last = 0.0f;

        // A value next to zero has no side.
        for (const auto value : cycle)
        {
            if (std::abs (value) < 1.0e-3f)
                continue;

            count += value * last < 0.0f ? 1 : 0;
            last = value;
        }

        return count;
    };

    CHECK (crossings (0) == 1);
    CHECK (crossings (64) > crossings (20));
    CHECK (crossings (127) > crossings (64));

    // The diodes are alike, so there are no even harmonics.
    for (int n = 2; n <= 20; n += 2)
        CHECK (harmonicOf (frameIn (cycles, 100), n) < 1.0e-4);
}

TEST_CASE ("the oscillator's panel gets each built-in table's cycles", "[wavetable]")
{
    for (const auto choice : { 0, 3, 5, 6, 7, 8, 9, 10, 11, 12 })
    {
        const auto picture = effectResponse (nodetype::oscillator, { { "table", choice } }, 48000.0);
        const auto frames = static_cast<int> (framesOf (choice > 4 ? choice - 1 : choice)); // after Drawn
        REQUIRE (picture["x"].size() == frames);
        REQUIRE (picture["y"].size() == frames * 128);
        CHECK_THAT (static_cast<double> (picture["x"][frames - 1]), WithinAbs (100.0, 1e-9));
        const auto peak = std::ranges::max (*picture["y"].getArray(), {},
                                            [] (const juce::var& v) { return std::abs (static_cast<double> (v)); });
        INFO ("table " << choice << ", peak " << std::abs (static_cast<double> (peak)));
        CHECK (std::abs (static_cast<double> (peak)) < 1.4);
    }

    // Basic shapes begins on a sine. The drawn cycle isn't one of the built-in tables.
    const auto basic = effectResponse (nodetype::oscillator, {}, 48000.0);
    CHECK_THAT (static_cast<double> (basic["y"][32]), WithinAbs (1.0, 0.01));
    CHECK (effectResponse (nodetype::oscillator, { { "table", 4.0 } }, 48000.0).isVoid());
}

TEST_CASE ("an audio file is cut into frames of its frame length", "[wavetable]")
{
    // Three frames of 1024 samples: a sine at 1, 2 and 3 cycles a frame, and half a frame left over.
    constexpr int length = 1024;
    juce::AudioBuffer<float> buffer (2, 3 * length + length / 2);
    buffer.clear();

    for (int f = 0; f < 3; ++f)
    {
        const auto frame = cycle (f + 1, [f] (int n) { return n == f + 1 ? 0.5 : 0.0; }, length);

        for (int i = 0; i < length; ++i)
        {
            buffer.setSample (0, f * length + i, frame[static_cast<size_t> (i)]);
            buffer.setSample (1, f * length + i, frame[static_cast<size_t> (i)]);
        }
    }

    Recipe recipe;
    recipe.kind = Kind::file;
    recipe.source = AudioSource::fromBuffer (std::move (buffer), 48000.0);
    recipe.fileFrameLength = length;
    const auto cycles = cyclesOf (recipe);
    REQUIRE (cycles.size() == 3 * static_cast<size_t> (frameLength));

    // Resampled to 2048 samples a frame and normalised: each frame its own harmonic, at full scale.
    const auto table = build (cycles, true);
    REQUIRE (table->frames == 3);

    for (int f = 0; f < 3; ++f)
    {
        const auto magnitudes = harmonicsOf (table->cycle (f, 0));
        INFO ("frame " << f);
        CHECK_THAT (magnitudes[static_cast<size_t> (f + 1)], WithinAbs (1.0, 1.0e-3));
    }

    // A missing file is one silent frame.
    recipe.source = nullptr;
    const auto silent = cyclesOf (recipe);
    CHECK (silent.size() == static_cast<size_t> (frameLength));
    CHECK (std::ranges::all_of (silent, [] (float x) { return x == 0.0f; }));
}

TEST_CASE ("a wavetable file's clm chunk names its frame length", "[wavetable]")
{
    const auto named = wavWithChunk ("dawg-wavetable-clm.wav", "<!>1024 10000000 wavetable (www.xferrecords.com)");
    CHECK (frameLengthIn (named) == 1024);

    const auto plain = wavWithChunk ("dawg-wavetable-plain.wav", {});
    CHECK_FALSE (frameLengthIn (plain).has_value());

    const auto odd = wavWithChunk ("dawg-wavetable-odd.wav", "<!>1000");
    CHECK_FALSE (frameLengthIn (odd).has_value());

    // One that names none is a wavetable if frames fit into it, and a recording if they don't.
    CHECK (suggestedFrameLength (named, 12345) == 1024);
    CHECK_FALSE (suggestedFrameLength (plain, juce::int64 { 64 } * frameLength).has_value());
    CHECK (suggestedFrameLength (plain, 12345) == eachCycle);

    named.deleteFile();
    plain.deleteFile();
    odd.deleteFile();
}

TEST_CASE ("nodes asking for the same recipe share one table", "[wavetable]")
{
    const auto a = std::make_shared<Inbox>();
    const auto b = std::make_shared<Inbox>();
    Recipe recipe;
    recipe.kind = Kind::builtin;
    recipe.builtin = 2;

    Builder::shared().request (a, recipe);
    Builder::shared().request (b, recipe);
    Builder::shared().waitIdle();

    const auto* first = a->exchange.acquire();
    REQUIRE (first != nullptr);
    CHECK (b->exchange.acquire() == first);
    CHECK_FALSE (a->pending());

    // A different recipe builds a new one.
    recipe.builtin = 3;
    Builder::shared().request (a, recipe);
    Builder::shared().waitIdle();
    CHECK (a->exchange.acquire() != first);
}

TEST_CASE ("an oscillator keeps a drawn cycle and a wavetable file", "[wavetable][commands]")
{
    auto project = dawg::test::apply ({}, "addTrack", {});
    const auto trackId = project.tracks[0]->id;
    project = dawg::test::apply (project, "addNode", { { "trackId", trackId }, { "type", nodetype::oscillator } });
    const auto nodeId = project.tracks[0]->graph.nodes.back().id;
    const auto node = [&project, nodeId]() -> const GraphNode&
    {
        const auto& graph = project.tracks[0]->graph;
        return graph.nodes[static_cast<size_t> (graph.indexOfNode (nodeId))];
    };

    // A cycle ends where it starts, as an LFO's does.
    juce::Array<juce::var> points;
    points.add (juce::Array<juce::var> { 120, 0.5 });
    points.add (juce::Array<juce::var> { 600, -0.5 });
    project = dawg::test::apply (project, "setModulationShape",
                                 { { "trackId", trackId }, { "nodeId", nodeId }, { "points", points } });
    REQUIRE (node().modulationShape.size() == 4);
    CHECK (node().modulationShape.front().time == 0);
    CHECK (node().modulationShape.back().time == modulationShapeTicks);
    CHECK (juce::exactlyEqual (node().modulationShape.back().value, 0.5));

    const auto file = makeObject ({ { "path", "Audio/table.wav" },
                                    { "name", "table" },
                                    { "sampleRate", 48000.0 },
                                    { "channels", 1 },
                                    { "frames", 2048 * 16 } });
    project =
        dawg::test::apply (project, "setNodeFile", { { "trackId", trackId }, { "nodeId", nodeId }, { "file", file } });
    REQUIRE (project.audioFiles.size() == 1);
    CHECK (node().fileId == project.audioFiles[0].id);
}
