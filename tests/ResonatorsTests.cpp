#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <numeric>
#include <span>
#include <tuple>
#include <vector>

// Resonators (docs/design/sound-nodes.md, ND4, ND5): a bank of ringing partials that the input strikes.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double rate = 48000.0;
using Settings = std::map<juce::String, double>;

enum Model
{
    string,
    bar,
    tube,
    bell,
    membrane,
    plate,
    semitones,
    numModels,
};

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

struct Bank
{
    explicit Bank (const Settings& settings, double specRate = rate)
        : node (NodeRegistry::builtin().create (nodetype::resonators))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ specRate, 48000 });

        for (const auto& [id, value] : settings)
            set (id, value);
    }

    [[nodiscard]] size_t indexOf (const juce::String& id) const
    {
        const auto index = node->descriptor().indexOfParam (id.toRawUTF8());
        REQUIRE (index >= 0);
        return static_cast<size_t> (index);
    }

    void set (const juce::String& id, double value) const
    {
        node->params().set (indexOf (id), static_cast<float> (value));
    }

    [[nodiscard]] Stereo run (const std::vector<float>& left, const std::vector<float>& right,
                              std::span<const ModulatedParam> modulated = {}) const
    {
        const auto count = static_cast<int> (left.size());
        StereoBuffer out (count);
        const std::array<AudioInput, 1> ins { AudioInput { left.data(), right.data() } };
        std::array<AudioOutput, 1> outs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = count;
        context.channels = 2;
        context.audioInputs = ins;
        context.modulatedParams = modulated;
        context.audioOutputs = outs;
        node->process (context);
        return { out.left(), out.right() };
    }

    [[nodiscard]] Stereo run (const std::vector<float>& input, std::span<const ModulatedParam> modulated = {}) const
    {
        return run (input, input, modulated);
    }

    std::unique_ptr<Node> node;
};

// One sample, then silence.
[[nodiscard]] std::vector<float> click (double seconds, float size = 1.0f, double specRate = rate)
{
    std::vector<float> values (static_cast<size_t> (seconds * specRate), 0.0f);
    values.front() = size;
    return values;
}

// A frequency's amplitude in a stretch of a signal, through a Hann window.
[[nodiscard]] std::complex<double> partialAt (const std::vector<float>& x, double frequency, size_t from, size_t length,
                                              double specRate = rate)
{
    std::complex<double> sum;

    for (size_t n = 0; n < length; ++n)
    {
        const auto angle = juce::MathConstants<double>::twoPi * static_cast<double> (n);
        const auto window = 1.0 - std::cos (angle / static_cast<double> (length));
        sum += window * static_cast<double> (x[from + n]) * std::polar (1.0, -angle * frequency / specRate);
    }

    return 2.0 * sum / static_cast<double> (length);
}

[[nodiscard]] double peakOf (const std::vector<float>& x, size_t from = 0)
{
    double peak = 0.0;

    for (auto n = from; n < x.size(); ++n)
        peak = std::max (peak, std::abs (static_cast<double> (x[n])));

    return peak;
}

[[nodiscard]] double rmsOf (const std::vector<float>& x, size_t from, size_t length)
{
    double sum = 0.0;

    for (size_t n = 0; n < length; ++n)
        sum += juce::square (static_cast<double> (x[from + n]));

    return std::sqrt (sum / static_cast<double> (length));
}

[[nodiscard]] std::vector<float> noise (size_t count, float size)
{
    juce::Random random (1);
    std::vector<float> values (count);

    for (auto& value : values)
        value = size * (2.0f * random.nextFloat() - 1.0f);

    return values;
}

[[nodiscard]] double semitonesFor (double frequency)
{
    return 12.0 * std::log2 (frequency / 440.0) + 9.0;
}
} // namespace

