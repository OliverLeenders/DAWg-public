#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <span>
#include <tuple>
#include <vector>

// String (docs/design/sound-nodes.md, ND6): a loop that its input plucks, in tune with all its filters.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double rate = 48000.0;
constexpr double twoPi = juce::MathConstants<double>::twoPi;
using Settings = std::map<juce::String, double>;

struct Plucked
{
    explicit Plucked (const Settings& settings, double specRate = rate)
        : node (NodeRegistry::builtin().create (nodetype::string))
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

    std::unique_ptr<Node> node;
};

// One sample, then silence.
[[nodiscard]] std::vector<float> click (double seconds, float size = 0.5f, double specRate = rate)
{
    std::vector<float> values (static_cast<size_t> (seconds * specRate), 0.0f);
    values.front() = size;
    return values;
}

[[nodiscard]] std::vector<float> noise (size_t count, float size)
{
    juce::Random random (1);
    std::vector<float> values (count);

    for (auto& value : values)
        value = size * (2.0f * random.nextFloat() - 1.0f);

    return values;
}

[[nodiscard]] double peakOf (const std::vector<float>& x, size_t from = 0, size_t count = 1u << 30u)
{
    double peak = 0.0;

    for (auto n = from; n < std::min (x.size(), from + count); ++n)
        peak = std::max (peak, std::abs (static_cast<double> (x[n])));

    return peak;
}

[[nodiscard]] double frequencyOf (double key)
{
    return 440.0 * std::exp2 ((key - 69.0) / 12.0);
}

struct Measured
{
    double frequency = 0.0;
    double decaySeconds = 0.0;
};

// A partial's frequency and decay near where it should be: by how much its phase and size change between two moments.
[[nodiscard]] Measured measure (const std::vector<float>& x, double expected, size_t length, size_t apart,
                                double specRate = rate)
{
    const auto at = [&] (double frequency, size_t from)
    {
        std::complex<double> sum;

        for (size_t n = 0; n < length; ++n)
        {
            const auto angle = twoPi * static_cast<double> (n);
            const auto window = 1.0 - std::cos (angle / static_cast<double> (length));
            sum += window * static_cast<double> (x[from + n]) * std::polar (1.0, -angle * frequency / specRate);
        }

        return sum;
    };

    // First close by, where it can't be mistaken for a turn more or less, then over the whole time.
    auto frequency = expected;
    double decay = 0.0;

    for (const auto step : { std::max<size_t> (1, length / 4), apart })
    {
        const auto early = at (frequency, 0);
        const auto late = at (frequency, step);
        const auto time = static_cast<double> (step) / specRate;
        const auto turned =
            std::arg (late / early * std::polar (1.0, std::remainder (-twoPi * frequency * time, twoPi)));
        frequency += turned / (twoPi * time);
        decay = 60.0 * time / (20.0 * std::log10 (std::abs (early) / std::abs (late)));
    }

    return { frequency, decay };
}

[[nodiscard]] double centsBetween (double a, double b)
{
    return 1200.0 * std::log2 (a / b);
}
} // namespace

TEST_CASE ("String is in tune from A0 to C8, however damped and stiff", "[string]")
{
    for (const auto specRate : { 44100.0, 48000.0 })
        for (const auto key : { 21.0, 28.0, 36.0, 48.0, 60.0, 72.0, 84.0, 96.0, 108.0 })
            for (const auto damping : { 0.0, 30.0, 60.0 })
                for (const auto stiffness : { 0.0, 30.0, 50.0, 100.0 })
                {
                    CAPTURE (specRate, key, damping, stiffness);
                    const Settings settings { { "pitch", key - 60.0 },
                                              { "damping", damping },
                                              { "stiffness", stiffness },
                                              { "decayMs", 20000.0 } };
                    const auto out = Plucked (settings, specRate).run (click (0.6, 0.5f, specRate));
                    const auto length = static_cast<size_t> (std::max (0.02, 12.0 / frequencyOf (key)) * specRate);
                    const auto apart = std::min (out.size() - length, static_cast<size_t> (0.1 * specRate));
                    const auto first = measure (out, frequencyOf (key), length, apart, specRate);
                    CHECK (std::abs (centsBetween (first.frequency, frequencyOf (key))) < 1.0);
                }
}

