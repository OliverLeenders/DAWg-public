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
#include <span>
#include <tuple>
#include <vector>

// Pipe (docs/design/sound-nodes.md, ND12): breath, an edge and a pipe with an open or a closed end.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double rate = 48000.0;
constexpr double twoPi = juce::MathConstants<double>::twoPi;
using Settings = std::map<juce::String, double>;

struct Blown
{
    explicit Blown (const Settings& settings, double specRate = rate)
        : node (NodeRegistry::builtin().create (nodetype::pipe))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ specRate, 96000 });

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

    [[nodiscard]] std::vector<float> run (const std::vector<float>& input,
                                          std::span<const ModulatedParam> modulated = {}) const
    {
        std::vector<float> out (input.size());
        const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
        std::array<AudioOutput, 1> outs { AudioOutput { out.data(), out.data() } };
        ProcessContext context;
        context.numSamples = static_cast<int> (input.size());
        context.channels = 1;
        context.audioInputs = ins;
        context.modulatedParams = modulated;
        context.audioOutputs = outs;
        node->process (context);
        return out;
    }

    // Nothing but breath.
    [[nodiscard]] std::vector<float> run (double seconds, double specRate = rate) const
    {
        return run (std::vector<float> (static_cast<size_t> (seconds * specRate), 0.0f));
    }

    std::unique_ptr<Node> node;
};

[[nodiscard]] double frequencyOf (double key)
{
    return 440.0 * std::exp2 ((key - 69.0) / 12.0);
}

[[nodiscard]] double peakOf (const std::vector<float>& x, size_t from = 0, size_t count = 1u << 30u)
{
    double peak = 0.0;

    for (auto n = from; n < std::min (x.size(), from + count); ++n)
        peak = std::max (peak, std::abs (static_cast<double> (x[n])));

    return peak;
}

[[nodiscard]] double largestStep (const std::vector<float>& x, size_t from, size_t to)
{
    double step = 0.0;

    for (auto n = std::max<size_t> (1, from); n < to; ++n)
        step = std::max (step, std::abs (static_cast<double> (x[n]) - static_cast<double> (x[n - 1])));

    return step;
}

// A sine's size and phase in a stretch of the sound.
[[nodiscard]] std::complex<double> sineIn (const std::vector<float>& x, double frequency, size_t from, size_t length,
                                           double specRate = rate)
{
    std::complex<double> sum;

    for (size_t n = 0; n < length; ++n)
    {
        const auto window = 1.0 - std::cos (twoPi * static_cast<double> (n) / static_cast<double> (length));
        sum += window * static_cast<double> (x[from + n])
               * std::polar (1.0, -twoPi * frequency * static_cast<double> (n) / specRate);
    }

    return 2.0 * sum / static_cast<double> (length);
}

[[nodiscard]] double levelIn (const std::vector<float>& x, double frequency, size_t from, size_t length)
{
    return 20.0 * std::log10 (std::abs (sineIn (x, frequency, from, length)) + 1.0e-9);
}

// How far the sound is from a frequency it is close to, in cents.
[[nodiscard]] double centsFrom (const std::vector<float>& x, double frequency, double specRate = rate,
                                double seconds = 0.15)
{
    const auto length = static_cast<size_t> (seconds * specRate);
    const auto apart = static_cast<size_t> (0.02 * specRate);
    const auto from = x.size() - length - apart;
    const auto time = static_cast<double> (apart) / specRate;
    const auto turned =
        std::arg (sineIn (x, frequency, from + apart, length, specRate) / sineIn (x, frequency, from, length, specRate)
                  * std::polar (1.0, std::remainder (-twoPi * frequency * time, twoPi)));
    return 1200.0 * std::log2 (1.0 + turned / (twoPi * time * frequency));
}
} // namespace