TEST_CASE ("Resonators ring at the ratios of what they are named after", "[resonators]")
{
    const auto ratios = [] (Model model, std::initializer_list<double> expected)
    {
        const auto partials =
            resonatorPartials ({ { "model", model }, { "partials", 64.0 }, { "pitch", -24.0 } }, rate);
        const auto note = 440.0 * std::exp2 (-33.0 / 12.0);
        REQUIRE (partials.size() >= expected.size());
        size_t k = 0;

        for (const auto ratio : expected)
        {
            CAPTURE (static_cast<int> (model), k);
            CHECK_THAT (partials[k++].frequency / note, WithinRel (ratio, 1.0e-3));
        }
    };

    ratios (string, { 1.0, 2.0, 3.0, 4.0, 5.0 });
    ratios (bar, { 1.0, 2.7565, 5.4039, 8.9330, 13.3443 });
    ratios (tube, { 1.0, 3.0, 5.0, 7.0 });
    ratios (membrane, { 1.0, 1.5933, 2.1355, 2.2954, 2.6531, 2.9173, 3.1555, 3.5001, 3.5985 });
    ratios (semitones, { 1.0, 1.05946, 1.12246 });

    // A bell's: hum, prime, tierce, quint and nominal, all but the quint in pairs that beat.
    ratios (bell, { 0.5, 0.50055, 1.0, 1.0009, 1.2, 1.20156, 1.5, 2.0 });

    // A string struck in the middle has no even partials, a skin only the round modes.
    const auto middle = [] (Model model)
    { return resonatorPartials ({ { "model", model }, { "position", 50.0 }, { "partials", 9.0 } }, rate); };
    CHECK (middle (string)[1].levelDb < -90.0);
    CHECK (middle (string)[3].levelDb < -90.0);
    CHECK (middle (string)[2].levelDb > -20.0);
    CHECK (middle (membrane)[1].levelDb < -90.0);
    CHECK (middle (membrane)[3].levelDb > -20.0);
}

TEST_CASE ("every model of Resonators has as many partials as a full bank takes", "[resonators]")
{
    for (int model = 0; model < numModels; ++model)
    {
        CAPTURE (model);

        // Five octaves down, so that even a bar's highest is one that sounds.
        const auto partials =
            resonatorPartials ({ { "model", model }, { "partials", 64.0 }, { "pitch", -60.0 } }, rate);
        REQUIRE (partials.size() == 64);

        for (size_t k = 1; k < partials.size(); ++k)
        {
            CAPTURE (k);
            CHECK (partials[k].frequency > partials[k - 1].frequency);
        }
    }
}

TEST_CASE ("each resonator is in tune, dies on time and is as loud as its partial says", "[resonators]")
{
    struct Case
    {
        double frequency;
        double decayMs;
        double specRate;
    };

    // Down to where the coefficients come closest to 1, and up to where a partial begins to fade.
    for (const auto& [frequency, decayMs, specRate] :
         { Case { 20.0, 60000.0, 48000.0 }, Case { 20.0, 60000.0, 96000.0 }, Case { 110.0, 2000.0, 48000.0 },
           Case { 1000.0, 60000.0, 48000.0 }, Case { 1000.0, 300.0, 48000.0 }, Case { 10000.0, 20000.0, 48000.0 },
           Case { 16000.0, 1000.0, 48000.0 } })
    {
        CAPTURE (frequency, decayMs, specRate);
        const Settings settings { { "model", tube },      { "partials", 4.0 }, { "pitch", semitonesFor (frequency) },
                                  { "decayMs", decayMs }, { "damping", 0.0 },  { "width", 0.0 },
                                  { "level", 18.0 } };
        const Bank bank (settings, specRate);
        const auto partials = resonatorPartials (settings, specRate);
        const auto seconds = std::clamp (decayMs / 1000.0 * 0.5, 0.5, 4.0);
        const auto out = bank.run (click (seconds, 0.5f, specRate)).left;

        for (const auto& partial : partials)
        {
            if (partial.frequency > 16500.0 || partial.levelDb < -30.0) // fading, or not struck at this point
                continue;

            const auto length = std::min (out.size() / 2, static_cast<size_t> (specRate));
            const auto apart = out.size() - length;
            const auto early = partialAt (out, partial.frequency, 0, length, specRate);
            const auto late = partialAt (out, partial.frequency, apart, length, specRate);
            const auto time = static_cast<double> (apart) / specRate;
            CAPTURE (partial.frequency);

            // Its phase runs away from a sine at the frequency by what it is out of tune.
            const auto cycles = juce::MathConstants<double>::twoPi * partial.frequency * time;
            const auto drift = std::arg (
                late / early * std::polar (1.0, std::remainder (-cycles, juce::MathConstants<double>::twoPi)));
            const auto hertz = drift / (juce::MathConstants<double>::twoPi * time);
            CHECK (std::abs (1200.0 * std::log2 (1.0 + hertz / partial.frequency)) < 0.3);

            const auto decay = 60.0 * time / (20.0 * std::log10 (std::abs (early) / std::abs (late)));
            CHECK_THAT (decay, WithinRel (partial.decaySeconds, 0.05));
            CHECK_THAT (partial.decaySeconds, WithinRel (decayMs / 1000.0, 0.01));
        }

        // The lowest at its level: 18 dB over what a click of a half makes, less what it loses within the window.
        const auto window = std::min (out.size() / 2, static_cast<size_t> (specRate));
        const auto first = std::abs (partialAt (out, partials[0].frequency, 0, window, specRate));
        double left = 0.0;

        for (size_t n = 0; n < window; ++n)
        {
            const auto turn =
                juce::MathConstants<double>::twoPi * static_cast<double> (n) / static_cast<double> (window);
            left += (1.0 - std::cos (turn))
                    * std::pow (10.0, -3.0 * static_cast<double> (n) / specRate / partials[0].decaySeconds);
        }

        left /= static_cast<double> (window);
        const auto expected = 0.5 / 16.0 * std::pow (10.0, (18.0 + partials[0].levelDb) / 20.0) * left;
        CHECK (std::abs (20.0 * std::log10 (first / expected)) < 0.1);
    }
}