TEST_CASE ("String rings as long as Decay says, on every key", "[string]")
{
    for (const auto key : { 21.0, 36.0, 60.0, 84.0, 96.0 })
        for (const auto decay : { 1000.0, 4000.0, 60000.0 })
            for (const auto stiffness : { 0.0, 50.0 })
            {
                CAPTURE (key, decay, stiffness);
                const auto out = Plucked ({ { "pitch", key - 60.0 },
                                            { "decayMs", decay },
                                            { "stiffness", stiffness },
                                            { "damping", decay > 50000.0 ? 0.0 : 10.0 } })
                                     .run (click (1.5));
                const auto first = measure (out, frequencyOf (key), 24000, 48000);
                CHECK_THAT (first.decaySeconds, WithinRel (decay / 1000.0, 0.05));
            }

    // An envelope on it is a damper: from 4 s to 50 ms.
    const Plucked damped ({ { "pitch", -12.0 } });
    std::ignore = damped.run (click (0.5));
    damped.set ("decayMs", 50.0);
    CHECK (peakOf (damped.run (std::vector<float> (24000, 0.0f)), 12000) < 1.0e-6);
}

TEST_CASE ("String's overtones lie and die where its panel shows them", "[string]")
{
    const Settings settings { { "pitch", -12.0 }, { "stiffness", 50.0 }, { "damping", 40.0 }, { "position", 11.0 } };
    const auto partials = stringPartials (settings, rate);
    const auto out = Plucked (settings).run (click (1.5));
    REQUIRE (partials.size() == 64);

    for (const size_t n : { size_t { 1 }, size_t { 2 }, size_t { 5 }, size_t { 10 }, size_t { 20 } })
    {
        CAPTURE (n);
        const auto& expected = partials[n - 1];
        const auto actual = measure (out, expected.frequency, 12000, 6000);
        CHECK (std::abs (centsBetween (actual.frequency, expected.frequency)) < 1.0);
        CHECK_THAT (actual.decaySeconds, WithinRel (expected.decaySeconds, 0.06));
    }

    // As stiff as a piano's: partial n at n f sqrt (1 + B n²), here with the B of section 2, within what the all-passes can do.
    const auto b = std::exp (-0.0847 * 48.0 - 5.82) + std::exp (0.0926 * 48.0 - 13.64);

    for (size_t n = 2; n * 131 < 4000; ++n)
    {
        const auto k = static_cast<double> (n);
        const auto stiff = k * frequencyOf (48.0) * std::sqrt ((1.0 + b * k * k) / (1.0 + b));
        CHECK (std::abs (centsBetween (partials[n - 1].frequency, stiff)) < 25.0);
    }

    // Not stiff: whole multiples. Struck at half its length: no even ones.
    const auto plain = stringPartials ({ { "damping", 0.0 }, { "position", 50.0 } }, rate);
    CHECK_THAT (plain[9].frequency / plain[0].frequency, WithinRel (10.0, 1.0e-4));
    CHECK (plain[1].levelDb < -60.0);
    CHECK (plain[2].levelDb > -0.1);
    CHECK_THAT (plain[9].decaySeconds, WithinRel (4.0, 0.01)); // and none dies sooner
}

TEST_CASE ("a low String's lower overtones are as sharp as stiff wire's", "[string]")
{
    const auto at = GENERATE (44100.0, 48000.0, 96000.0);
    const auto key = GENERATE (21.0, 33.0, 45.0, 57.0);
    CAPTURE (at, key);
    const auto partials = stringPartials ({ { "pitch", static_cast<float> (key - 60.0) }, { "stiffness", 50.0f } }, at);
    const auto b = std::exp (-0.0847 * key - 5.82) + std::exp (0.0926 * key - 13.64);

    for (size_t n = 2; n <= 8; ++n)
    {
        CAPTURE (n);
        const auto k = static_cast<double> (n);
        const auto stiff = k * frequencyOf (key) * std::sqrt ((1.0 + b * k * k) / (1.0 + b));
        CHECK (std::abs (centsBetween (partials[n - 1].frequency, stiff)) < 12.0);
    }
}

TEST_CASE ("String plays the same at any block size", "[string]")
{
    const Settings settings { { "strings", 3.0 }, { "stiffness", 40.0 }, { "detune", 4.0 }, { "pitch", -5.0 } };
    auto input = noise (9000, 0.2f);
    std::fill (input.begin() + 500, input.begin() + 4001, 0.0f);
    std::fill (input.begin(), input.begin() + 37, 0.0f); // starts within a block
    std::vector<float> pitch (input.size());
    std::vector<float> decay (input.size());

    for (size_t n = 0; n < pitch.size(); ++n)
    {
        pitch[n] = 5.0f * std::sin (0.002f * static_cast<float> (n));
        decay[n] = 2000.0f + 1500.0f * std::sin (0.001f * static_cast<float> (n));
    }

    const auto play = [&] (const std::vector<int>& sizes)
    {
        const Plucked string (settings);
        std::vector<float> joined;
        size_t at = 0;

        for (size_t i = 0; at < input.size(); ++i)
        {
            const auto size = std::min (static_cast<size_t> (sizes[i % sizes.size()]), input.size() - at);
            const std::vector<float> piece (input.begin() + static_cast<std::ptrdiff_t> (at),
                                            input.begin() + static_cast<std::ptrdiff_t> (at + size));
            const std::array modulated { ModulatedParam { string.indexOf ("pitch"), pitch.data() + at },
                                         ModulatedParam { string.indexOf ("decayMs"), decay.data() + at } };
            const auto out = string.run (piece, modulated);
            joined.insert (joined.end(), out.begin(), out.end());
            at += size;
        }

        return joined;
    };

    CHECK (play ({ 9000 }) == play ({ 1, 7, 64, 16, 129, 3 }));
}

