#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/SectionBank.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <numeric>
#include <span>
#include <vector>

// The voice instrument's filters (docs/design/voice-instrument-roadmap.md, phase E): the Filter's Ladder mode, Comb and
// Formant; its Diode and Sallen-Key modes and its FM input (docs/design/sound-nodes.md, ND8, ND13); and its Notches and Disperser
// (docs/design/modern-bass.md, MB5).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double rate = 48000.0;

// An effect node with some parameters set.
struct Effect
{
    Effect (const char* type, std::initializer_list<std::pair<const char*, float>> settings)
        : node (NodeRegistry::builtin().create (type))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ rate, 48000 });

        for (const auto& [id, value] : settings)
        {
            const auto index = node->descriptor().indexOfParam (id);
            REQUIRE (index >= 0);
            node->params().set (static_cast<size_t> (index), value);
        }

        node->reset();
    }

    // Runs a mono signal through both channels in one block and returns the left output.
    [[nodiscard]] std::vector<float> run (std::vector<float> input,
                                          std::span<const ModulatedParam> modulated = {}) const
    {
        const auto count = static_cast<int> (input.size());
        StereoBuffer out (count);
        const std::array<AudioInput, 1> inputs { AudioInput { input.data(), input.data() } };
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = count;
        context.audioInputs = inputs;
        context.modulatedParams = modulated;
        context.audioOutputs = outputs;
        node->process (context);
        return out.left();
    }

    std::unique_ptr<Node> node;
};

[[nodiscard]] std::vector<float> sine (double frequency, double amplitude, int count = 24000)
{
    std::vector<float> values (static_cast<size_t> (count));

    for (size_t n = 0; n < values.size(); ++n)
        values[n] = static_cast<float> (
            amplitude * std::sin (juce::MathConstants<double>::twoPi * frequency * static_cast<double> (n) / rate));

    return values;
}

[[nodiscard]] double rmsAfter (const std::vector<float>& samples, size_t from)
{
    double sum = 0.0;

    for (auto n = from; n < samples.size(); ++n)
        sum += static_cast<double> (samples[n]) * static_cast<double> (samples[n]);

    return std::sqrt (sum / static_cast<double> (samples.size() - from));
}

// A node's gain in dB for a sine, past the first quarter second.
[[nodiscard]] double gainDb (const Effect& effect, double frequency, double amplitude = 0.01)
{
    const auto out = effect.run (sine (frequency, amplitude));
    return 20.0 * std::log10 (std::max (rmsAfter (out, 12000) / (amplitude / std::sqrt (2.0)), 1.0e-9));
}
} // namespace

TEST_CASE ("the Filter's Ladder mode is a four-pole low-pass whose resonance drive squashes", "[filter][ladder]")
{
    constexpr float ladder = 4.0f;
    const Effect plain (nodetype::filter, { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 0.0f } });
    CHECK_THAT (gainDb (plain, 100.0), WithinAbs (0.0, 0.5));
    CHECK_THAT (gainDb (plain, 1000.0), WithinAbs (-12.0, 1.5)); // four one-poles, each 3 dB down at the cutoff
    CHECK (gainDb (plain, 4000.0) < -40.0);                      // 24 dB an octave, two octaves up

    // Resonance raises a peak at the cutoff; driven hard, the tanh in the loop squashes it.
    const Effect resonant (nodetype::filter, { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 85.0f } });
    const auto peak = gainDb (resonant, 1000.0) - gainDb (resonant, 100.0);
    CHECK (peak > 10.0);

    const Effect driven (nodetype::filter,
                         { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 85.0f }, { "drive", 24.0f } });
    const auto drivenPeak = gainDb (driven, 1000.0, 0.5) - gainDb (driven, 100.0, 0.5);
    INFO ("peak " << peak << " dB, driven " << drivenPeak << " dB");
    CHECK (drivenPeak < peak - 6.0);
}

namespace
{
constexpr float diode = 5.0f;
constexpr float sallenKey = 6.0f;

// The gain of the analogue circuit a mode follows, in dB, at a frequency relative to its cutoff.
[[nodiscard]] double circuitDb (float mode, double resonance, double frequency)
{
    const std::complex<double> s (0.0, frequency);

    if (mode == diode)
    {
        // Stinchcombe's polynomial for the TB-303, with s in terms of the ladder's own cutoff: its resonance is at the
        // fourth root of 2 of that.
        const auto p = s * std::pow (2.0, 0.25);
        const auto k = 0.95 * 17.0 * resonance;
        const auto h = 1.0
                       / (p * p * p * p + std::pow (2.0, 2.75) * p * p * p + 10.0 * std::sqrt (2.0) * p * p
                          + std::pow (2.0, 3.25) * p + 1.0 + k);
        return 20.0 * std::log10 (std::abs (h) * (1.0 + k) / (1.0 + k / 17.0));
    }

    return -20.0 * std::log10 (std::abs (s * s + (2.0 - 2.0 * resonance) * s + 1.0));
}
} // namespace