TEST_CASE ("a click rings Resonators at one level whatever the Decay, and Damping, Tone and Stretch do as they say",
           "[resonators]")
{
    const auto partials = [] (Settings settings)
    {
        settings.try_emplace ("model", static_cast<double> (string));
        settings.try_emplace ("pitch", -12.0);
        return resonatorPartials (settings, rate);
    };

    const auto level = [] (double decayMs)
    {
        return peakOf (
            Bank ({ { "decayMs", decayMs }, { "damping", 0.0 }, { "level", 12.0 } }).run (click (0.05)).left);
    };
    CHECK_THAT (level (60000.0), WithinRel (level (1000.0), 0.1));

    // At 50 % a partial twice as high dies twice as fast; at 0 % all die together.
    CHECK_THAT (partials ({ { "damping", 50.0 } })[1].decaySeconds, WithinRel (1.0, 0.01));
    CHECK_THAT (partials ({ { "damping", 100.0 } })[1].decaySeconds, WithinRel (0.5, 0.01));
    CHECK_THAT (partials ({ { "damping", 0.0 } })[7].decaySeconds, WithinRel (2.0, 0.01));

    // Tone tilts by up to 9 dB an octave.
    const auto tilt = [&partials] (double tone)
    {
        const auto set = partials ({ { "tone", tone }, { "position", 1.0 } });
        return set[1].levelDb - set[0].levelDb;
    };
    CHECK_THAT (tilt (100.0) - tilt (0.0), WithinAbs (9.03, 0.1));
    CHECK_THAT (tilt (-50.0) - tilt (0.0), WithinAbs (-4.52, 0.1));

    // At 100 % the ratios are squared, at -100 % their roots; the note stays.
    const auto ratio = [&partials] (double stretch)
    {
        const auto set = partials ({ { "stretch", stretch } });
        return set[3].frequency / set[0].frequency;
    };
    CHECK_THAT (ratio (100.0), WithinRel (16.0, 1.0e-4));
    CHECK_THAT (ratio (-100.0), WithinRel (2.0, 1.0e-4));
    CHECK_THAT (partials ({ { "stretch", 100.0 } })[0].frequency, WithinRel (130.81, 1.0e-4));

    // The power of all of them together is the same for any setting.
    for (int model = 0; model < numModels; ++model)
        for (const auto position : { 0.0, 13.0, 50.0 })
            for (const auto tone : { -100.0, 0.0, 100.0 })
            {
                const auto set = resonatorPartials ({ { "model", model },
                                                      { "pitch", -36.0 },
                                                      { "partials", 8.0 },
                                                      { "position", position },
                                                      { "tone", tone } },
                                                    rate);
                CAPTURE (model, position, tone);
                REQUIRE (set.size() == 8);
                CHECK_THAT (std::accumulate (set.begin(), set.end(), 0.0, [] (double sum, const ResonatorPartial& p)
                                             { return sum + std::pow (10.0, p.levelDb / 10.0); }),
                            WithinAbs (1.0, 0.01));
            }
}

