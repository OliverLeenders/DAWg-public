#include "BlownNode.h"
#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <vector>

// Lips (docs/design/sound-nodes.md, ND16): breath, a pair of lips that it swings, and a trumpet or a trombone.

using namespace dawg;
using namespace dawg::test;
using namespace dawg::test::blown;
using Catch::Matchers::WithinAbs;

namespace
{
struct Lips : Blown
{
    explicit Lips (const Settings& settings, double specRate = rate)
        : Blown (nodetype::lips, settings, specRate)
    {
    }
};

constexpr double trumpet = 0.0;
constexpr double trombone = 1.0;

// The level of a harmonic against the note's.
[[nodiscard]] double harmonicOf (const std::vector<float>& out, double key, double number)
{
    return levelIn (out, number * frequencyOf (key), out.size() - 12000, 9600)
           - levelIn (out, frequencyOf (key), out.size() - 12000, 9600);
}
} // namespace

TEST_CASE ("Lips are in tune from E2 to C6, however hard they are blown", "[lips]")
{
    for (const auto specRate : { 44100.0, 48000.0, 96000.0 })
        for (const auto horn : { trumpet, trombone })
            for (const auto key : { 40.0, 47.0, 54.0, 61.0, 68.0, 75.0, 82.0, 84.0 })
                for (const auto breath : { 18.0, 50.0, 100.0 })
                {
                    CAPTURE (specRate, horn, key, breath);
                    const auto out =
                        Lips ({ { "horn", horn }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } },
                              specRate)
                            .run (1.0, specRate);
                    CHECK (std::abs (centsFrom (out, frequencyOf (key), specRate)) < 5.0);
                    CHECK (peakOf (out, out.size() / 2) > 0.01);
                    CHECK (peakOf (out) < 2.0);

                    // It is the note itself that sounds, and not one an octave below.
                    const auto level = [&] (double harmonic)
                    { return std::abs (sineIn (out, harmonic * frequencyOf (key), out.size() / 2, 9600, specRate)); };
                    CHECK (level (1.0) + level (2.0) > 4.0 * (level (0.5) + level (1.5)));
                }
}

TEST_CASE ("Lips play up to C7, a little less in tune", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
        for (const auto key : { 90.0, 96.0 })
            for (const auto breath : { 18.0, 90.0 })
            {
                CAPTURE (horn, key, breath);
                const auto out =
                    Lips ({ { "horn", horn }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } })
                        .run (0.8);
                CHECK (std::abs (centsFrom (out, frequencyOf (key))) < 12.0);
                CHECK (peakOf (out, 24000) > 0.01);
            }
}

TEST_CASE ("Lips stay in tune at any Press, Tone, Blare and Air", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
        for (const auto key : { 50.0, 66.0, 79.0 })
            for (const auto breath : { 20.0, 90.0 })
                for (const auto& [id, value] :
                     { std::pair { "press", 0.0 }, std::pair { "press", 100.0 }, std::pair { "tone", 0.0 },
                       std::pair { "tone", 100.0 }, std::pair { "blare", 100.0 }, std::pair { "air", 60.0 } })
                {
                    CAPTURE (horn, key, breath, id, value);
                    auto settings =
                        Settings { { "horn", horn }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } };
                    settings[id] = value;
                    // A longer look than elsewhere, which this much air needs.
                    CHECK (std::abs (centsFrom (Lips (settings).run (1.5), frequencyOf (key), rate, 0.6)) < 10.0);
                }
}

TEST_CASE ("Lips blown harder are louder and brighter", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
    {
        CAPTURE (horn);
        auto last = -200.0;
        auto brightness = -200.0;

        for (const auto breath : { 20.0, 45.0, 70.0, 100.0 })
        {
            CAPTURE (breath);
            const auto out = Lips ({ { "horn", horn }, { "breath", breath }, { "air", 0.0 } }).run (0.8);
            const auto level = 20.0 * std::log10 (peakOf (out, 24000));
            const auto high = harmonicOf (out, 60.0, 7.0);
            CHECK (level > last + 1.0);
            CHECK (high > brightness + 1.0);
            last = level;
            brightness = high;
        }
    }
}

TEST_CASE ("Lips speak from some breath on, and soon", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
    {
        CAPTURE (horn);
        // Below 15 % of breath they only play softer.
        const auto loud = [horn] (double breath)
        { return peakOf (Lips ({ { "horn", horn }, { "breath", breath }, { "air", 0.0 } }).run (1.0), 40000); };
        CHECK (loud (16.0) > 0.02);
        CHECK (loud (3.0) < 0.5 * loud (16.0));

        const auto speaks = [horn] (double key, double breath)
        {
            const auto out =
                Lips ({ { "horn", horn }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } }).run (1.0);
            const auto half = 0.5 * peakOf (out, 24000);
            const auto at =
                std::ranges::find_if (out, [half] (float x) { return static_cast<double> (std::abs (x)) > half; });
            return 1000.0 * static_cast<double> (at - out.begin()) / rate;
        };
        CHECK (speaks (48.0, 70.0) < 130.0);
        CHECK (speaks (60.0, 70.0) < 45.0);
        CHECK (speaks (72.0, 70.0) < 20.0);
        CHECK (speaks (60.0, 20.0) < 45.0);
    }
}

