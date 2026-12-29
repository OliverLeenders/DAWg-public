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

// Rotary (docs/design/sound-nodes.md, ND9 and section 7).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr int largestBlock = 2048;
constexpr double hornRadius = 0.19;
constexpr double soundSpeed = 343.0;

[[nodiscard]] size_t samplesIn (double seconds)
{
    return static_cast<size_t> (std::llround (seconds * sampleRate));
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

[[nodiscard]] std::vector<float> tone (double hz, double seconds, double amplitude = 0.5)
{
    std::vector<float> result (samplesIn (seconds));

    for (size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<float> (
            amplitude * std::sin (2.0 * std::numbers::pi * hz * static_cast<double> (i) / sampleRate));

    return result;
}

[[nodiscard]] double rms (const std::vector<float>& signal, double from, double to)
{
    auto sum = 0.0;
    const auto first = samplesIn (from);
    const auto last = std::min (samplesIn (to), signal.size());

    for (auto i = first; i < last; ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return std::sqrt (sum / static_cast<double> (std::max<size_t> (last - first, 1)));
}

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

struct Cabinet
{
    explicit Cabinet (const std::map<juce::String, float>& values)
        : node (NodeRegistry::builtin().create (nodetype::rotary))
    {
        REQUIRE (node != nullptr);
        set (values);
        node->prepare ({ sampleRate, largestBlock });
    }

    void set (const std::map<juce::String, float>& values) const
    {
        for (const auto& [id, value] : values)
        {
            const auto index = node->descriptor().indexOfParam (id);
            REQUIRE (index >= 0);
            node->params().set (static_cast<size_t> (index), value);
        }
    }

    // Runs it; `speeds`, if given, moves Speed sample by sample.
    [[nodiscard]] Stereo run (const std::vector<float>& left, const std::vector<float>& right, int block = 512,
                              const std::vector<float>* speeds = nullptr) const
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
            context.audioInputs = inputs;
            context.audioOutputs = outputs;

            if (speeds != nullptr)
            {
                modulated[0] = { 0, speeds->data() + at };
                context.modulatedParams = modulated;
            }

            const ScopedNoAllocation guard;
            node->process (context);
        }

        return result;
    }

    [[nodiscard]] Stereo run (const std::vector<float>& mono, int block = 512) const { return run (mono, mono, block); }

    void wait (double seconds) const { (void) run (std::vector<float> (samplesIn (seconds))); }

    [[nodiscard]] double meter (const char* id) const { return static_cast<double> (node->meters()[id]); }

    std::unique_ptr<Node> node;
};
} // namespace

TEST_CASE ("Rotary turns its horn and its drum at the cabinet's speeds", "[rotary]")
{
    Cabinet cabinet ({ { "speed", 0.0f } });
    cabinet.wait (0.5);
    CHECK_THAT (cabinet.meter ("hornHz"), WithinRel (48.0 / 60.0, 1.0e-4));
    CHECK_THAT (cabinet.meter ("drumHz"), WithinRel (40.0 / 60.0, 1.0e-4));
    CHECK_THAT (cabinet.meter ("horn"), WithinAbs (0.4, 0.001)); // it starts at the front

    Cabinet fast ({ { "speed", 100.0f }, { "horn", 50.0f }, { "drum", 200.0f } });
    fast.wait (0.1);
    CHECK_THAT (fast.meter ("hornHz"), WithinRel (200.0 / 60.0, 1.0e-4));
    CHECK_THAT (fast.meter ("drumHz"), WithinRel (680.0 / 60.0, 1.0e-4));
}

TEST_CASE ("Rotary takes its time to change speed, and the drum five times as long", "[rotary]")
{
    for (const auto runUp : { 0.5f, 2.0f })
    {
        INFO (runUp);
        Cabinet cabinet ({ { "runUp", runUp } });
        cabinet.wait (0.1);
        cabinet.set ({ { "speed", 100.0f } });
        const auto horn = [&] { return (cabinet.meter ("hornHz") - 0.8) / (400.0 / 60.0 - 0.8); };
        const auto drum = [&] { return (cabinet.meter ("drumHz") - 40.0 / 60.0) / (300.0 / 60.0); };

        cabinet.wait (static_cast<double> (runUp));
        CHECK_THAT (horn(), WithinAbs (0.95, 0.01));
        CHECK (drum() < 0.5);
        cabinet.wait (4.0 * static_cast<double> (runUp));
        CHECK_THAT (drum(), WithinAbs (0.95, 0.01));
    }
}