TEST_CASE ("the slopes that the panel of Resonators draws are those its partials follow", "[resonators]")
{
    const auto slopes = resonatorSlopes();
    const auto pitch = -36.0;
    const auto note = 440.0 * std::exp2 ((60.0 + pitch - 69.0) / 12.0);
    // All of this model's partials are as loud without Tone, and they lie a semitone apart.
    const Settings plain { { "model", 6.0 }, { "pitch", pitch }, { "partials", 64.0 }, { "decayMs", 3000.0 } };

    for (const auto tone : { -100.0, 35.0, 100.0 })
        for (const auto damping : { 0.0, 40.0, 100.0 })
            for (const auto stretch : { -100.0, 0.0, 60.0 })
            {
                auto settings = plain;
                settings["tone"] = tone;
                settings["damping"] = damping;
                settings["stretch"] = stretch;
                const auto partials = resonatorPartials (settings, rate);
                REQUIRE (partials.size() > 30);
                CAPTURE (tone, damping, stretch);

                for (size_t k = 0; k < partials.size(); k += 7)
                {
                    const auto octaves = std::log2 (partials[k].frequency / note);
                    CAPTURE (k, octaves);
                    CHECK_THAT (octaves, WithinAbs (static_cast<double> (k) / 12.0
                                                        * std::exp2 (slopes.stretchDoubles * stretch / 100.0),
                                                    0.001));
                    CHECK_THAT (
                        partials[k].levelDb - partials[0].levelDb,
                        WithinAbs (slopes.toneDb * tone / 100.0 * std::min (octaves, slopes.toneOctaves), 0.05));

                    // What would die within a few samples takes those at least.
                    const auto expected = 3.0 * std::exp2 (-slopes.dampingHalves * damping / 100.0 * octaves);

                    if (expected > 0.001)
                        CHECK_THAT (partials[k].decaySeconds, WithinRel (expected, 0.01));
                }
            }

    const auto drawn = effectResponse (nodetype::resonators, plain, rate)["slopes"];
    CHECK_THAT (static_cast<double> (drawn["toneDb"]), WithinAbs (slopes.toneDb, 1.0e-6));
    CHECK_THAT (static_cast<double> (drawn["toneOctaves"]), WithinAbs (slopes.toneOctaves, 1.0e-6));
    CHECK_THAT (static_cast<double> (drawn["dampingHalves"]), WithinAbs (slopes.dampingHalves, 1.0e-6));
    CHECK_THAT (static_cast<double> (drawn["stretchDoubles"]), WithinAbs (slopes.stretchDoubles, 1.0e-6));
}

TEST_CASE ("Resonators play the same at any block size", "[resonators]")
{
    const Settings settings { { "model", bell }, { "partials", 40.0 }, { "level", 20.0 }, { "mix", 80.0 } };
    const auto input = noise (6000, 0.3f);
    std::vector<float> pitch (input.size());
    std::vector<float> tone (input.size());

    for (size_t n = 0; n < pitch.size(); ++n)
    {
        pitch[n] = 5.0f * std::sin (0.002f * static_cast<float> (n));
        tone[n] = 60.0f * std::sin (0.001f * static_cast<float> (n));
    }

    const auto play = [&] (const Bank& bank, const std::vector<int>& sizes)
    {
        std::vector<float> joined;
        size_t at = 0;

        for (size_t i = 0; at < input.size(); ++i)
        {
            const auto size = std::min (static_cast<size_t> (sizes[i % sizes.size()]), input.size() - at);
            const std::vector<float> piece (input.begin() + static_cast<std::ptrdiff_t> (at),
                                            input.begin() + static_cast<std::ptrdiff_t> (at + size));
            const std::array modulated { ModulatedParam { bank.indexOf ("pitch"), pitch.data() + at },
                                         ModulatedParam { bank.indexOf ("tone"), tone.data() + at } };
            const auto out = bank.run (piece, modulated);
            joined.insert (joined.end(), out.left.begin(), out.left.end());
            at += size;
        }

        return joined;
    };

    CHECK (play (Bank (settings), { 6000 }) == play (Bank (settings), { 1, 7, 64, 16, 129, 3 }));
}