TEST_CASE ("the Filter's Diode and Sallen-Key modes follow their circuits, and so does the curve of them",
           "[filter][circuit]")
{
    for (const auto mode : { diode, sallenKey })
        for (const auto resonance : { 0.0, 0.5, 0.9 })
        {
            const auto percent = static_cast<float> (100.0 * resonance);
            const Effect filter (nodetype::filter,
                                 { { "mode", mode }, { "cutoff", 1000.0f }, { "resonance", percent } });
            const auto curve = effectResponse (nodetype::filter,
                                               { { "mode", static_cast<double> (mode) },
                                                 { "cutoff", 1000.0 },
                                                 { "resonance", 100.0 * resonance },
                                                 { "oversampling", 1.0 } },
                                               rate);

            for (const auto frequency : { 60.0, 250.0, 500.0, 1000.0, 1600.0, 4000.0 })
            {
                INFO ("mode " << mode << ", resonance " << percent << " %, " << frequency << " Hz");
                const auto expected = circuitDb (mode, resonance, frequency / 1000.0);
                CHECK_THAT (gainDb (filter, frequency, 0.001), WithinAbs (expected, 0.3));

                // The curve is the digital filter's, a little lower far above the cutoff. Its nearest point will do.
                const auto& x = *curve["x"].getArray();
                auto nearest = 0;

                for (int i = 1; i < x.size(); ++i)
                    if (std::abs (static_cast<double> (x[i]) - frequency)
                        < std::abs (static_cast<double> (x[nearest]) - frequency))
                        nearest = i;

                CHECK_THAT (static_cast<double> (curve["y"][nearest]),
                            WithinAbs (circuitDb (mode, resonance, static_cast<double> (x[nearest]) / 1000.0), 0.3));
            }
        }
}

TEST_CASE ("Drive pushes the Diode's and the Sallen-Key's resonance back, and only the Diode loses bass to it",
           "[filter][circuit]")
{
    for (const auto mode : { diode, sallenKey })
    {
        INFO ("mode " << mode);
        const Effect plain (nodetype::filter, { { "mode", mode }, { "cutoff", 1000.0f }, { "resonance", 0.0f } });
        const Effect resonant (nodetype::filter, { { "mode", mode }, { "cutoff", 1000.0f }, { "resonance", 90.0f } });
        const Effect driven (nodetype::filter,
                             { { "mode", mode }, { "cutoff", 1000.0f }, { "resonance", 90.0f }, { "drive", 24.0f } });

        const auto peak = gainDb (resonant, 1000.0) - gainDb (resonant, 60.0);
        const auto drivenPeak = gainDb (driven, 1000.0, 0.5) - gainDb (driven, 60.0, 0.5);
        INFO ("peak " << peak << " dB, driven " << drivenPeak << " dB");
        CHECK (peak > 12.0);
        CHECK (drivenPeak < peak - 6.0);

        const auto bassLost = gainDb (plain, 60.0) - gainDb (resonant, 60.0);
        INFO ("bass lost " << bassLost << " dB");

        if (mode == diode)
            CHECK (bassLost > 4.0);
        else
            CHECK_THAT (bassLost, WithinAbs (0.0, 0.2));
    }
}

TEST_CASE ("the Filter's circuit modes stay finite and bounded at every setting while the cutoff sweeps",
           "[filter][circuit]")
{
    // A loud square, whose edges push hardest, with the cutoff thrown from end to end every 2 ms.
    std::vector<float> square (24000);

    for (size_t n = 0; n < square.size(); ++n)
        square[n] = std::fmod (110.0 * static_cast<double> (n) / rate, 1.0) < 0.5 ? 1.0f : -1.0f;

    std::vector<float> thrown (square.size());

    for (size_t n = 0; n < thrown.size(); ++n)
        thrown[n] = (n / 96) % 2 == 0 ? 20.0f : 20000.0f;

    std::vector<float> glides (square.size());

    for (size_t n = 0; n < glides.size(); ++n)
        glides[n] =
            static_cast<float> (20.0 * std::pow (1000.0, 0.5 + 0.5 * std::sin (40.0 * static_cast<double> (n) / rate)));

    for (const auto mode : { 4.0f, diode, sallenKey })
        for (const auto resonance : { 0.0f, 100.0f })
            for (const auto drive : { 0.0f, 24.0f })
                for (const auto oversampling : { 0.0f, 1.0f, 2.0f })
                    for (const auto& cutoff : { thrown, glides })
                    {
                        const Effect filter (nodetype::filter, { { "mode", mode },
                                                                 { "resonance", resonance },
                                                                 { "drive", drive },
                                                                 { "oversampling", oversampling } });
                        const std::array modulated { ModulatedParam { 1, cutoff.data() } };
                        const auto out = filter.run (square, modulated);
                        INFO ("mode " << mode << ", resonance " << resonance << ", drive " << drive << ", oversampling "
                                      << oversampling);
                        CHECK (std::ranges::all_of (out, [] (float v) { return std::isfinite (v); }));

                        // The input is held to 1, so the new modes' output is too, but for the resonance.
                        if (mode != 4.0f)
                            CHECK (std::ranges::all_of (out, [] (float v) { return std::abs (v) < 4.0f; }));
                    }
}

