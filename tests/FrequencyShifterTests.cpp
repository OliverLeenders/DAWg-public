#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <random>

// Frequency Shifter (docs/design/modern-bass.md, MB7).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr int largestBlock = 2048;
constexpr double rate = 48000.0;

using Values = std::map<juce::String, float>;

[[nodiscard]] size_t samplesIn (double seconds, double sampleRateHz = rate)
{
    return static_cast<size_t> (std::llround (seconds * sampleRateHz));
}

[[nodiscard]] std::vector<float> tone (double hz, double seconds, double sampleRateHz = rate, double amplitude = 0.5)
{
    std::vector<float> result (samplesIn (seconds, sampleRateHz));

    for (size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<float> (
            amplitude * std::sin (2.0 * std::numbers::pi * hz * static_cast<double> (i) / sampleRateHz));

    return result;
}

[[nodiscard]] std::vector<float> noise (double seconds, unsigned seed, float amplitude = 0.25f)
{
    std::mt19937 random (seed);
    std::uniform_real_distribution<float> uniform (-amplitude, amplitude);
    std::vector<float> result (samplesIn (seconds));

    for (auto& sample : result)
        sample = uniform (random);

    return result;
}

// The amplitude at a frequency in the second half of a signal, in dB against `tone`'s own.
[[nodiscard]] double levelAt (const std::vector<float>& signal, double hz, double sampleRateHz = rate)
{
    const auto first = signal.size() / 2;
    const auto length = signal.size() - first;
    std::complex<double> sum;

    for (size_t i = 0; i < length; ++i)
    {
        const auto at = 2.0 * std::numbers::pi * static_cast<double> (i) / static_cast<double> (length);
        const auto window = 0.42 - 0.5 * std::cos (at) + 0.08 * std::cos (2.0 * at);
        sum += window * static_cast<double> (signal[first + i])
               * std::polar (1.0, -2.0 * std::numbers::pi * hz * static_cast<double> (i) / sampleRateHz);
    }

    return 20.0 * std::log10 (2.0 * std::abs (sum) / (0.42 * static_cast<double> (length)) / 0.5 + 1.0e-12);
}

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

struct Shifter
{
    explicit Shifter (const Values& values = {}, double sampleRateHz = rate)
        : node (NodeRegistry::builtin().create (nodetype::frequencyShifter))
    {
        REQUIRE (node != nullptr);
        set (values);
        node->prepare ({ sampleRateHz, largestBlock });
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

    // Runs it; `shifts`, if given, moves Shift sample by sample.
    [[nodiscard]] Stereo run (const std::vector<float>& left, const std::vector<float>& right, int block = 512,
                              const std::vector<float>* shifts = nullptr) const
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
            context.channels = 2;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;

            if (shifts != nullptr)
            {
                modulated[0] = { 0, shifts->data() + at };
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
} // namespace

TEST_CASE ("Frequency Shifter moves a tone by its Shift, and only that way", "[shifter]")
{
    const auto sampleRateHz = GENERATE (44100.0, 48000.0, 96000.0);
    const auto shift = GENERATE (100.0f, -30.0f, 1500.0f);

    for (const auto hz : { 40.0, 440.0, 5000.0, 15000.0 })
    {
        INFO (sampleRateHz << " Hz rate, " << hz << " Hz by " << shift);
        const auto heard = Shifter ({ { "shift", shift } }, sampleRateHz).run (tone (hz, 1.0, sampleRateHz)).left;
        CHECK_THAT (levelAt (heard, hz + static_cast<double> (shift), sampleRateHz), WithinAbs (0.0, 0.05));
        CHECK (levelAt (heard, std::abs (hz - static_cast<double> (shift)), sampleRateHz) < -60.0);
        CHECK (levelAt (heard, hz, sampleRateHz) < -60.0);
    }
}

TEST_CASE ("Frequency Shifter moves every overtone by the same hertz, through zero if need be", "[shifter]")
{
    auto chord = tone (300.0, 1.0);

    for (const auto hz : { 600.0, 900.0 })
        std::ranges::transform (chord, tone (hz, 1.0), chord.begin(), std::plus<>());

    const auto up = Shifter ({ { "shift", 50.0f } }).run (chord).left;

    for (const auto hz : { 350.0, 650.0, 950.0 })
        CHECK_THAT (levelAt (up, hz), WithinAbs (0.0, 0.05));

    // 300 - 400 is -100, which sounds as 100.
    const auto down = Shifter ({ { "shift", -400.0f } }).run (chord).left;

    for (const auto hz : { 100.0, 200.0, 500.0 })
        CHECK_THAT (levelAt (down, hz), WithinAbs (0.0, 0.05));
}

TEST_CASE ("Frequency Shifter's Fine adds to Shift, and Spread parts the sides", "[shifter]")
{
    const auto heard = Shifter ({ { "shift", 100.0f }, { "fine", 5.0f }, { "spread", 40.0f } }).run (tone (440.0, 1.0));
    CHECK_THAT (levelAt (heard.left, 585.0), WithinAbs (0.0, 0.05));
    CHECK_THAT (levelAt (heard.right, 505.0), WithinAbs (0.0, 0.05));
    CHECK (levelAt (heard.left, 505.0) < -60.0);

    // Shift at 0 and a Spread: opposite ways.
    const auto opposite = Shifter ({ { "shift", 0.0f }, { "spread", 200.0f } }).run (tone (440.0, 1.0));
    CHECK_THAT (levelAt (opposite.left, 640.0), WithinAbs (0.0, 0.05));
    CHECK_THAT (levelAt (opposite.right, 240.0), WithinAbs (0.0, 0.05));
}

TEST_CASE ("Frequency Shifter's sides are alike again once Spread is back at 0", "[shifter]")
{
    const Shifter shifter ({ { "shift", 3.0f }, { "spread", 1.0f } });
    (void) shifter.run (tone (440.0, 0.7));
    shifter.set ({ { "spread", 0.0f } });
    const auto after = shifter.run (tone (440.0, 1.0));
    auto apart = 0.0f;

    for (auto i = after.left.size() / 2; i < after.left.size(); ++i)
        apart = std::max (apart, std::abs (after.left[i] - after.right[i]));

    CHECK (apart < 1.0e-4f);
}

TEST_CASE ("Frequency Shifter half mixed has notches that roll", "[shifter]")
{
    // At 1 Hz every frequency goes through a notch once a second, high ones not when low ones do.
    const auto heard = [] (double hz)
    {
        const auto signal = Shifter ({ { "shift", 1.0f }, { "mix", 50.0f } }).run (tone (hz, 2.0)).left;
        std::vector<double> levels;

        for (size_t at = samplesIn (1.0); at < signal.size(); at += samplesIn (0.02))
        {
            auto sum = 0.0;

            for (size_t i = at; i < at + samplesIn (0.02); ++i)
                sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

            levels.push_back (sum / static_cast<double> (samplesIn (0.02)));
        }

        const auto quietest = std::ranges::min_element (levels);
        CHECK (*quietest < 0.02 * std::ranges::max (levels));
        return static_cast<double> (quietest - levels.begin()) * 0.02;
    };
    const auto apart = std::abs (heard (200.0) - heard (900.0));
    CHECK (std::min (apart, 1.0 - apart) > 0.1);
}

TEST_CASE ("Frequency Shifter's Feedback adds the shift again and again", "[shifter]")
{
    const auto heard = Shifter ({ { "shift", 200.0f }, { "feedback", 50.0f } }).run (tone (440.0, 1.0)).left;
    CHECK_THAT (levelAt (heard, 640.0), WithinAbs (0.0, 0.2));
    CHECK_THAT (levelAt (heard, 840.0), WithinAbs (-6.0, 0.3));
    CHECK_THAT (levelAt (heard, 1040.0), WithinAbs (-12.0, 0.4));
}

TEST_CASE ("Frequency Shifter with Mix at 0 is the input", "[shifter]")
{
    const auto left = noise (0.2, 1);
    const auto right = noise (0.2, 2);
    const auto heard = Shifter ({ { "mix", 0.0f }, { "feedback", 90.0f } }).run (left, right);
    CHECK (heard.left == left);
    CHECK (heard.right == right);
}

TEST_CASE ("Frequency Shifter gives the same at any block size, also while Shift is modulated", "[shifter]")
{
    const auto left = noise (0.3, 3);
    const auto right = noise (0.3, 4);
    std::vector<float> shifts (left.size());

    for (size_t i = 0; i < shifts.size(); ++i)
        shifts[i] = 800.0f * std::sin (static_cast<float> (i) * 0.001f);

    for (const auto modulated : { false, true })
    {
        const auto* modulation = modulated ? &shifts : nullptr;
        const Values values { { "spread", 3.0f }, { "feedback", 50.0f } };
        const auto whole = Shifter (values).run (left, right, 2048, modulation);

        for (const auto block : { 1, 7, 64, 480 })
        {
            INFO ("blocks of " << block << (modulated ? ", modulated" : ""));
            const auto split = Shifter (values).run (left, right, block, modulation);
            auto apart = 0.0f;

            for (size_t i = 0; i < left.size(); ++i)
                apart = std::max (
                    { apart, std::abs (split.left[i] - whole.left[i]), std::abs (split.right[i] - whole.right[i]) });

            CHECK (apart < 1.0e-5f);
        }
    }
}

TEST_CASE ("Frequency Shifter stays finite and within bounds with all its Feedback, at any Shift", "[shifter]")
{
    for (const auto shift : { -2000.0f, -100.0f, 0.0f, 0.1f, 1.0f, 100.0f, 2000.0f })
    {
        INFO ("Shift " << shift);
        const Shifter shifter ({ { "shift", shift }, { "feedback", 90.0f } });

        // A steady value, a tone below what the all-passes get right, and noise.
        for (const auto& signal :
             { std::vector<float> (samplesIn (1.0), 1.0f), tone (8.0, 1.0, rate, 1.0), noise (1.0, 5, 1.0f) })
        {
            const auto heard = shifter.run (signal);
            CHECK (
                std::ranges::all_of (heard.left, [] (float v) { return std::isfinite (v) && std::abs (v) < 12.0f; }));
        }

        // And it dies away.
        const auto rest = shifter.run (std::vector<float> (samplesIn (3.0))).left;
        CHECK (std::all_of (rest.end() - 1000, rest.end(), [] (float v) { return std::abs (v) < 1.0e-4f; }));
    }
}