TEST_CASE ("Tone, Blare and Air of Lips do what they say", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
    {
        CAPTURE (horn);
        const auto levels = [horn] (const char* id, double value, double harmonic)
        {
            const auto out = Lips ({ { "horn", horn }, { "pitch", 5.0 }, { "air", 0.0 }, { id, value } }).run (0.8);
            return harmonicOf (out, 65.0, harmonic);
        };
        CHECK (levels ("tone", 100.0, 9.0) > levels ("tone", 50.0, 9.0) + 3.0);
        CHECK (levels ("tone", 50.0, 9.0) > levels ("tone", 0.0, 9.0) + 8.0);
        CHECK (levels ("blare", 100.0, 16.0) > levels ("blare", 50.0, 16.0) + 2.0);
        CHECK (levels ("blare", 50.0, 9.0) > levels ("blare", 0.0, 9.0) + 4.0);

        const auto between = [horn] (double air)
        {
            const auto out = Lips ({ { "horn", horn }, { "air", air }, { "pitch", 12.0 } }).run (1.0);
            double most = -200.0;

            for (const auto at : { 2.35, 3.4, 4.6, 5.5 }) // between the harmonics
                most = std::max (most, levelIn (out, at * frequencyOf (72.0), 28800, 19200));

            return most;
        };
        CHECK (between (0.0) < -75.0);
        CHECK (between (60.0) > between (30.0) + 6.0);
        CHECK (between (100.0) > between (60.0) + 4.0);
    }
}

TEST_CASE ("the harmonics of Lips are those its panel shows", "[lips]")
{
    for (const Settings& settings :
         { Settings { { "pitch", 0.0 } }, Settings { { "pitch", 7.0 }, { "horn", trombone }, { "tone", 80.0 } },
           Settings { { "pitch", -12.0 }, { "horn", trombone }, { "blare", 0.0 } } })
    {
        const auto partials = lipsPartials (settings, rate);
        auto quiet = settings;
        quiet["air"] = 0.0;
        const auto out = Lips (quiet).run (1.5);
        REQUIRE (partials.size() >= 4);

        for (const auto& partial : partials)
            if (partial.levelDb > -45.0)
            {
                CAPTURE (partial.frequency);
                CHECK_THAT (levelIn (out, partial.frequency, 48000, 9600), WithinAbs (partial.levelDb, 1.5));
            }
    }

    // In a voice an envelope blows, from a Breath of 0.
    CHECK (lipsPartials ({ { "breath", 0.0 } }, rate).size() == lipsPartials ({}, rate).size());
}

TEST_CASE ("a slur on Lips is in tune at once and doesn't click, nor does a sudden change of breath", "[lips]")
{
    for (const auto horn : { trumpet, trombone })
        for (const auto interval : { -12.0f, 2.0f, 7.0f, 12.0f })
            for (const auto breath : { 25.0f, 70.0f, 100.0f })
            {
                CAPTURE (horn, interval, breath);
                const Lips lips ({ { "horn", horn }, { "air", 0.0 } });
                const auto before = lips.run (0.6);
                std::vector<float> pitch (24000, interval);
                std::fill (pitch.begin(), pitch.begin() + 100, 0.0f);
                std::vector<float> blown (24000, breath);
                std::fill (blown.begin(), blown.begin() + 100, 70.0f);
                const std::array modulated { ModulatedParam { lips.indexOf ("pitch"), pitch.data() },
                                             ModulatedParam { lips.indexOf ("breath"), blown.data() } };
                const auto out = lips.run (std::vector<float> (24000, 0.0f), modulated);
                CHECK (std::abs (centsFrom (out, frequencyOf (60.0 + static_cast<double> (interval)))) < 5.0);
                const auto usual = std::max (largestStep (before, 14400, 28800), largestStep (out, 12000, 24000));
                CHECK (largestStep (out, 0, 12000) < 2.0 * usual);
                CHECK (peakOf (out, 0, 12000) < 1.8 * std::max (peakOf (before, 14400), peakOf (out, 12000)));
                CHECK (peakOf (out, 2000, 4000) > 0.3 * peakOf (out, 12000));
            }
}