TEST_CASE ("the Filter's Diode and Sallen-Key alias no more than its Ladder", "[filter][circuit]")
{
    // A sine on a whole number of cycles in the window, driven hard: what isn't one of its harmonics has folded down.
    constexpr size_t window = 8192;
    constexpr size_t cycles = 857; // 5021 Hz
    const auto wave = sine (rate * static_cast<double> (cycles) / static_cast<double> (window), 0.5, 24000);

    const auto foldedDb = [&] (float mode)
    {
        const Effect filter (nodetype::filter,
                             { { "mode", mode }, { "cutoff", 9000.0f }, { "resonance", 80.0f }, { "drive", 18.0f } });
        const auto out = filter.run (wave);
        const std::span<const float> last (out.end() - window, out.end());
        auto rest = 0.0;

        for (const auto value : last)
            rest += static_cast<double> (value) * static_cast<double> (value) / static_cast<double> (window);

        const auto total = rest;

        for (size_t harmonic = 0; harmonic * cycles <= window / 2; ++harmonic)
        {
            std::complex<double> sum;

            for (size_t n = 0; n < window; ++n)
                sum += static_cast<double> (last[n])
                       * std::polar (1.0, -juce::MathConstants<double>::twoPi
                                              * static_cast<double> (harmonic * cycles * n % window)
                                              / static_cast<double> (window));

            rest -= (harmonic == 0 ? 1.0 : 2.0) * std::norm (sum / static_cast<double> (window));
        }

        return 10.0 * std::log10 (std::max (rest, 1.0e-15) / total);
    };

    const auto ladder = foldedDb (4.0f);

    for (const auto mode : { diode, sallenKey })
    {
        INFO ("Ladder " << ladder << " dB, mode " << mode << " " << foldedDb (mode) << " dB");
        CHECK (foldedDb (mode) < ladder + 1.0);
        CHECK (foldedDb (mode) < -40.0);
    }
}

TEST_CASE ("the Filter's circuit modes come out the same in any block size", "[filter][circuit]")
{
    const auto wave = sine (220.0, 0.8, 4800);

    for (const auto mode : { 4.0f, diode, sallenKey })
    {
        const auto settings = { std::pair { "mode", mode }, std::pair { "cutoff", 900.0f },
                                std::pair { "resonance", 85.0f }, std::pair { "drive", 6.0f } };
        const Effect whole (nodetype::filter, settings);
        const Effect parts (nodetype::filter, settings);
        const auto expected = whole.run (wave);
        std::vector<float> out;

        // Blocks of 48 to 480 samples, whole coefficient intervals, as the engine's are.
        for (size_t from = 0, size = 48; from < wave.size(); size = size == 480 ? 48 : size + 48)
        {
            const auto end = std::min (from + size, wave.size());
            const auto piece = parts.run ({ wave.begin() + static_cast<std::ptrdiff_t> (from),
                                            wave.begin() + static_cast<std::ptrdiff_t> (end) });
            out.insert (out.end(), piece.begin(), piece.end());
            from = end;
        }

        INFO ("mode " << mode);
        CHECK (out == expected);
    }
}

TEST_CASE ("Comb's feedback peaks at its pitch's harmonics, and its feed-forward notches between", "[comb]")
{
    // 480 Hz: a period of exactly 100 samples. C4 is pitch 0.
    const auto pitch = static_cast<float> (12.0 * std::log2 (480.0 / 440.0) + 69.0 - 60.0);

    const Effect feedback (nodetype::comb,
                           { { "mode", 1.0f }, { "pitch", pitch }, { "amount", 90.0f }, { "damping", 0.0f } });
    CHECK_THAT (gainDb (feedback, 480.0), WithinAbs (0.0, 1.0));
    CHECK_THAT (gainDb (feedback, 960.0), WithinAbs (0.0, 1.0));
    CHECK (gainDb (feedback, 720.0) < -20.0);

    // Damping takes the high harmonics down more than the low ones.
    const Effect damped (nodetype::comb,
                         { { "mode", 1.0f }, { "pitch", pitch }, { "amount", 90.0f }, { "damping", 50.0f } });
    CHECK (gainDb (damped, 4800.0) < gainDb (damped, 480.0) - 6.0);

    const Effect forward (nodetype::comb, { { "mode", 0.0f }, { "pitch", pitch }, { "amount", 100.0f } });
    CHECK_THAT (gainDb (forward, 480.0), WithinAbs (0.0, 0.5));
    CHECK (gainDb (forward, 240.0) < -30.0);

    // A pitch between samples (440 Hz, 109.09 samples) still peaks on its harmonics.
    const Effect tuned (nodetype::comb,
                        { { "mode", 1.0f }, { "pitch", 9.0f }, { "amount", 90.0f }, { "damping", 0.0f } });
    CHECK_THAT (gainDb (tuned, 440.0), WithinAbs (0.0, 1.5));
    CHECK (gainDb (tuned, 660.0) < -20.0);

    // No mix: the input passes.
    const Effect dry (nodetype::comb, { { "mix", 0.0f } });
    CHECK_THAT (gainDb (dry, 720.0), WithinAbs (0.0, 0.01));
}