TEST_CASE ("Pipe is in tune from C1 to C8, however hard it is blown", "[pipe]")
{
    for (const auto specRate : { 44100.0, 48000.0, 96000.0 })
        for (const auto end : { 0.0, 1.0 })
            for (const auto key : { 24.0, 36.0, 48.0, 60.0, 72.0, 84.0, 96.0, 108.0 })
                for (const auto breath : { 15.0, 50.0, 100.0 })
                {
                    CAPTURE (specRate, end, key, breath);
                    const auto out = Blown ({ { "end", end }, { "pitch", key - 60.0 }, { "breath", breath } }, specRate)
                                         .run (1.0, specRate);
                    CHECK (std::abs (centsFrom (out, frequencyOf (key), specRate)) < 3.0);
                    CHECK (peakOf (out, out.size() / 2) > 0.1);
                    CHECK (peakOf (out) < 1.0);
                }
}

TEST_CASE ("Pipe stays in tune at any Aim, Tone and Air", "[pipe]")
{
    for (const auto end : { 0.0, 1.0 })
        for (const auto key : { 48.0, 72.0, 91.0 })
            for (const auto aim : { 0.0, 50.0, 100.0 })
                for (const auto tone : { 0.0, 50.0, 100.0 })
                {
                    CAPTURE (end, key, aim, tone);
                    const auto out = Blown ({ { "end", end },
                                              { "pitch", key - 60.0 },
                                              { "aim", aim },
                                              { "tone", tone },
                                              { "air", 60.0 } })
                                         .run (2.0);
                    // A longer look than elsewhere, which this much air needs.
                    CHECK (std::abs (centsFrom (out, frequencyOf (key), rate, 0.6)) < 5.0);
                    CHECK (peakOf (out, 48000) > 0.1);
                }
}

TEST_CASE ("Pipe blown harder gets more overtones, and little more of the note", "[pipe]")
{
    const auto levels = [] (double breath)
    {
        const auto out = Blown ({ { "breath", breath }, { "air", 0.0 } }).run (1.0);
        std::array<double, 4> result {};

        for (size_t n = 0; n < result.size(); ++n)
            result[n] = levelIn (out, frequencyOf (60.0) * static_cast<double> (n + 1), 38400, 9600);

        return result;
    };
    const auto soft = levels (30.0);
    const auto loud = levels (100.0);
    CHECK (loud[0] - soft[0] < 7.0);
    CHECK (loud[0] > soft[0]);
    CHECK (loud[1] - soft[1] > 1.5 * (loud[0] - soft[0]));
}

TEST_CASE ("Pipe's Aim decides the even harmonics", "[pipe]")
{
    for (const auto end : { 0.0, 1.0 })
    {
        CAPTURE (end);
        const auto second = [end] (double aim)
        {
            const auto out = Blown ({ { "end", end }, { "aim", aim }, { "air", 0.0 } }).run (1.0);
            return levelIn (out, 2.0 * frequencyOf (60.0), 38400, 9600)
                   - levelIn (out, frequencyOf (60.0), 38400, 9600);
        };
        CHECK (second (0.0) < -60.0);
        CHECK (second (100.0) > second (30.0) + 3.0);
    }
}

TEST_CASE ("Pipe overblows to the octave, and to the twelfth when it is closed", "[pipe]")
{
    for (const auto& [end, harmonic] : { std::pair { 0.0, 2.0 }, std::pair { 1.0, 3.0 } })
        for (const auto& [key, breath] :
             { std::pair { 48.0, 70.0 }, std::pair { 60.0, 30.0 }, std::pair { 60.0, 100.0 }, std::pair { 72.0, 50.0 },
               std::pair { 84.0, 70.0 } })
        {
            CAPTURE (end, key, breath);
            const Blown pipe ({ { "end", end }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 10.0 } });
            const auto note = frequencyOf (key);
            const auto stands = [&] (double at, double other)
            {
                const auto out = pipe.run (1.0);
                CHECK (std::abs (centsFrom (out, at)) < 5.0);
                CHECK (levelIn (out, at, 36000, 9600) > levelIn (out, other, 36000, 9600) + 25.0);
            };

            // There and back, while it sounds.
            pipe.set ("overblow", 49.0);
            stands (note, 1.5 * note);
            pipe.set ("overblow", 50.0);
            stands (harmonic * note, note);
            pipe.set ("overblow", 100.0);
            stands (harmonic * note, note);
            pipe.set ("overblow", 0.0);
            stands (note, 1.5 * note);
        }
}