TEST_CASE ("Lips play the same at any block size", "[lips]")
{
    constexpr size_t length = 9000;
    std::vector<float> pitch (length);
    std::vector<float> breath (length);

    for (size_t n = 0; n < length; ++n)
    {
        pitch[n] = 5.0f * std::sin (0.002f * static_cast<float> (n));
        breath[n] = n < 37 ? 0.0f : 60.0f + 40.0f * std::sin (0.001f * static_cast<float> (n)); // starts within a block
    }

    for (const auto horn : { trumpet, trombone })
    {
        const auto play = [&] (const std::vector<int>& sizes)
        {
            const Lips lips ({ { "horn", horn }, { "air", 40.0 } });
            std::vector<float> joined;
            size_t at = 0;

            for (size_t i = 0; at < length; ++i)
            {
                const auto size = std::min (static_cast<size_t> (sizes[i % sizes.size()]), length - at);
                const std::array modulated { ModulatedParam { lips.indexOf ("pitch"), pitch.data() + at },
                                             ModulatedParam { lips.indexOf ("breath"), breath.data() + at } };
                const auto out = lips.run (std::vector<float> (size, 0.0f), modulated);
                joined.insert (joined.end(), out.begin(), out.end());
                at += size;
            }

            return joined;
        };

        CHECK (play ({ 9000 }) == play ({ 1, 7, 64, 16, 129, 3 }));
    }
}

TEST_CASE ("what goes into Lips is blown into them", "[lips]")
{
    // A steady pressure is breath, and makes the note.
    const Lips lips ({ { "breath", 0.0 }, { "air", 0.0 } });
    CHECK (peakOf (lips.run (std::vector<float> (24000, 0.5f)), 16000) > 0.02);
    CHECK (peakOf (lips.run (1.0), 40000) <= 0.0);

    // A second note sung into it growls: there is something between the harmonics.
    const auto beside = [] (float sung)
    {
        std::vector<float> voice (48000);

        for (size_t n = 0; n < voice.size(); ++n)
            voice[n] = sung * static_cast<float> (std::sin (twoPi * 90.0 * static_cast<double> (n) / rate));

        const auto out = Lips ({ { "horn", trombone }, { "air", 0.0 } }).run (voice);
        return levelIn (out, 2.0 * frequencyOf (60.0) - 90.0, 28800, 19200);
    };
    CHECK (beside (0.2f) > beside (0.0f) + 20.0);
}

TEST_CASE ("Lips stay finite at both ends of every parameter", "[lips]")
{
    const auto& descriptor = Lips (Settings {}).node->descriptor();
    juce::Random random (1);
    std::vector<float> noise (4000);

    for (auto& value : noise)
        value = 2.0f * random.nextFloat() - 1.0f;

    for (unsigned ends = 0; ends < (1u << descriptor.params.size()); ++ends)
    {
        CAPTURE (ends);
        const Lips lips (Settings {});

        for (size_t i = 0; i < descriptor.params.size(); ++i)
            lips.node->params().set (i, (ends >> i & 1u) != 0 ? descriptor.params[i].maxValue
                                                              : descriptor.params[i].minValue);

        const auto out = lips.run (noise);
        CHECK (std::ranges::all_of (out, [] (float x) { return std::isfinite (x) && std::abs (x) < 50.0f; }));
    }

    // It gets over a sample that is no number.
    const Lips lips (Settings {});
    std::vector<float> broken (100, 0.0f);
    broken[50] = std::nanf ("");
    std::ignore = lips.run (broken);
    const auto after = lips.run (1.0);
    CHECK (std::all_of (after.begin() + 100, after.end(), [] (float x) { return std::isfinite (x); }));
    CHECK (peakOf (after, 24000) > 0.05);
}

TEST_CASE ("Lips fall silent, rest, speak again and allocate nothing", "[lips][realtime]")
{
    for (const auto horn : { trumpet, trombone })
    {
        const Lips lips ({ { "horn", horn }, { "air", 50.0 } });
        const auto first = lips.run (0.5);
        lips.set ("breath", 0.0);
        CHECK (peakOf (lips.run (2.0), 90000) <= 0.0);

        // A note plays the same again after a reset, its noise too.
        lips.set ("breath", 70.0);
        auto& node = *lips.node;
        node.reset();
        CHECK (lips.run (0.5) == first);

        const std::vector<float> input (512, 0.0f);
        std::vector<float> out (512);
        const std::vector<float> pitch (512, 3.0f);
        const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
        std::array<AudioOutput, 1> outs { AudioOutput { out.data(), out.data() } };
        const std::array modulated { ModulatedParam { lips.indexOf ("pitch"), pitch.data() } };
        ProcessContext context;
        context.numSamples = 512;
        context.channels = 1;
        context.audioInputs = ins;
        context.modulatedParams = modulated;
        context.audioOutputs = outs;
        const auto press = lips.indexOf ("press"); // looked up here, as making a juce::String allocates
        const auto before = allocationViolationCount();

        {
            const ScopedNoAllocation realtime;
            node.process (context);
            node.params().set (press, 80.0f);
            node.process (context);
            node.reset();
            node.process (context);
        }

        CHECK (allocationViolationCount() == before);
    }
}