TEST_CASE ("bends and stiffness move a ringing String without a click", "[string]")
{
    const auto largestStep = [] (const std::vector<float>& x, size_t from, size_t to)
    {
        double step = 0.0;

        for (auto n = std::max<size_t> (1, from); n < to; ++n)
            step = std::max (step, std::abs (static_cast<double> (x[n]) - static_cast<double> (x[n - 1])));

        return step;
    };

    // A soft pluck, so a click would stand out.
    std::vector<float> soft (24000, 0.0f);

    for (size_t n = 0; n < 400; ++n)
        soft[n] = 0.2f * static_cast<float> (1.0 - std::cos (twoPi * static_cast<double> (n) / 400.0));

    const std::vector<float> silent (24000, 0.0f);

    for (const auto stiffness : { 0.0, 50.0 })
    {
        CAPTURE (stiffness);
        const Plucked string (
            { { "stiffness", stiffness }, { "decayMs", 20000.0 }, { "damping", 30.0 }, { "position", 40.0 } });
        std::ignore = string.run (soft);
        std::vector<float> bend (24000);

        for (size_t n = 0; n < bend.size(); ++n)
            bend[n] = std::min (7.0f, static_cast<float> (n) / 400.0f);

        const std::array modulated { ModulatedParam { string.indexOf ("pitch"), bend.data() } };
        const auto out = string.run (silent, modulated);
        CHECK (peakOf (out, 12000) > 0.02);
        CHECK (largestStep (out, 0, 4000) < 1.5 * largestStep (out, 12000, 24000));
        const auto arrived = measure ({ out.begin() + 12000, out.end() }, frequencyOf (67.0), 6000, 6000);
        CHECK (std::abs (centsBetween (arrived.frequency, frequencyOf (67.0))) < 1.0);
    }

    // Stiffness from nothing, with the string ringing.
    const Plucked string ({ { "decayMs", 20000.0 }, { "position", 40.0 } });
    const auto before = string.run (soft);
    string.set ("stiffness", 50.0);
    const auto out = string.run (silent);
    CHECK (largestStep (out, 0, 4000) < 1.7 * largestStep (before, 12000, 24000));
    const auto arrived = measure ({ out.begin() + 6000, out.end() }, frequencyOf (60.0), 6000, 10000);
    CHECK (std::abs (centsBetween (arrived.frequency, frequencyOf (60.0))) < 1.0);
}

TEST_CASE ("String stays within the limit and finite at both ends of every parameter", "[string]")
{
    std::vector<float> tone (24000);

    for (size_t n = 0; n < tone.size(); ++n)
        tone[n] = static_cast<float> (std::sin (twoPi * frequencyOf (60.0) * static_cast<double> (n) / rate));

    // Driven on and on at its own pitch.
    CHECK (peakOf (Plucked ({ { "decayMs", 60000.0 }, { "damping", 0.0 }, { "position", 50.0 } }).run (tone)) <= 2.0);

    const auto& descriptor = Plucked (Settings {}).node->descriptor();

    for (unsigned ends = 0; ends < (1u << descriptor.params.size()); ++ends)
    {
        CAPTURE (ends);
        const Plucked string (Settings {});

        for (size_t i = 0; i < descriptor.params.size(); ++i)
            string.node->params().set (i, (ends >> i & 1u) != 0 ? descriptor.params[i].maxValue
                                                                : descriptor.params[i].minValue);

        const auto out = string.run (noise (3000, 1.0f));
        CHECK (std::ranges::all_of (out, [] (float x) { return std::isfinite (x) && std::abs (x) <= 2.0f; }));
    }
}