TEST_CASE ("Formant passes a vowel's formants and moves them with Shift", "[formant]")
{
    // A (0 %): the first formant at 600 Hz; I (50 %): at 250 Hz, with its second far up at 1750 Hz.
    const Effect a (nodetype::formant, { { "vowel", 0.0f } });
    CHECK (gainDb (a, 600.0) > gainDb (a, 1400.0) + 15.0);
    CHECK (gainDb (a, 600.0) > gainDb (a, 250.0) + 10.0);

    const Effect i (nodetype::formant, { { "vowel", 50.0f } });
    CHECK (gainDb (i, 250.0) > gainDb (i, 600.0) + 10.0);

    // An octave up, the first formant moves to 1200 Hz.
    const Effect shifted (nodetype::formant, { { "vowel", 0.0f }, { "shift", 12.0f } });
    CHECK_THAT (gainDb (shifted, 1200.0), WithinAbs (gainDb (a, 600.0), 1.0));

    // A saw comes through the vowel A at about its own level.
    std::vector<float> saw (24000);

    for (size_t n = 0; n < saw.size(); ++n)
        saw[n] = static_cast<float> (0.5 * (2.0 * std::fmod (110.0 * static_cast<double> (n) / rate, 1.0) - 1.0));

    const auto level = 20.0 * std::log10 (rmsAfter (a.run (saw), 12000) / rmsAfter (saw, 12000));
    INFO ("saw through A: " << level << " dB");
    CHECK_THAT (level, WithinAbs (0.0, 3.0));
}

TEST_CASE ("Comb, Formant and Ring Mod move to a new setting without a jump", "[comb][formant][ringmod]")
{
    // A steady input, settled, then a parameter set to the other end: the output gets there in small steps.
    const std::vector<float> steady (24000, 0.5f);

    struct Case
    {
        const char* type;
        const char* param;
        float from;
        float to;
    };

    const auto largestStep = [] (float last, const std::vector<float>& values)
    {
        auto step = 0.0f;

        for (const auto value : values)
        {
            step = std::max (step, std::abs (value - last));
            last = value;
        }

        return step;
    };
    const auto set = [] (const Effect& effect, const char* param, float value)
    { effect.node->params().set (static_cast<size_t> (effect.node->descriptor().indexOfParam (param)), value); };

    for (const auto& [type, param, from, to] :
         { Case { nodetype::comb, "mix", 0.0f, 100.0f }, Case { nodetype::formant, "mix", 0.0f, 100.0f },
           Case { nodetype::ringMod, "mix", 0.0f, 100.0f } })
    {
        INFO (type << " " << param);
        const Effect effect (type, {
                                       { param, from },
                                   });

        if (effect.node->descriptor().indexOfParam ("amount") >= 0)
            set (effect, "amount", -80.0f); // so that the comb changes a steady input's level

        const auto before = effect.run (steady).back();
        set (effect, param, to);
        const auto after = effect.run (steady);
        CHECK (std::abs (after.back() - before) > 0.05f); // it does change
        CHECK (largestStep (before, after) < 0.02f);
    }

    // The Comb's pitch glides, instead of the line being read from elsewhere at once.
    const auto wave = sine (110.0, 0.5);
    const Effect comb (nodetype::comb, { { "mode", 0.0f }, { "amount", 100.0f }, { "pitch", 0.0f } });
    const auto before = comb.run (wave).back();
    set (comb, "pitch", -12.0f);
    const auto step = largestStep (before, comb.run (wave)); // 24000 samples hold 55 whole cycles, so the wave goes on
    INFO ("largest step " << step);
    CHECK (step < 0.03f);
}