TEST_CASE ("Rotary's horn moves the sound as far as it is long", "[rotary]")
{
    // Clicks from far away: the first to arrive comes straight from the horn, whose mouth moves by its diameter.
    Cabinet cabinet ({ { "speed", 100.0f }, { "distance", 200.0f }, { "width", 0.0f } });
    constexpr size_t apart = 480;
    std::vector<float> clicks (samplesIn (0.6));

    for (size_t i = 0; i < clicks.size(); i += apart)
        clicks[i] = 0.5f;

    const auto heard = cabinet.run (clicks).left;
    auto earliest = 1.0e9;
    auto latest = 0.0;

    for (size_t start = 0; start + apart <= heard.size(); start += apart)
    {
        size_t at = 0;

        for (size_t i = 1; i + 1 < apart; ++i)
            if (std::abs (heard[start + i]) > std::abs (heard[start + at]))
                at = i;

        // Away from the microphone the wall's sound is the louder one, and comes later still.
        const auto delay = static_cast<double> (at);
        earliest = std::min (earliest, delay);
        latest = std::max (latest, delay);
    }

    const auto diameter = 2.0 * hornRadius / soundSpeed * sampleRate;
    CHECK (latest - earliest > 0.9 * diameter);
    CHECK (latest - earliest < 2.0 * diameter);
}

TEST_CASE ("Rotary bends the pitch by the speed of the horn's mouth", "[rotary]")
{
    // Far away and with the horn passing by, the sound that comes straight to the microphone is higher or lower by v / c.
    const auto hz = 400.0 / 60.0;
    const auto swing = 2.0 * std::numbers::pi * hz * hornRadius / soundSpeed;
    Cabinet cabinet ({ { "speed", 100.0f }, { "distance", 200.0f }, { "width", 0.0f } });
    const auto heard = cabinet.run (tone (3000.0, 2.0)).left;

    // How strong a frequency is, over whole turns.
    const auto level = [&] (double frequency)
    {
        auto re = 0.0;
        auto im = 0.0;
        const auto first = samplesIn (0.05);
        const auto count = samplesIn (9.0 / hz);

        for (size_t i = 0; i < count; ++i)
        {
            const auto window =
                0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * static_cast<double> (i) / static_cast<double> (count));
            const auto angle = 2.0 * std::numbers::pi * frequency * static_cast<double> (i) / sampleRate;
            re += window * static_cast<double> (heard[first + i]) * std::cos (angle);
            im += window * static_cast<double> (heard[first + i]) * std::sin (angle);
        }

        return re * re + im * im;
    };

    // The sidebands lie a turn apart. All but a little of the sound is within the swing, and it reaches almost to its ends.
    auto all = 0.0;
    auto inside = 0.0;
    auto edge = 0.0;

    for (int k = -30; k <= 30; ++k)
    {
        const auto power = level (3000.0 + k * hz);
        const auto reach = std::abs (k * hz) / (3000.0 * swing);
        all += power;
        inside += reach < 1.25 ? power : 0.0;
        edge += reach > 0.75 && reach < 1.25 ? power : 0.0;
    }

    CHECK (inside / all > 0.98);
    CHECK (edge / all > 0.1);
}

TEST_CASE ("Rotary's Brake brings it to rest facing the front, and then nothing moves", "[rotary]")
{
    Cabinet cabinet ({ { "speed", 100.0f }, { "runUp", 0.3f } });
    cabinet.wait (0.37);
    cabinet.set ({ { "brake", 1.0f } });
    cabinet.wait (20.0);
    CHECK_THAT (cabinet.meter ("horn"), WithinAbs (0.0, 1.0e-6));
    CHECK_THAT (cabinet.meter ("drum"), WithinAbs (0.0, 1.0e-6));
    CHECK_THAT (cabinet.meter ("hornHz"), WithinAbs (0.0, 1.0e-6));

    const auto heard = cabinet.run (tone (1000.0, 1.0));

    for (int i = 1; i < 10; ++i)
        CHECK_THAT (rms (heard.left, 0.1 * i, 0.1 * (i + 1)), WithinRel (rms (heard.left, 0.1, 0.2), 1.0e-3));

    // Facing the front it is the same for both microphones.
    CHECK_THAT (rms (heard.right, 0.1, 0.9), WithinRel (rms (heard.left, 0.1, 0.9), 1.0e-4));

    cabinet.set ({ { "brake", 0.0f } });
    cabinet.wait (3.0);
    CHECK_THAT (cabinet.meter ("hornHz"), WithinRel (400.0 / 60.0, 0.01));
}

TEST_CASE ("Rotary is about as loud as what goes in, at any speed", "[rotary]")
{
    const auto input = noise (6.0);

    for (const auto speed : { 0.0f, 100.0f })
        for (const auto distance : { 30.0f, 50.0f, 200.0f })
        {
            INFO (speed << " " << distance);
            const auto heard = Cabinet ({ { "speed", speed }, { "distance", distance } }).run (input);
            const auto change = 20.0 * std::log10 (rms (heard.left, 0.5, 6.0) / rms (input, 0.5, 6.0));
            CHECK_THAT (change, WithinAbs (0.0, 2.0));
        }

    for (const auto hz : { 80.0, 200.0, 500.0, 1200.0, 3000.0 })
    {
        const auto in = tone (hz, 6.0);
        const auto heard = Cabinet ({ { "speed", 100.0f } }).run (in);
        const auto change = 20.0 * std::log10 (rms (heard.left, 0.5, 6.0) / rms (in, 0.5, 6.0));
        INFO (hz);
        CHECK_THAT (change, WithinAbs (0.0, 3.0));
    }
}