TEST_CASE ("a bend moves ringing Resonators without a click or a change of level", "[resonators]")
{
    const Bank bank ({ { "model", string },
                       { "partials", 4.0 },
                       { "decayMs", 60000.0 },
                       { "damping", 0.0 },
                       { "level", 12.0 },
                       { "width", 0.0 } });
    const auto before = bank.run (click (0.5));
    std::vector<float> bend (24000);

    for (size_t n = 0; n < bend.size(); ++n)
        bend[n] = std::min (12.0f, static_cast<float> (n) / 200.0f);

    const std::array modulated { ModulatedParam { bank.indexOf ("pitch"), bend.data() } };
    const std::vector<float> silence (bend.size(), 0.0f);
    const auto after = bank.run (silence, modulated);

    // An octave up in 50 ms, all partials keep turning at their size.
    CHECK_THAT (rmsOf (after.left, 12000, 12000), WithinRel (rmsOf (before.left, 12000, 12000), 0.12));

    double step = 0.0;
    double steady = 0.0;

    for (size_t n = 1; n < 4800; ++n)
        step =
            std::max (step, std::abs (static_cast<double> (after.left[n]) - static_cast<double> (after.left[n - 1])));

    for (size_t n = 12001; n < 24000; ++n)
        steady =
            std::max (steady, std::abs (static_cast<double> (after.left[n]) - static_cast<double> (after.left[n - 1])));

    CHECK (step < 1.2 * steady); // no step larger than those of the higher note itself

    // A modulated pitch is exact from the first sample.
    const Bank set ({ { "pitch", 7.0 } });
    const Bank modulatedPitch (Settings {});
    const std::vector<float> seven (4800, 7.0f);
    const std::array fixed { ModulatedParam { modulatedPitch.indexOf ("pitch"), seven.data() } };
    CHECK (modulatedPitch.run (click (0.1), fixed).left == set.run (click (0.1)).left);
}

TEST_CASE ("Resonators fade a partial out before it gets too high", "[resonators]")
{
    // Bent up until the upper ones pass 20 kHz: nothing jumps, and what is left is below it.
    const Bank bank ({ { "model", string },
                       { "partials", 16.0 },
                       { "pitch", 24.0 },
                       { "decayMs", 60000.0 },
                       { "damping", 0.0 },
                       { "position", 3.0 },
                       { "level", 12.0 },
                       { "width", 0.0 } });
    std::ignore = bank.run (click (0.25));
    std::vector<float> bend (24000);

    for (size_t n = 0; n < bend.size(); ++n)
        bend[n] = 24.0f + std::min (30.0f, static_cast<float> (n) / 400.0f);

    const std::array modulated { ModulatedParam { bank.indexOf ("pitch"), bend.data() } };
    const auto out = bank.run (std::vector<float> (bend.size(), 0.0f), modulated).left;
    const auto partials = resonatorPartials ({ { "model", string }, { "partials", 16.0 }, { "pitch", 54.0 } }, rate);
    REQUIRE (partials.size() == 3); // 5920, 11840 and 17760 Hz
    CHECK (std::abs (partialAt (out, partials[0].frequency, 12000, 12000)) > 1.0e-3);
    CHECK (std::abs (partialAt (out, 23679.0, 12000, 12000)) < 1.0e-5);
    CHECK (resonatorPartials ({ { "pitch", 120.0 } }, rate).empty());
    CHECK (peakOf (Bank ({ { "pitch", 120.0 }, { "level", 48.0 } }).run (noise (4800, 0.5f)).left) < 1.0e-6);
}