TEST_CASE ("a modulated Comb's pitch is exact from its first sample", "[comb]")
{
    // So that a note is in tune from its start: as the same pitch set.
    auto wave = sine (110.0, 0.5);
    const Effect modulated (nodetype::comb, {});
    const Effect fixed (nodetype::comb, { { "pitch", 7.0f } });
    std::vector<float> values (wave.size(), 7.0f);
    const std::array params { ModulatedParam {
        static_cast<size_t> (modulated.node->descriptor().indexOfParam ("pitch")), values.data() } };
    CHECK (modulated.run (wave, params) == fixed.run (wave));
}

TEST_CASE ("the Filter runs twin channels once and plays what it plays on each alone", "[filter]")
{
    // A stereo input whose channels are the same for half the time, then part: the Filter runs the twin half once and
    // gives the right channel the left's state. Each channel must come out as it does run on its own, to the bit.
    constexpr int block = 480;
    constexpr int blocks = 40;
    std::vector<float> left (block * blocks);
    std::vector<float> right (left.size());

    for (size_t n = 0; n < left.size(); ++n)
    {
        left[n] = static_cast<float> (0.5 * (2.0 * std::fmod (110.0 * static_cast<double> (n) / rate, 1.0) - 1.0));
        right[n] = n < left.size() / 2 ? left[n] : static_cast<float> (0.4 * std::sin (0.02 * static_cast<double> (n)));
    }

    for (const auto& [mode, oversampling] :
         { std::pair { 4.0f, 1.0f }, { 4.0f, 0.0f }, { 0.0f, 1.0f }, { 2.0f, 2.0f } })
    {
        INFO ("mode " << mode << ", oversampling " << oversampling);
        const std::initializer_list<std::pair<const char*, float>> settings {
            { "mode", mode }, { "resonance", 80.0f }, { "drive", 6.0f }, { "oversampling", oversampling }
        };
        const auto make = [&settings]
        {
            auto node = NodeRegistry::builtin().create (nodetype::filter);

            for (const auto& [id, value] : settings)
                node->params().set (static_cast<size_t> (node->descriptor().indexOfParam (id)), value);

            node->prepare ({ rate, block });
            return node;
        };

        auto stereo = make();
        auto leftAlone = make();
        auto rightAlone = make();
        std::vector<float> outLeft (block);
        std::vector<float> outRight (block);
        std::vector<float> alone (block);

        const auto run = [] (Node& node, const float* l, const float* r, float* outL, float* outR, int channels)
        {
            const std::array<AudioInput, 1> inputs { AudioInput { l, r } };
            std::array<AudioOutput, 1> outputs { AudioOutput { outL, outR } };
            ProcessContext context;
            context.numSamples = block;
            context.channels = channels;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;
            node.process (context);
        };

        auto same = true;

        for (size_t b = 0; b < blocks; ++b)
        {
            const auto* l = left.data() + b * block;
            const auto* r = right.data() + b * block;
            run (*stereo, l, r, outLeft.data(), outRight.data(), 2);
            run (*leftAlone, l, nullptr, alone.data(), nullptr, 1);
            same = same && outLeft == alone;
            run (*rightAlone, r, nullptr, alone.data(), nullptr, 1);
            same = same && outRight == alone;
        }

        CHECK (same);
    }
}

namespace
{
constexpr float notches = 7.0f;
constexpr float disperser = 8.0f;
} // namespace

TEST_CASE ("the Filter's Notches lie half an octave apart around the cutoff, and so does the curve of them",
           "[filter][bank]")
{
    for (const auto count : { 1, 4, 7 })
    {
        const Effect filter (nodetype::filter, { { "mode", notches },
                                                 { "cutoff", 1000.0f },
                                                 { "resonance", 50.0f },
                                                 { "count", static_cast<float> (count) } });
        const auto curve = effectResponse (
            nodetype::filter,
            { { "mode", 7.0 }, { "cutoff", 1000.0 }, { "resonance", 50.0 }, { "count", static_cast<double> (count) } },
            rate);
        const auto& x = *curve["x"].getArray();

        const auto check = [&] (double frequency, double low, double high)
        {
            INFO (count << " notches, " << frequency << " Hz");
            const auto measured = gainDb (filter, frequency);
            CHECK (measured > low);
            CHECK (measured < high);
            const auto nearest = std::ranges::min_element (x, {}, [&] (const juce::var& v)
                                                           { return std::abs (static_cast<double> (v) - frequency); });
            const auto drawn = static_cast<double> (curve["y"][static_cast<int> (nearest - x.begin())]);
            CHECK (drawn > low - 0.5);
            CHECK (drawn < high + 0.5);
        };

        for (int i = 0; i < count; ++i)
        {
            const auto at = 1000.0 * std::pow (2.0, 0.5 * (i - 0.5 * (count - 1)));
            CHECK_THAT (SectionBank::notchFrequency (1000.0, count, i), WithinAbs (at, 1e-9));
            check (at, -200.0, -30.0);

            // Halfway to the next one the signal is nearly untouched.
            check (at * std::pow (2.0, 0.25), -2.0, 0.1);
        }

        check (50.0, -0.5, 0.1);
        check (12000.0, -0.5, 0.1);
    }
}

