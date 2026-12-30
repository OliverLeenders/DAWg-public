#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <random>

// OTT (docs/design/modern-bass.md, MB1-MB4).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr int largestBlock = 2048;

// A frequency well inside each band.
constexpr double lowHz = 40.0;
constexpr double midHz = 500.0;
constexpr double highHz = 8000.0;

[[nodiscard]] size_t samplesIn (double seconds)
{
    return static_cast<size_t> (std::llround (seconds * sampleRate));
}

[[nodiscard]] double gainOf (double db)
{
    return std::pow (10.0, db / 20.0);
}

[[nodiscard]] std::vector<float> noise (double seconds, unsigned seed = 1, float amplitude = 0.25f)
{
    std::mt19937 random (seed);
    std::uniform_real_distribution<float> uniform (-amplitude, amplitude);
    std::vector<float> result (samplesIn (seconds));

    for (auto& sample : result)
        sample = uniform (random);

    return result;
}

// A sine whose RMS level is `db`.
[[nodiscard]] std::vector<float> tone (double hz, double seconds, double db)
{
    std::vector<float> result (samplesIn (seconds));
    const auto amplitude = std::numbers::sqrt2 * gainOf (db);

    for (size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<float> (
            amplitude * std::sin (2.0 * std::numbers::pi * hz * static_cast<double> (i) / sampleRate));

    return result;
}

[[nodiscard]] double levelDb (const std::vector<float>& signal, double from, double to)
{
    auto sum = 0.0;
    const auto first = samplesIn (from);
    const auto last = std::min (samplesIn (to), signal.size());

    for (auto i = first; i < last; ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return 10.0 * std::log10 (sum / static_cast<double> (std::max<size_t> (last - first, 1)) + 1.0e-20);
}

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

using Values = std::map<juce::String, float>;

struct Ott
{
    explicit Ott (const Values& values = {})
        : node (NodeRegistry::builtin().create (nodetype::ott))
    {
        REQUIRE (node != nullptr);
        set (values);
        node->prepare ({ sampleRate, largestBlock });
    }

    void set (const Values& values) const
    {
        for (const auto& [id, value] : values)
        {
            const auto index = node->descriptor().indexOfParam (id);
            REQUIRE (index >= 0);
            node->params().set (static_cast<size_t> (index), value);
        }
    }

    // Runs it; `depths`, if given, moves Depth sample by sample.
    [[nodiscard]] Stereo run (const std::vector<float>& left, const std::vector<float>& right, int block = 512,
                              const std::vector<float>* depths = nullptr, int channels = 2) const
    {
        Stereo result { std::vector<float> (left.size()), std::vector<float> (left.size()) };
        std::array<ModulatedParam, 1> modulated {};
        std::vector<AudioInput> inputs (node->descriptor().inputs.size(), AudioInput { nullptr, nullptr });

        for (size_t at = 0; at < left.size(); at += static_cast<size_t> (block))
        {
            const auto count = std::min (static_cast<size_t> (block), left.size() - at);
            inputs[0] = { left.data() + at, right.data() + at };
            const std::array<AudioOutput, 1> outputs { AudioOutput { result.left.data() + at,
                                                                     result.right.data() + at } };
            ProcessContext context;
            context.numSamples = static_cast<int> (count);
            context.channels = channels;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;

            if (depths != nullptr)
            {
                modulated[0] = { 0, depths->data() + at };
                context.modulatedParams = modulated;
            }

            const ScopedNoAllocation guard;
            node->process (context);
        }

        return result;
    }

    [[nodiscard]] Stereo run (const std::vector<float>& both) const { return run (both, both); }

    std::unique_ptr<Node> node;
};

// The level a steady tone settles at. The crossovers are far from it unless `values` says otherwise: a little of any tone comes
// through in the bands beside its own, which turn it up, and at the usual crossovers that is a decibel or two.
[[nodiscard]] double settled (double hz, double db, Values values = {})
{
    values.insert ({ "lowCross", hz < 200.0 ? 500.0f : 40.0f });
    values.insert ({ "highCross", hz > 2000.0 ? 800.0f : 10000.0f });
    return levelDb (Ott (values).run (tone (hz, 3.0, db)).left, 2.0, 3.0);
}
} // namespace

TEST_CASE ("OTT brings each band to about the same level, whatever goes in", "[ott]")
{
    for (const auto hz : { lowHz, midHz, highHz })
    {
        INFO (hz << " Hz");
        const auto loud = settled (hz, -6.0);
        const auto quiet = settled (hz, -46.0);

        // 40 dB apart going in.
        CHECK (loud > quiet);
        CHECK (loud - quiet < 12.0);

        // What is loud comes out quieter, and what is quiet comes out louder.
        CHECK (loud < -12.0);
        CHECK (quiet > -36.0);
    }
}

TEST_CASE ("OTT's bands don't wait for each other", "[ott]")
{
    // A quiet high tone under a loud low one is turned up as if it were alone: that is what makes a growl bright.
    const Values apart { { "highCross", 800.0f } };
    const auto low = tone (lowHz, 3.0, -9.0);
    const auto high = tone (highHz, 3.0, -50.0);
    std::vector<float> both (low.size());
    std::ranges::transform (low, high, both.begin(), std::plus<>());

    const auto together = Ott (apart).run (both).left;
    const auto alone = Ott (apart).run (low).left;
    std::vector<float> rest (low.size());
    std::ranges::transform (together, alone, rest.begin(), std::minus<>());
    CHECK_THAT (levelDb (rest, 2.0, 3.0), WithinAbs (settled (highHz, -50.0, { { "lowCross", 88.3f } }), 0.3));
}

TEST_CASE ("OTT's Upward and Downward each do half of it", "[ott]")
{
    const auto change = [] (double db, const Values& values) { return settled (midHz, db, values) - db; };

    // With both off only the make-up is left, the same at any level.
    const Values neither { { "up", 0.0f }, { "down", 0.0f } };
    CHECK_THAT (change (-6.0, neither), WithinAbs (change (-60.0, neither), 0.05));

    const Values onlyUp { { "down", 0.0f } };
    CHECK_THAT (change (-6.0, onlyUp), WithinAbs (change (-6.0, neither), 0.05));
    CHECK (change (-60.0, onlyUp) > change (-60.0, neither) + 6.0);

    const Values onlyDown { { "up", 0.0f } };
    CHECK_THAT (change (-60.0, onlyDown), WithinAbs (change (-60.0, neither), 0.05));
    CHECK (change (-6.0, onlyDown) < change (-6.0, neither) - 12.0);
}

TEST_CASE ("OTT's Depth at 0 leaves every level alone, and is halfway in decibels at 50", "[ott]")
{
    for (const auto hz : { lowHz, midHz, highHz })
        for (const auto db : { -6.0, -50.0 })
        {
            INFO (hz << " Hz at " << db << " dB");
            const auto full = settled (hz, db);
            CHECK_THAT (settled (hz, db, { { "depth", 0.0f } }), WithinAbs (db, 0.1));
            CHECK_THAT (settled (hz, db, { { "depth", 50.0f } }), WithinAbs ((full + db) / 2.0, 0.3));
        }
}

TEST_CASE ("OTT's band levels and Output are plain gains, and its Input drives it harder", "[ott]")
{
    CHECK_THAT (settled (lowHz, -20.0, { { "low", 6.0f } }), WithinAbs (settled (lowHz, -20.0) + 6.0, 0.05));
    CHECK_THAT (settled (midHz, -20.0, { { "mid", -6.0f } }), WithinAbs (settled (midHz, -20.0) - 6.0, 0.05));
    CHECK_THAT (settled (highHz, -20.0, { { "high", 6.0f } }), WithinAbs (settled (highHz, -20.0) + 6.0, 0.05));
    CHECK_THAT (settled (midHz, -20.0, { { "output", -9.0f } }), WithinAbs (settled (midHz, -20.0) - 9.0, 0.05));
    CHECK_THAT (settled (midHz, -30.0, { { "input", 12.0f } }), WithinAbs (settled (midHz, -18.0), 0.05));
}

TEST_CASE ("OTT's crossovers say which band a tone is in", "[ott]")
{
    // At 200 Hz the middle band is in charge, until the low crossover goes above it.
    const Values middleOff { { "up", 0.0f }, { "mid", -24.0f }, { "lowCross", 88.3f } };
    const Values middleOffBelow { { "up", 0.0f }, { "mid", -24.0f }, { "lowCross", 500.0f } };
    CHECK (settled (200.0, -20.0, middleOffBelow) > settled (200.0, -20.0, middleOff) + 6.0);
}

TEST_CASE ("OTT lets silence be silence, and a fading note go", "[ott]")
{
    const auto quiet = Ott().run (std::vector<float> (samplesIn (0.5)));
    CHECK (std::ranges::all_of (quiet.left, [] (float v) { return std::abs (v) <= 0.0f; }));

    // Below -100 dB nothing is turned up any more, only made up for.
    CHECK (settled (midHz, -110.0) < -95.0);

    // On the way there the sound never gets louder while it goes in quieter.
    auto last = settled (midHz, -40.0);

    for (auto db = -50.0; db >= -120.0; db -= 10.0)
    {
        INFO (db << " dB");
        const auto now = settled (midHz, db);
        CHECK (now < last);
        last = now;
    }
}

TEST_CASE ("OTT's Time is how long it takes", "[ott]")
{
    // From quiet to loud: how long until it is within 3 dB of where it settles.
    const auto settles = [] (float time)
    {
        auto input = tone (midHz, 1.0, -45.0);
        const auto loud = tone (midHz, 3.0, -9.0);
        input.insert (input.end(), loud.begin(), loud.end());
        const auto heard = Ott ({ { "time", time } }).run (input).left;
        const auto end = levelDb (heard, 3.5, 4.0);
        auto at = 1.0;

        while (at < 3.9 && levelDb (heard, at, at + 0.004) > end + 3.0)
            at += 0.004;

        return at - 1.0;
    };
    const auto quick = settles (25.0f);
    const auto usual = settles (100.0f);
    const auto slow = settles (400.0f);
    CHECK (quick < 0.5 * usual);
    CHECK (slow > 2.5 * usual);
}

TEST_CASE ("OTT turns both channels alike, by the louder", "[ott]")
{
    const auto loud = tone (midHz, 3.0, -9.0);
    const auto quiet = tone (midHz, 3.0, -29.0);
    const auto heard = Ott().run (loud, quiet);
    CHECK_THAT (levelDb (heard.left, 2.0, 3.0) - levelDb (heard.right, 2.0, 3.0), WithinAbs (20.0, 0.05));

    // In mono it does the same as to two equal channels.
    const auto both = Ott().run (loud);
    CHECK (Ott().run (loud, loud, 512, nullptr, 1).left == both.left);
    CHECK (both.left == both.right);
}

TEST_CASE ("OTT gives the same at any block size, also while Depth is modulated", "[ott]")
{
    const auto left = noise (0.5, 3);
    const auto right = noise (0.5, 4);
    std::vector<float> depths (left.size());

    for (size_t i = 0; i < depths.size(); ++i)
        depths[i] = 50.0f + 50.0f * std::sin (static_cast<float> (i) * 0.001f);

    for (const auto modulated : { false, true })
    {
        const auto* modulation = modulated ? &depths : nullptr;
        const auto whole = Ott().run (left, right, 2048, modulation);

        for (const auto block : { 1, 7, 64, 480 })
        {
            INFO ("blocks of " << block << (modulated ? ", modulated" : ""));
            const auto split = Ott().run (left, right, block, modulation);
            auto apart = 0.0f;

            // The gain moves on in steps of a block at most, so only rounding differs.
            for (size_t i = 0; i < left.size(); ++i)
                apart = std::max (
                    { apart, std::abs (split.left[i] - whole.left[i]), std::abs (split.right[i] - whole.right[i]) });

            CHECK (apart < 1.0e-5f);
        }
    }
}

TEST_CASE ("OTT stays finite and within bounds at both ends of every parameter", "[ott]")
{
    const auto info = NodeRegistry::builtin().create (nodetype::ott);
    const auto input = noise (0.3, 5, 1.0f);

    for (const auto& param : info->descriptor().params)
        for (const auto value : { param.minValue, param.maxValue })
        {
            INFO (param.id << " " << value);
            const Ott ott;
            (void) ott.run (input);
            ott.set ({ { param.id, value } });
            const auto heard = ott.run (input);

            for (const auto& side : { heard.left, heard.right })
                CHECK (std::ranges::all_of (side, [] (float v) { return std::isfinite (v) && std::abs (v) < 32.0f; }));
        }
}

TEST_CASE ("OTT starts afresh after a reset", "[ott]")
{
    const Ott ott ({ { "time", 50.0f } });
    const auto input = noise (0.3);
    const auto first = ott.run (input);
    auto& node = *ott.node;
    node.reset();
    const auto again = ott.run (input);
    CHECK (again.left == first.left);
    CHECK (again.right == first.right);
}