TEST_CASE ("Resonators stay within the limit, spread to both sides and pass the dry signal", "[resonators]")
{
    // A steady tone on a partial that hardly decays, which would grow to thousands, in every model at both ends.
    for (int model = 0; model < numModels; ++model)
        for (const auto position : { 0.0, 50.0 })
            for (const auto partials : { 4.0, 64.0 })
                for (const auto stretch : { -100.0, 100.0 })
                {
                    CAPTURE (model, position, partials, stretch);
                    const Bank bank ({ { "model", model },
                                       { "position", position },
                                       { "partials", partials },
                                       { "stretch", stretch },
                                       { "decayMs", 60000.0 },
                                       { "damping", 0.0 },
                                       { "level", 48.0 },
                                       { "tone", 100.0 } });
                    std::vector<float> tone (12000);

                    for (size_t n = 0; n < tone.size(); ++n)
                        tone[n] = static_cast<float> (
                            std::sin (juce::MathConstants<double>::twoPi * 261.6256 * static_cast<double> (n) / rate));

                    const auto out = bank.run (tone);
                    CHECK (std::ranges::all_of (out.left,
                                                [] (float x) { return std::isfinite (x) && std::abs (x) <= 2.0f; }));
                    CHECK (std::ranges::all_of (out.right,
                                                [] (float x) { return std::isfinite (x) && std::abs (x) <= 2.0f; }));
                }

    const auto wide = Bank ({ { "width", 100.0 } }).run (click (0.1));
    const auto narrow = Bank ({ { "width", 0.0 } }).run (click (0.1));
    CHECK (wide.left != wide.right);
    CHECK (narrow.left == narrow.right);

    // Noise at the default Decay comes out about as loud as it went in.
    const auto input = noise (96000, 0.2f);
    const auto out = Bank (Settings {}).run (input);
    CHECK (std::abs (20.0 * std::log10 (rmsOf (out.left, 48000, 48000) / rmsOf (input, 48000, 48000))) < 3.0);

    const auto left = noise (4800, 0.5f);
    const auto right = noise (4800, 0.25f);
    const auto dry = Bank ({ { "mix", 0.0 } }).run (left, right);
    CHECK (dry.left == left);
    CHECK (dry.right == right);
}

TEST_CASE ("Resonators ring out, stop, and ring again", "[resonators]")
{
    const Bank bank ({ { "decayMs", 100.0 }, { "level", 12.0 } });
    const auto first = bank.run (click (1.0)).left;
    CHECK (peakOf (first, 40000) < 1.0e-9);
    const auto second = bank.run (click (1.0)).left;
    CHECK (peakOf (second) > 0.01);
    CHECK_THAT (peakOf (second), WithinRel (peakOf (first), 1.0e-4));

    // Reset forgets what rang.
    const Bank held ({ { "decayMs", 60000.0 } });
    std::ignore = held.run (click (0.1));
    (*held.node).reset();
    CHECK (peakOf (held.run (std::vector<float> (4800, 0.0f)).left) <= 0.0);
}

TEST_CASE ("Resonators allocate nothing while they play, and the panel gets the partials they play",
           "[resonators][realtime]")
{
    const Bank bank ({ { "model", plate }, { "partials", 64.0 } });
    const auto input = noise (512, 0.5f);
    const std::vector<float> pitch (512, 3.0f);
    StereoBuffer out (512);
    const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
    std::array<AudioOutput, 1> outs { AudioOutput { out.channels()[0], out.channels()[1] } };
    const std::array modulated { ModulatedParam { bank.indexOf ("pitch"), pitch.data() } };
    ProcessContext context;
    context.numSamples = 512;
    context.channels = 2;
    context.audioInputs = ins;
    context.modulatedParams = modulated;
    context.audioOutputs = outs;
    const auto modelIndex = bank.indexOf ("model"); // looked up here, as making a juce::String allocates
    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation realtime;

        for (int model = 0; model < numModels; ++model)
        {
            bank.node->params().set (modelIndex, static_cast<float> (model));
            bank.node->process (context);
        }
    }

    CHECK (allocationViolationCount() == before);

    const Settings settings { { "model", bell }, { "partials", 24.0 } };
    const auto partials = resonatorPartials (settings, rate);
    const auto drawn = effectResponse (nodetype::resonators, settings, rate);
    REQUIRE (drawn["x"].size() == static_cast<int> (partials.size()));
    REQUIRE (drawn["decays"].size() == static_cast<int> (partials.size()));
    CHECK_THAT (static_cast<double> (drawn["x"][4]), WithinRel (partials[4].frequency, 1.0e-3));
    CHECK_THAT (static_cast<double> (drawn["y"][4]), WithinAbs (partials[4].levelDb, 0.01));
}