TEST_CASE ("Pipe speaks soon, and sooner the higher it is", "[pipe]")
{
    const auto speaks = [] (double key, double breath)
    {
        const auto out = Blown ({ { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } }).run (1.0);
        const auto half = 0.5 * peakOf (out, 24000);
        const auto at =
            std::ranges::find_if (out, [half] (float x) { return static_cast<double> (std::abs (x)) > half; });
        return 1000.0 * static_cast<double> (at - out.begin()) / rate;
    };
    CHECK (speaks (60.0, 70.0) < 80.0);
    CHECK (speaks (60.0, 20.0) < 120.0);
    CHECK (speaks (84.0, 70.0) < 35.0);
    CHECK (speaks (48.0, 70.0) > speaks (72.0, 70.0));
}

TEST_CASE ("Pipe's Air is noise, and gone at 0", "[pipe]")
{
    const auto between = [] (double air)
    {
        const auto out = Blown ({ { "air", air }, { "pitch", 12.0 } }).run (1.0);
        double most = -200.0;

        for (const auto at : { 2.35, 3.4, 4.6, 5.5 }) // between the harmonics
            most = std::max (most, levelIn (out, at * frequencyOf (72.0), 28800, 19200));

        return most;
    };
    CHECK (between (0.0) < -85.0);
    CHECK (between (50.0) > between (0.0) + 20.0);
    CHECK (between (100.0) > between (25.0) + 6.0);
}

TEST_CASE ("Pipe's harmonics are those its panel shows", "[pipe]")
{
    for (const Settings& settings :
         { Settings { { "pitch", 0.0 } }, Settings { { "pitch", 7.0 }, { "end", 1.0 }, { "tone", 80.0 } },
           Settings { { "pitch", -12.0 }, { "overblow", 60.0 } } })
    {
        auto quiet = settings;
        quiet["air"] = 0.0;
        const auto partials = pipePartials (settings, rate);
        const auto out = Blown (quiet).run (1.5);
        REQUIRE (partials.size() >= 4);

        for (const auto& partial : partials)
            if (partial.levelDb > -50.0)
            {
                CAPTURE (partial.frequency);
                CHECK_THAT (levelIn (out, partial.frequency, 48000, 4800), WithinAbs (partial.levelDb, 1.0));
            }
    }

    // In a voice an envelope blows, from a Breath of 0.
    CHECK (pipePartials ({ { "breath", 0.0 } }, rate).size() == pipePartials ({}, rate).size());
}

TEST_CASE ("a slur on Pipe is in tune at once and doesn't click", "[pipe]")
{
    for (const auto end : { 0.0, 1.0 })
        for (const auto interval : { -12.0f, 2.0f, 7.0f, 12.0f })
        {
            CAPTURE (end, interval);
            const Blown pipe ({ { "end", end }, { "air", 0.0 } });
            const auto before = pipe.run (1.0);
            std::vector<float> pitch (24000, interval);
            std::fill (pitch.begin(), pitch.begin() + 100, 0.0f);
            const std::array modulated { ModulatedParam { pipe.indexOf ("pitch"), pitch.data() } };
            const auto out = pipe.run (std::vector<float> (24000, 0.0f), modulated);
            CHECK (std::abs (centsFrom (out, frequencyOf (60.0 + static_cast<double> (interval)))) < 3.0);
            const auto usual = std::max (largestStep (before, 24000, 48000), largestStep (out, 12000, 24000));
            CHECK (largestStep (out, 0, 12000) < 2.5 * usual);
            CHECK (peakOf (out, 0, 12000) < 1.6 * std::max (peakOf (before, 24000), peakOf (out, 12000)));
            CHECK (peakOf (out, 2000, 4000) > 0.3 * peakOf (out, 12000));
        }
}