TEST_CASE ("Rotary's Width is how far apart the microphones hear", "[rotary]")
{
    const auto input = noise (1.0);
    const auto together = Cabinet ({ { "speed", 100.0f }, { "width", 0.0f } }).run (input);
    const auto apart = Cabinet ({ { "speed", 100.0f }, { "width", 180.0f } }).run (input);
    auto same = 0.0;
    auto different = 0.0;

    for (size_t i = samplesIn (0.1); i < input.size(); ++i)
    {
        same = std::max (same, static_cast<double> (std::abs (together.left[i] - together.right[i])));
        different = std::max (different, static_cast<double> (std::abs (apart.left[i] - apart.right[i])));
    }

    CHECK (same < 1.0e-6);
    CHECK (different > 0.1);
}

TEST_CASE ("Rotary's Mix at 0 leaves the signal alone, and its Drive at 0 adds nothing", "[rotary]")
{
    const auto left = noise (0.2, 1);
    const auto right = noise (0.2, 2);
    const auto dry = Cabinet ({ { "mix", 0.0f }, { "drive", 24.0f } }).run (left, right);
    CHECK (dry.left == left);
    CHECK (dry.right == right);

    // At Drive 0 half as much in is half as much out; at 24 a quiet sound comes up, and a loud one stays about where it was.
    const auto levelOf = [] (float drive, double amplitude)
    {
        return rms (Cabinet ({ { "brake", 1.0f }, { "drive", drive } }).run (tone (300.0, 0.5, amplitude)).left, 0.1,
                    0.5);
    };
    CHECK_THAT (levelOf (0.0f, 0.5) / levelOf (0.0f, 0.05), WithinRel (10.0, 1.0e-3));
    CHECK (levelOf (24.0f, 0.02) > 5.0 * levelOf (0.0f, 0.02));
    CHECK (levelOf (24.0f, 1.0) < 1.5 * levelOf (0.0f, 1.0));
}

TEST_CASE ("Rotary gives the same at any block size, also while Speed is modulated", "[rotary]")
{
    const auto left = noise (0.5, 3);
    const auto right = noise (0.5, 4);
    std::vector<float> speeds (left.size());

    for (size_t i = 0; i < speeds.size(); ++i)
        speeds[i] = 50.0f + 50.0f * std::sin (static_cast<float> (i) * 0.001f);

    for (const auto modulated : { false, true })
    {
        const auto* modulation = modulated ? &speeds : nullptr;
        const auto whole = Cabinet ({ { "drive", 6.0f } }).run (left, right, 2048, modulation);

        for (const auto block : { 1, 7, 64, 480 })
        {
            const auto split = Cabinet ({ { "drive", 6.0f } }).run (left, right, block, modulation);
            CHECK (split.left == whole.left);
            CHECK (split.right == whole.right);
        }
    }
}

TEST_CASE ("Rotary stays finite and within bounds at both ends of every parameter", "[rotary]")
{
    const auto info = NodeRegistry::builtin().create (nodetype::rotary);
    const auto input = noise (0.3, 5, 1.0f);

    for (const auto& param : info->descriptor().params)
        for (const auto value : { param.minValue, param.maxValue })
        {
            INFO (param.id << " " << value);
            Cabinet cabinet ({ { "speed", 100.0f } });
            (void) cabinet.run (input);
            cabinet.set ({ { param.id, value } });
            const auto heard = cabinet.run (input);

            for (const auto& side : { heard.left, heard.right })
                CHECK (std::ranges::all_of (side, [] (float v) { return std::isfinite (v) && std::abs (v) < 8.0f; }));
        }
}

TEST_CASE ("Rotary is silent after silence, and starts afresh after a reset", "[rotary]")
{
    Cabinet cabinet ({ { "speed", 100.0f }, { "drive", 12.0f } });
    const auto input = noise (0.3);
    const auto first = cabinet.run (input);
    cabinet.wait (0.5);
    const auto quiet = cabinet.run (std::vector<float> (4800));
    CHECK (std::ranges::all_of (quiet.left, [] (float v) { return std::abs (v) < 1.0e-6f; }));

    auto& rotary = *cabinet.node;
    rotary.reset();
    const auto again = cabinet.run (input);
    CHECK (again.left == first.left);
    CHECK (again.right == first.right);
}