TEST_CASE ("two and three Strings beat as far apart as Detune says, and are as loud as one", "[string]")
{
    const auto run = [] (double strings, double detune)
    {
        return Plucked ({ { "strings", strings },
                          { "detune", detune },
                          { "decayMs", 60000.0 },
                          { "damping", 0.0 },
                          { "position", 50.0 } })
            .run (click (4.0));
    };
    const auto one = run (1.0, 10.0);
    const auto two = run (2.0, 10.0);
    CHECK_THAT (peakOf (two, 0, 200), WithinRel (peakOf (one, 0, 200), 0.05));
    CHECK_THAT (peakOf (run (3.0, 10.0), 0, 200), WithinRel (peakOf (one, 0, 200), 0.05));

    // 10 cents at C4 are 1.511 Hz: silent after half a turn, and back after a whole one.
    const auto beat = frequencyOf (60.0) * (std::exp2 (10.0 / 1200.0) - 1.0);
    const auto fundamental = [&two] (double seconds)
    {
        std::complex<double> sum;

        for (size_t n = 0; n < 2400; ++n)
            sum += static_cast<double> (two[static_cast<size_t> (seconds * rate) + n])
                   * std::polar (1.0 - std::cos (twoPi * static_cast<double> (n) / 2400.0),
                                 -twoPi * frequencyOf (60.0) * static_cast<double> (n) / rate);

        return std::abs (sum);
    };
    CHECK (fundamental (0.5 / beat - 0.025) < 0.1 * fundamental (0.0));
    CHECK (fundamental (1.0 / beat - 0.025) > 0.8 * fundamental (0.0));
}

TEST_CASE ("coupled Strings die fast together and slowly apart", "[string]")
{
    const auto levels = [] (double detune, double coupling, double strings)
    {
        const auto out = Plucked ({ { "strings", strings },
                                    { "detune", detune },
                                    { "coupling", coupling },
                                    { "decayMs", 12000.0 },
                                    { "damping", 0.0 },
                                    { "position", 50.0 } })
                             .run (click (6.0));
        return [out] (double seconds)
        {
            std::complex<double> sum;
            constexpr size_t length = 4800;

            for (size_t n = 0; n < length; ++n)
                sum += static_cast<double> (out[static_cast<size_t> (seconds * rate) + n])
                       * std::polar (1.0 - std::cos (twoPi * static_cast<double> (n) / static_cast<double> (length)),
                                     -twoPi * frequencyOf (60.0) * static_cast<double> (n) / rate);

            return 20.0 * std::log10 (std::abs (sum));
        };
    };

    // Tuned alike they never drift apart: 5 dB a second, five times as fast at 50 %.
    const auto alike = levels (0.0, 50.0, 3.0);
    CHECK_THAT (alike (0.1) - alike (1.1), WithinAbs (25.0, 1.0));
    const auto uncoupled = levels (0.0, 0.0, 3.0);
    CHECK_THAT (uncoupled (0.1) - uncoupled (1.1), WithinAbs (5.0, 0.5));

    // A little apart: fast at first, then as Decay says.
    const auto apart = levels (0.8, 50.0, 3.0);
    CHECK (apart (0.0) - apart (0.5) > 7.0);
    CHECK (apart (3.0) - apart (5.0) < 14.0);
    CHECK (apart (5.0) > alike (5.0) + 20.0);

    // One string has nothing to be coupled to.
    const auto single = levels (0.8, 100.0, 1.0);
    CHECK_THAT (single (0.1) - single (1.1), WithinAbs (5.0, 0.5));
}

TEST_CASE ("String rings out, rests, rings again and allocates nothing", "[string][realtime]")
{
    const Plucked string ({ { "decayMs", 100.0 }, { "stiffness", 30.0 }, { "strings", 2.0 } });
    const auto first = string.run (click (1.0));
    CHECK (peakOf (first, 40000) <= 0.0);
    CHECK (string.run (click (1.0)) == first);

    // Reset forgets what rang.
    string.set ("decayMs", 60000.0);
    std::ignore = string.run (click (0.1));
    string.node->reset();
    CHECK (peakOf (string.run (std::vector<float> (4800, 0.0f))) <= 0.0);

    const auto input = noise (512, 0.5f);
    std::vector<float> out (512);
    const std::vector<float> pitch (512, 3.0f);
    const std::array<AudioInput, 1> ins { AudioInput { input.data(), input.data() } };
    std::array<AudioOutput, 1> outs { AudioOutput { out.data(), out.data() } };
    const std::array modulated { ModulatedParam { string.indexOf ("pitch"), pitch.data() } };
    ProcessContext context;
    context.numSamples = 512;
    context.channels = 1;
    context.audioInputs = ins;
    context.modulatedParams = modulated;
    context.audioOutputs = outs;
    const auto stringsIndex = string.indexOf ("strings"); // looked up here, as making a juce::String allocates
    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation realtime;
        string.node->process (context);
        string.node->params().set (stringsIndex, 3.0f);
        string.node->process (context);
        string.node->reset();
        string.node->process (context);
    }

    CHECK (allocationViolationCount() == before);
}
