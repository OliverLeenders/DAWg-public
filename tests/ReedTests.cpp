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

// Reed (docs/design/sound-nodes.md, ND15): breath, a slit that a reed opens and closes, and a straight pipe or a cone.

using namespace dawg;
using namespace dawg::test;
using namespace dawg::test::blown;
using Catch::Matchers::WithinAbs;

namespace
{
struct Reed : Blown
{
    explicit Reed (const Settings& settings, double specRate = rate)
        : Blown (nodetype::reed, settings, specRate)
    {
    }
};

constexpr double straight = 0.0;
constexpr double cone = 1.0;

// The level of a harmonic against the note's.
[[nodiscard]] double harmonicOf (const std::vector<float>& out, double key, double number)
{
    return levelIn (out, number * frequencyOf (key), out.size() - 12000, 9600)
           - levelIn (out, frequencyOf (key), out.size() - 12000, 9600);
}
} // namespace

TEST_CASE ("Reed is in tune from C2 to C7, however hard it is blown", "[reed]")
{
    for (const auto specRate : { 44100.0, 48000.0, 96000.0 })
        for (const auto bore : { straight, cone })
            for (const auto& [key, cents] :
                 { std::pair { 36.0, 4.0 }, std::pair { 46.0, 4.0 }, std::pair { 47.0, 4.0 }, std::pair { 55.0, 4.0 },
                   std::pair { 64.0, 4.0 }, std::pair { 74.0, 6.0 }, std::pair { 82.0, 6.0 }, std::pair { 90.0, 10.0 },
                   std::pair { 96.0, 20.0 } })
                for (const auto breath : { 18.0, 50.0, 100.0 })
                {
                    CAPTURE (specRate, bore, key, breath);
                    const auto out =
                        Reed ({ { "bore", bore }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } },
                              specRate)
                            .run (0.8, specRate);
                    CHECK (std::abs (centsFrom (out, frequencyOf (key), specRate)) < cents);
                    CHECK (peakOf (out, out.size() / 2) > 0.01);
                    CHECK (peakOf (out) < 2.0);

                    // It is the note itself that sounds, and not one of the pipe's next resonances.
                    const auto level = [&, k = key] (double harmonic)
                    { return std::abs (sineIn (out, harmonic * frequencyOf (k), out.size() / 2, 9600, specRate)); };
                    CHECK (level (1.0) > 4.0 * level (1.5));
                    CHECK (level (1.0) + level (3.0) + level (5.0) > 0.2 * (level (2.0) + level (4.0)));
                }
}

TEST_CASE ("Reed stays in tune at any Bite, Tone, Twang and Air", "[reed]")
{
    for (const auto bore : { straight, cone })
        for (const auto key : { 48.0, 66.0, 81.0 })
            for (const auto breath : { 20.0, 90.0 })
                for (const auto& [id, value] :
                     { std::pair { "bite", 0.0 }, std::pair { "bite", 100.0 }, std::pair { "tone", 0.0 },
                       std::pair { "tone", 100.0 }, std::pair { "twang", 100.0 }, std::pair { "air", 60.0 } })
                {
                    CAPTURE (bore, key, breath, id, value);
                    auto settings =
                        Settings { { "bore", bore }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } };
                    settings[id] = value;
                    // A longer look than elsewhere, which this much air needs.
                    CHECK (std::abs (centsFrom (Reed (settings).run (1.5), frequencyOf (key), rate, 0.6)) < 10.0);
                }
}

TEST_CASE ("Reed blown harder is louder and brighter", "[reed]")
{
    for (const auto bore : { straight, cone })
    {
        CAPTURE (bore);
        auto last = -200.0;
        auto brightness = -200.0;

        for (const auto breath : { 20.0, 45.0, 70.0, 100.0 })
        {
            CAPTURE (breath);
            const auto out = Reed ({ { "bore", bore }, { "breath", breath }, { "air", 0.0 } }).run (0.8);
            const auto level = 20.0 * std::log10 (peakOf (out, 24000));
            const auto high = harmonicOf (out, 60.0, 7.0);
            CHECK (level > last + 1.0);
            CHECK (high > brightness + 1.0);
            last = level;
            brightness = high;
        }
    }
}

TEST_CASE ("Reed on a straight pipe has mostly odd harmonics, and on a cone all of them", "[reed]")
{
    const auto even = [] (double bore)
    {
        const auto out = Reed ({ { "bore", bore }, { "pitch", -8.0 }, { "air", 0.0 } }).run (1.0);
        return harmonicOf (out, 52.0, 2.0) - harmonicOf (out, 52.0, 3.0);
    };
    CHECK (even (straight) < -20.0);
    CHECK (even (cone) > -3.0);
}