TEST_CASE ("Pipe plays the same at any block size", "[pipe]")
{
    constexpr size_t length = 9000;
    std::vector<float> pitch (length);
    std::vector<float> breath (length);

    for (size_t n = 0; n < length; ++n)
    {
        pitch[n] = 5.0f * std::sin (0.002f * static_cast<float> (n));
        breath[n] = n < 37 ? 0.0f : 60.0f + 40.0f * std::sin (0.001f * static_cast<float> (n)); // starts within a block
    }

    const auto play = [&] (const std::vector<int>& sizes)
    {
        const Blown pipe ({ { "air", 40.0 } });
        std::vector<float> joined;
        size_t at = 0;

        for (size_t i = 0; at < length; ++i)
        {
            const auto size = std::min (static_cast<size_t> (sizes[i % sizes.size()]), length - at);
            const std::array modulated { ModulatedParam { pipe.indexOf ("pitch"), pitch.data() + at },
                                         ModulatedParam { pipe.indexOf ("breath"), breath.data() + at } };
            const auto out = pipe.run (std::vector<float> (size, 0.0f), modulated);
            joined.insert (joined.end(), out.begin(), out.end());
            at += size;
        }

        return joined;
    };

    CHECK (play ({ 9000 }) == play ({ 1, 7, 64, 16, 129, 3 }));
}

TEST_CASE ("what goes into a Pipe without breath rings in it", "[pipe]")
{
    const Blown pipe ({ { "breath", 0.0 } });
    std::vector<float> click (24000, 0.0f);
    click.front() = 0.5f;
    const auto out = pipe.run (click);
    const auto note = frequencyOf (60.0);
    CHECK (levelIn (out, note, 200, 1200) > levelIn (out, 1.5 * note, 200, 1200) + 6.0);
    CHECK (peakOf (out, 20000) <= 0.0);
}

TEST_CASE ("Pipe stays finite at both ends of every parameter", "[pipe]")
{
    const auto& descriptor = Blown (Settings {}).node->descriptor();
    juce::Random random (1);
    std::vector<float> noise (4000);

    for (auto& value : noise)
        value = 2.0f * random.nextFloat() - 1.0f;

    for (unsigned ends = 0; ends < (1u << descriptor.params.size()); ++ends)
    {
        CAPTURE (ends);
        const Blown pipe (Settings {});

        for (size_t i = 0; i < descriptor.params.size(); ++i)
            pipe.node->params().set (i, (ends >> i & 1u) != 0 ? descriptor.params[i].maxValue
                                                              : descriptor.params[i].minValue);

        const auto out = pipe.run (noise);
        CHECK (std::ranges::all_of (out, [] (float x) { return std::isfinite (x) && std::abs (x) < 20.0f; }));
    }

    // It gets over a sample that is no number.
    const Blown pipe (Settings {});
    std::vector<float> broken (100, 0.0f);
    broken[50] = std::nanf ("");
    std::ignore = pipe.run (broken);
    const auto after = pipe.run (1.0);
    CHECK (std::all_of (after.begin() + 100, after.end(), [] (float x) { return std::isfinite (x); }));
    CHECK (peakOf (after, 24000) > 0.1);
}

TEST_CASE ("Pipe falls silent, rests, speaks again and allocates nothing", "[pipe][realtime]")
{
    const Blown pipe ({ { "air", 50.0 } });
    const auto first = pipe.run (0.5);
    pipe.set ("breath", 0.0);
    CHECK (peakOf (pipe.run (1.0), 40000) <= 0.0);

    // A note plays the same again after a reset, its noise too.
    pipe.set ("breath", 70.0);
    auto& node = *pipe.node;
    node.reset();
    CHECK (pipe.run (0.5) == first);

    const std::vector<float> input (512, 0.0f);
    std::vector<float> out (512);
    const std::vector<float> pitch (512, 3.0f);
    const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
    std::array<AudioOutput, 1> outs { AudioOutput { out.data(), out.data() } };
    const std::array modulated { ModulatedParam { pipe.indexOf ("pitch"), pitch.data() } };
    ProcessContext context;
    context.numSamples = 512;
    context.channels = 1;
    context.audioInputs = ins;
    context.modulatedParams = modulated;
    context.audioOutputs = outs;
    const auto overblow = pipe.indexOf ("overblow"); // looked up here, as making a juce::String allocates
    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation realtime;
        pipe.node->process (context);
        pipe.node->params().set (overblow, 80.0f);
        pipe.node->process (context);
        node.reset();
        pipe.node->process (context);
    }

    CHECK (allocationViolationCount() == before);
}