TEST_CASE ("more Resonance makes the Filter's notches narrower", "[filter][bank]")
{
    auto last = -100.0;

    for (const auto resonance : { 0.0f, 50.0f, 100.0f })
    {
        const Effect filter (
            nodetype::filter,
            { { "mode", notches }, { "cutoff", 1000.0f }, { "resonance", resonance }, { "count", 1.0f } });
        const auto beside = gainDb (filter, 1050.0);
        INFO ("resonance " << resonance << ": " << beside << " dB");
        CHECK (beside > last + 1.0);
        last = beside;
    }
}

TEST_CASE ("the Filter's Disperser holds back what is near the cutoff and leaves every level as it is",
           "[filter][bank]")
{
    // The time that a burst's middle comes later, in ms.
    const auto delayMs = [] (const Effect& filter, double frequency)
    {
        std::vector<float> burst (24000);

        for (size_t n = 0; n < burst.size(); ++n)
        {
            const auto t = (static_cast<double> (n) - 6000.0) / rate;
            burst[n] = static_cast<float> (std::exp (-t * t / (2.0 * 0.025 * 0.025))
                                           * std::sin (juce::MathConstants<double>::twoPi * frequency * t));
        }

        const auto middle = [] (const std::vector<float>& samples)
        {
            auto sum = 0.0;
            auto weighted = 0.0;

            for (size_t n = 0; n < samples.size(); ++n)
            {
                const auto energy = static_cast<double> (samples[n]) * static_cast<double> (samples[n]);
                sum += energy;
                weighted += energy * static_cast<double> (n);
            }

            return weighted / sum;
        };

        return 1000.0 * (middle (filter.run (burst)) - middle (burst)) / rate;
    };

    for (const auto count : { 2, 8 })
        for (const auto resonance : { 0.0f, 50.0f })
        {
            const Effect filter (nodetype::filter, { { "mode", disperser },
                                                     { "cutoff", 1000.0f },
                                                     { "resonance", resonance },
                                                     { "oversampling", 0.0f },
                                                     { "count", static_cast<float> (count) } });
            INFO ("count " << count << ", resonance " << resonance);

            for (const auto frequency : { 60.0, 500.0, 1000.0, 1300.0, 6000.0 })
                CHECK_THAT (gainDb (filter, frequency), WithinAbs (0.0, 0.05));

            // Each all-pass holds back its own frequency by 4 / (k w).
            const auto k = std::sqrt (2.0) * std::pow (0.1, static_cast<double> (resonance) / 100.0);
            const auto expected = 1000.0 * 4.0 * count * 4.0 / (k * juce::MathConstants<double>::twoPi * 1000.0);
            CHECK_THAT (delayMs (filter, 1000.0), WithinAbs (expected, 0.05 * expected));
            CHECK (delayMs (filter, 8000.0) < 0.1 * expected);
        }
}

TEST_CASE ("the Filter's Notches and Disperser stay finite and bounded while the cutoff sweeps", "[filter][bank]")
{
    std::vector<float> square (48000);
    std::vector<float> thrown (square.size());
    std::vector<float> glides (square.size());

    for (size_t n = 0; n < square.size(); ++n)
    {
        const auto t = static_cast<double> (n) / rate;
        square[n] = std::fmod (110.0 * t, 1.0) < 0.5 ? 1.0f : -1.0f;
        thrown[n] = (n / 96) % 2 == 0 ? 20.0f : 20000.0f;
        glides[n] = static_cast<float> (20.0 * std::pow (1000.0, 0.5 + 0.5 * std::sin (40.0 * t)));
    }

    for (const auto mode : { notches, disperser })
        for (const auto resonance : { 0.0f, 100.0f })
            for (const auto count : { 1.0f, 16.0f })
                for (const auto* cutoff : { &thrown, &glides })
                {
                    const Effect filter (nodetype::filter,
                                         { { "mode", mode }, { "resonance", resonance }, { "count", count } });
                    const std::array modulated { ModulatedParam { 1, cutoff->data() } };
                    const auto out = filter.run (square, modulated);
                    const auto peak =
                        std::abs (*std::ranges::max_element (out, {}, [] (float value) { return std::abs (value); }));
                    INFO ("mode " << mode << ", resonance " << resonance << ", count " << count
                                  << (cutoff == &thrown ? ", thrown" : ", gliding") << ": peak " << peak);
                    CHECK (std::ranges::all_of (out, [] (float value) { return std::isfinite (value); }));
                    CHECK (peak < 8.0f);
                }
}

