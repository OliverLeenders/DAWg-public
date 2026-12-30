#pragma once

#include "TestUtils.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <memory>
#include <span>
#include <vector>

/**
    What the tests of the nodes that are blown share, Pipe and Reed: a node on its own with nothing but breath, and what is heard.
*/
namespace dawg::test::blown
{

inline constexpr double rate = 48000.0;
inline constexpr double twoPi = juce::MathConstants<double>::twoPi;
using Settings = std::map<juce::String, double>;

struct Blown
{
    explicit Blown (const char* type, const Settings& settings, double specRate = rate)
        : node (NodeRegistry::builtin().create (type))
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

[[nodiscard]] inline double frequencyOf (double key)
{
    return 440.0 * std::exp2 ((key - 69.0) / 12.0);
}

[[nodiscard]] inline double peakOf (const std::vector<float>& x, size_t from = 0, size_t count = 1u << 30u)
{
    double peak = 0.0;

    for (auto n = from; n < std::min (x.size(), from + count); ++n)
        peak = std::max (peak, std::abs (static_cast<double> (x[n])));

    return peak;
}

[[nodiscard]] inline double largestStep (const std::vector<float>& x, size_t from, size_t to)
{
    double step = 0.0;

    for (auto n = std::max<size_t> (1, from); n < to; ++n)
        step = std::max (step, std::abs (static_cast<double> (x[n]) - static_cast<double> (x[n - 1])));

    return step;
}

// A sine's size and phase in a stretch of the sound.
[[nodiscard]] inline std::complex<double> sineIn (const std::vector<float>& x, double frequency, size_t from,
                                                  size_t length, double specRate = rate)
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

[[nodiscard]] inline double levelIn (const std::vector<float>& x, double frequency, size_t from, size_t length)
{
    return 20.0 * std::log10 (std::abs (sineIn (x, frequency, from, length)) + 1.0e-9);
}

// How far the sound is from a frequency it is close to, in cents.
[[nodiscard]] inline double centsFrom (const std::vector<float>& x, double frequency, double specRate = rate,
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

} // namespace dawg::test::blown