TEST_CASE ("Reed speaks from some breath on, and soon", "[reed]")
{
    for (const auto bore : { straight, cone })
    {
        CAPTURE (bore);
        CHECK (peakOf (Reed ({ { "bore", bore }, { "breath", 5.0 }, { "air", 0.0 } }).run (1.0), 40000) < 0.001);
        CHECK (peakOf (Reed ({ { "bore", bore }, { "breath", 16.0 }, { "air", 0.0 } }).run (1.0), 40000) > 0.01);

        const auto speaks = [bore] (double key, double breath)
        {
            const auto out =
                Reed ({ { "bore", bore }, { "pitch", key - 60.0 }, { "breath", breath }, { "air", 0.0 } }).run (1.0);
            const auto half = 0.5 * peakOf (out, 24000);
            const auto at =
                std::ranges::find_if (out, [half] (float x) { return static_cast<double> (std::abs (x)) > half; });
            return 1000.0 * static_cast<double> (at - out.begin()) / rate;
        };
        CHECK (speaks (48.0, 70.0) < 40.0);
        CHECK (speaks (60.0, 70.0) < 25.0);
        CHECK (speaks (72.0, 70.0) < 12.0);
        CHECK (speaks (60.0, 35.0) < 60.0);
    }
}

TEST_CASE ("Reed's Tone, Twang and Air do what they say", "[reed]")
{
    for (const auto bore : { straight, cone })
    {
        CAPTURE (bore);
        const auto levels = [bore] (const char* id, double value, double harmonic)
        {
            const auto out = Reed ({ { "bore", bore }, { "pitch", 5.0 }, { "air", 0.0 }, { id, value } }).run (0.8);
            return harmonicOf (out, 65.0, harmonic);
        };
        CHECK (levels ("tone", 100.0, 9.0) > levels ("tone", 50.0, 9.0) + 3.0);
        CHECK (levels ("tone", 50.0, 9.0) > levels ("tone", 0.0, 9.0) + 10.0);
        CHECK (levels ("twang", 100.0, 4.0) > levels ("twang", 0.0, 4.0) + 12.0);

        const auto between = [bore] (double air)
        {
            const auto out = Reed ({ { "bore", bore }, { "air", air }, { "pitch", 12.0 } }).run (1.0);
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

TEST_CASE ("Reed's harmonics are those its panel shows", "[reed]")
{
    for (const Settings& settings :
         { Settings { { "pitch", 0.0 } }, Settings { { "pitch", 7.0 }, { "bore", cone }, { "tone", 80.0 } },
           Settings { { "pitch", -12.0 }, { "bore", cone }, { "twang", 0.0 } } })
    {
        const auto partials = reedPartials (settings, rate);
        auto quiet = settings;
        quiet["air"] = 0.0;
        const auto out = Reed (quiet).run (1.5);
        REQUIRE (partials.size() >= 4);

        for (const auto& partial : partials)
            if (partial.levelDb > -45.0)
            {
                CAPTURE (partial.frequency);
                CHECK_THAT (levelIn (out, partial.frequency, 48000, 9600), WithinAbs (partial.levelDb, 1.5));
            }
    }

    // In a voice an envelope blows, from a Breath of 0.
    CHECK (reedPartials ({ { "breath", 0.0 } }, rate).size() == reedPartials ({}, rate).size());
}

TEST_CASE ("a slur on Reed is in tune at once and doesn't click, nor does a sudden change of breath", "[reed]")
{
    for (const auto bore : { straight, cone })
        for (const auto interval : { -12.0f, 2.0f, 7.0f, 12.0f })
            for (const auto breath : { 25.0f, 70.0f, 100.0f })
            {
                CAPTURE (bore, interval, breath);
                const Reed reed ({ { "bore", bore }, { "air", 0.0 } });
                const auto before = reed.run (0.6);
                std::vector<float> pitch (24000, interval);
                std::fill (pitch.begin(), pitch.begin() + 100, 0.0f);
                std::vector<float> blown (24000, breath);
                std::fill (blown.begin(), blown.begin() + 100, 70.0f);
                const std::array modulated { ModulatedParam { reed.indexOf ("pitch"), pitch.data() },
                                             ModulatedParam { reed.indexOf ("breath"), blown.data() } };
                const auto out = reed.run (std::vector<float> (24000, 0.0f), modulated);
                CHECK (std::abs (centsFrom (out, frequencyOf (60.0 + static_cast<double> (interval)))) < 5.0);
                const auto usual = std::max (largestStep (before, 14400, 28800), largestStep (out, 12000, 24000));
                CHECK (largestStep (out, 0, 12000) < 2.0 * usual);
                CHECK (peakOf (out, 0, 12000) < 1.8 * std::max (peakOf (before, 14400), peakOf (out, 12000)));
                CHECK (peakOf (out, 2000, 4000) > 0.3 * peakOf (out, 12000));
            }
}

TEST_CASE ("Reed plays the same at any block size", "[reed]")
{
    constexpr size_t length = 9000;
    std::vector<float> pitch (length);
    std::vector<float> breath (length);

    for (size_t n = 0; n < length; ++n)
    {
        pitch[n] = 5.0f * std::sin (0.002f * static_cast<float> (n));
        breath[n] = n < 37 ? 0.0f : 60.0f + 40.0f * std::sin (0.001f * static_cast<float> (n)); // starts within a block
    }

    for (const auto bore : { straight, cone })
    {
        const auto play = [&] (const std::vector<int>& sizes)
        {
            const Reed reed ({ { "bore", bore }, { "air", 40.0 } });
            std::vector<float> joined;
            size_t at = 0;

            for (size_t i = 0; at < length; ++i)
            {
                const auto size = std::min (static_cast<size_t> (sizes[i % sizes.size()]), length - at);
                const std::array modulated { ModulatedParam { reed.indexOf ("pitch"), pitch.data() + at },
                                             ModulatedParam { reed.indexOf ("breath"), breath.data() + at } };
                const auto out = reed.run (std::vector<float> (size, 0.0f), modulated);
                joined.insert (joined.end(), out.begin(), out.end());
                at += size;
            }

            return joined;
        };

        CHECK (play ({ 9000 }) == play ({ 1, 7, 64, 16, 129, 3 }));
    }
}

TEST_CASE ("what goes into a Reed is blown into it", "[reed]")
{
    // A steady pressure is breath, and makes the note.
    const Reed reed ({ { "breath", 0.0 }, { "air", 0.0 } });
    CHECK (peakOf (reed.run (std::vector<float> (24000, 0.5f)), 16000) > 0.05);
    CHECK (peakOf (reed.run (1.0), 40000) <= 0.0);

    // A second note sung into it growls: there is something between the harmonics.
    const auto beside = [] (float sung)
    {
        std::vector<float> voice (48000);

        for (size_t n = 0; n < voice.size(); ++n)
            voice[n] = sung * static_cast<float> (std::sin (twoPi * 90.0 * static_cast<double> (n) / rate));

        const auto out = Reed ({ { "bore", cone }, { "air", 0.0 } }).run (voice);
        return levelIn (out, 2.0 * frequencyOf (60.0) - 90.0, 28800, 19200);
    };
    CHECK (beside (0.2f) > beside (0.0f) + 20.0);
}

TEST_CASE ("Reed stays finite at both ends of every parameter", "[reed]")
{
    const auto& descriptor = Reed (Settings {}).node->descriptor();
    juce::Random random (1);
    std::vector<float> noise (4000);

    for (auto& value : noise)
        value = 2.0f * random.nextFloat() - 1.0f;

    for (unsigned ends = 0; ends < (1u << descriptor.params.size()); ++ends)
    {
        CAPTURE (ends);
        const Reed reed (Settings {});

        for (size_t i = 0; i < descriptor.params.size(); ++i)
            reed.node->params().set (i, (ends >> i & 1u) != 0 ? descriptor.params[i].maxValue
                                                              : descriptor.params[i].minValue);

        const auto out = reed.run (noise);
        CHECK (std::ranges::all_of (out, [] (float x) { return std::isfinite (x) && std::abs (x) < 50.0f; }));
    }

    // It gets over a sample that is no number.
    const Reed reed (Settings {});
    std::vector<float> broken (100, 0.0f);
    broken[50] = std::nanf ("");
    std::ignore = reed.run (broken);
    const auto after = reed.run (1.0);
    CHECK (std::all_of (after.begin() + 100, after.end(), [] (float x) { return std::isfinite (x); }));
    CHECK (peakOf (after, 24000) > 0.05);
}

TEST_CASE ("Reed falls silent, rests, speaks again and allocates nothing", "[reed][realtime]")
{
    for (const auto bore : { straight, cone })
    {
        const Reed reed ({ { "bore", bore }, { "air", 50.0 } });
        const auto first = reed.run (0.5);
        reed.set ("breath", 0.0);
        CHECK (peakOf (reed.run (2.0), 90000) <= 0.0);

        // A note plays the same again after a reset, its noise too.
        reed.set ("breath", 70.0);
        auto& node = *reed.node;
        node.reset();
        CHECK (reed.run (0.5) == first);

        const std::vector<float> input (512, 0.0f);
        std::vector<float> out (512);
        const std::vector<float> pitch (512, 3.0f);
        const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
        std::array<AudioOutput, 1> outs { AudioOutput { out.data(), out.data() } };
        const std::array modulated { ModulatedParam { reed.indexOf ("pitch"), pitch.data() } };
        ProcessContext context;
        context.numSamples = 512;
        context.channels = 1;
        context.audioInputs = ins;
        context.modulatedParams = modulated;
        context.audioOutputs = outs;
        const auto bite = reed.indexOf ("bite"); // looked up here, as making a juce::String allocates
        const auto before = allocationViolationCount();

        {
            const ScopedNoAllocation realtime;
            node.process (context);
            node.params().set (bite, 80.0f);
            node.process (context);
            node.reset();
            node.process (context);
        }

        CHECK (allocationViolationCount() == before);
    }
}