TEST_CASE ("the Filter's Notches and Disperser come out the same in any block size", "[filter][bank]")
{
    const auto wave = sine (220.0, 0.8, 4800);

    for (const auto mode : { notches, disperser })
    {
        INFO ("mode " << mode);
        const auto settings = { std::pair { "mode", mode }, std::pair { "cutoff", 300.0f },
                                std::pair { "resonance", 40.0f }, std::pair { "drive", 6.0f } };
        const Effect whole (nodetype::filter, settings);
        const Effect parts (nodetype::filter, settings);
        const auto expected = whole.run (wave);
        std::vector<float> joined;

        for (size_t from = 0; from < wave.size(); from += 160)
        {
            const auto begin = wave.begin() + static_cast<std::ptrdiff_t> (from);
            const auto piece = parts.run ({ begin, begin + 160 });
            joined.insert (joined.end(), piece.begin(), piece.end());
        }

        CHECK (std::ranges::equal (joined, expected, [] (float a, float b) { return std::abs (a - b) < 1.0e-5f; }));
    }
}

TEST_CASE ("one of the Filter's notches leaves quietly at the top of the range", "[filter][bank]")
{
    // From 18 to 20 kHz a notch fades away; past that there is none, at any sample rate.
    CHECK (SectionBank::notchesDb (17000.0, 0.0, 1, 96000.0, 17000.0) < -40.0);
    CHECK_THAT (SectionBank::notchesDb (19000.0, 0.0, 1, 96000.0, 19000.0), WithinAbs (-6.0, 0.1));
    CHECK_THAT (SectionBank::notchesDb (25000.0, 0.0, 1, 96000.0, 20000.0), WithinAbs (0.0, 1e-9));
}

// ---------------------------------------------------------------------------------------------------------
// The Filter's FM input (docs/design/sound-nodes.md, ND13)

namespace
{
// Runs a mono signal through a Filter with something at its FM input, in blocks of `block` samples. An empty `fm` is no
// cable, for which the engine passes silence.
[[nodiscard]] std::vector<float> runFm (const Effect& filter, const std::vector<float>& input,
                                        const std::vector<float>& fm, int block = 480)
{
    const auto total = static_cast<int> (input.size());
    const std::vector<float> silence (input.size(), 0.0f);
    const auto& moved = fm.empty() ? silence : fm;
    const auto ports = filter.node->descriptor().inputs.size();
    std::vector<float> result;
    result.reserve (input.size());

    for (int from = 0; from < total; from += block)
    {
        const auto count = std::min (block, total - from);
        StereoBuffer out (count);
        std::vector<AudioInput> inputs (ports, AudioInput { silence.data(), silence.data() });
        inputs.front() = { input.data() + from, input.data() + from };
        inputs.back() = { moved.data() + from, moved.data() + from };
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = count;
        context.audioInputs = inputs;
        context.audioOutputs = outputs;

        const auto allocations = allocationViolationCount();
        {
            const ScopedNoAllocation guard;
            filter.node->process (context);
        }
        CHECK (allocationViolationCount() == allocations);
        CHECK (out.left() == out.right());
        const auto left = out.left();
        result.insert (result.end(), left.begin(), left.end());
    }

    return result;
}

[[nodiscard]] double loudest (const std::vector<float>& samples)
{
    return std::accumulate (samples.begin(), samples.end(), 0.0, [] (double most, float value)
                            { return std::max (most, std::abs (static_cast<double> (value))); });
}

// How much of a frequency there is in the second half of a signal, as an amplitude.
[[nodiscard]] double amplitudeAt (const std::vector<float>& samples, double frequency)
{
    std::complex<double> sum;
    const auto from = samples.size() / 2;

    for (auto n = from; n < samples.size(); ++n)
        sum += static_cast<double> (samples[n])
               * std::polar (1.0, -juce::MathConstants<double>::twoPi * frequency * static_cast<double> (n) / rate);

    return 2.0 * std::abs (sum) / static_cast<double> (samples.size() - from);
}
} // namespace

TEST_CASE ("the Filter's FM input comes after its modulation slots", "[filter][fm]")
{
    const auto inputs = NodeRegistry::builtin().find (nodetype::filter)->inputs;

    // Saved graphs name a slot by its port, and port 1 is where a key input is looked for.
    REQUIRE (inputs.size() == 2 + maxModulationInputs);
    CHECK (inputs[1].type == PortType::modulation);
    CHECK (inputs[maxModulationInputs].type == PortType::modulation);
    CHECK (inputs.back().type == PortType::audio);
    CHECK (inputs.back().channels == 1);
}

TEST_CASE ("the Filter's FM input moves the cutoff in octaves", "[filter][fm]")
{
    const auto mode = GENERATE (0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f);
    const auto oversampling = GENERATE (0.0f, 1.0f, 2.0f);
    const auto octaves = GENERATE (-1.0f, 1.0f);
    INFO ("mode " << mode << ", oversampling " << oversampling << ", octaves " << octaves);

    const auto settings = [&] (float cutoff)
    {
        return Effect (nodetype::filter, { { "mode", mode },
                                           { "cutoff", cutoff },
                                           { "resonance", 40.0f },
                                           { "slope", 1.0f },
                                           { "drive", 3.0f },
                                           { "oversampling", oversampling },
                                           { "fmAmount", 2.0f } });
    };

    // Half of full scale at two octaves is one, whichever way: the filter an octave away with nothing at its input.
    const auto tone = sine (700.0, 0.1);
    const auto moved = runFm (settings (800.0f), tone, std::vector<float> (tone.size(), 0.5f * octaves));
    const auto there = runFm (settings (octaves > 0.0f ? 1600.0f : 400.0f), tone, {});
    std::vector<float> difference (tone.size());
    std::ranges::transform (moved, there, difference.begin(), std::minus<> {});

    // Without oversampling, the filter without FM is of a design that keeps closer to the analogue one near Nyquist.
    CHECK (rmsAfter (difference, 12000) < (oversampling > 0.0f ? 0.001 : 0.02) * rmsAfter (there, 12000));
}

TEST_CASE ("the Filter at its FM input makes sidebands", "[filter][fm]")
{
    const Effect filter (nodetype::filter, { { "cutoff", 1000.0f }, { "resonance", 50.0f }, { "fmAmount", 2.0f } });
    const auto tone = sine (1200.0, 0.2);
    const auto still = runFm (filter, tone, {});
    (*filter.node).reset();
    const auto moved = runFm (filter, tone, sine (300.0, 0.5));

    for (const auto frequency : { 600.0, 900.0, 1500.0, 1800.0 })
    {
        INFO (frequency << " Hz");
        CHECK (amplitudeAt (still, frequency) < 1.0e-4);
        CHECK (amplitudeAt (moved, frequency) > 0.005);
    }

    // At no amount the input does nothing.
    const Effect none (nodetype::filter, { { "cutoff", 1000.0f }, { "resonance", 50.0f }, { "fmAmount", 0.0f } });
    const auto unmoved = runFm (none, tone, sine (300.0, 0.5));
    CHECK (std::abs (amplitudeAt (unmoved, 1200.0) - amplitudeAt (still, 1200.0)) < 1.0e-4);
    CHECK (amplitudeAt (unmoved, 1500.0) < 1.0e-4);
}

TEST_CASE ("the Filter's FM does not depend on the block size", "[filter][fm]")
{
    const auto mode = GENERATE (0.0f, 4.0f);
    const Effect filter (nodetype::filter, { { "mode", mode }, { "cutoff", 900.0f }, { "resonance", 70.0f } });
    const auto tone = sine (220.0, 0.5, 9600);
    const auto fm = sine (331.0, 0.7, 9600);
    const auto whole = runFm (filter, tone, fm, 9600);
    (*filter.node).reset();
    CHECK (runFm (filter, tone, fm, 64) == whole);
    (*filter.node).reset();
    CHECK (runFm (filter, tone, fm, 16) == whole); // the pieces of a feedback loop
}

TEST_CASE ("the Filter stays bounded under any FM", "[filter][fm]")
{
    const auto mode = GENERATE (0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f);
    const auto oversampling = GENERATE (0.0f, 1.0f, 2.0f);
    const Effect filter (nodetype::filter, { { "mode", mode },
                                             { "cutoff", 1000.0f },
                                             { "resonance", 100.0f },
                                             { "slope", 3.0f },
                                             { "oversampling", oversampling },
                                             { "fmAmount", 10.0f } });
    juce::Random random (7);
    std::vector<float> noise (24000);
    std::ranges::generate (noise, [&random] { return 4.0f * random.nextFloat() - 2.0f; });

    for (const auto& fm : { sine (1000.0, 1.0), sine (50.0, 4.0), noise })
    {
        (*filter.node).reset();
        const auto peak = loudest (runFm (filter, sine (500.0, 0.5), fm));
        INFO ("mode " << mode << ", oversampling " << oversampling << ", peak " << peak);
        CHECK (std::isfinite (peak));
        CHECK (peak < 100.0); // four stages with 28 dB of resonance between them reach this at a held cutoff
    }
}

TEST_CASE ("the Filter's Notches and Disperser do not use the FM input", "[filter][fm]")
{
    const auto mode = GENERATE (7.0f, 8.0f);
    const Effect filter (nodetype::filter, { { "mode", mode }, { "cutoff", 900.0f } });
    const auto tone = sine (700.0, 0.2);
    const auto plain = runFm (filter, tone, {});
    (*filter.node).reset();
    CHECK (runFm (filter, tone, sine (300.0, 1.0)) == plain);
}
