#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <random>

// Pitch Shifter (docs/design/sound-nodes.md, ND19). What it does to recordings before they play is in PitchShifterTests.cpp.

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

// The partials a sound is made of, twelve overtones each.
struct Mixture
{
    std::vector<double> partials;
    std::vector<float> signal;
};

[[nodiscard]] Mixture notes (const std::vector<double>& pitches, double seconds, double sampleRateHz = rate)
{
    Mixture result;
    result.signal.resize (samplesIn (seconds, sampleRateHz));
    std::mt19937 random (11);
    std::uniform_real_distribution<double> anywhere (0.0, 2.0 * std::numbers::pi);

    for (const auto pitch : pitches)
        for (int k = 1; k <= 12; ++k)
        {
            const auto hz = pitch * k;
            const auto start = anywhere (random);
            const auto turn = 2.0 * std::numbers::pi * hz / sampleRateHz;
            result.partials.push_back (hz);

            for (size_t i = 0; i < result.signal.size(); ++i)
                result.signal[i] += static_cast<float> (0.1 / k * std::sin (start + turn * static_cast<double> (i)));
        }

    return result;
}

// How much of a signal's second half isn't at `partials` times `ratio`, in dB against what is.
[[nodiscard]] double dirt (const std::vector<float>& signal, const std::vector<double>& partials, double ratio,
                           double sampleRateHz = rate)
{
    constexpr int order = 16;
    constexpr size_t size = size_t { 1 } << order;
    REQUIRE (signal.size() >= size);
    std::vector<float> spectrum (2 * size);

    for (size_t i = 0; i < size; ++i)
    {
        const auto at = 2.0 * std::numbers::pi * static_cast<double> (i) / static_cast<double> (size);
        const auto window = 0.42 - 0.5 * std::cos (at) + 0.08 * std::cos (2.0 * at);
        spectrum[i] = signal[signal.size() - size + i] * static_cast<float> (window);
    }

    juce::dsp::FFT (order).performFrequencyOnlyForwardTransform (spectrum.data());
    std::vector<bool> wanted (size / 2);

    for (const auto hz : partials)
    {
        const auto centre = static_cast<int> (std::lround (hz * ratio * static_cast<double> (size) / sampleRateHz));

        for (auto bin = std::max (centre - 7, 0); bin <= centre + 7; ++bin)
            if (static_cast<size_t> (bin) < wanted.size())
                wanted[static_cast<size_t> (bin)] = true;
    }

    auto good = 0.0;
    auto bad = 0.0;

    for (size_t bin = 0; bin < wanted.size(); ++bin)
    {
        const auto power = static_cast<double> (spectrum[bin]) * static_cast<double> (spectrum[bin]);
        (wanted[bin] ? good : bad) += power;
    }

    return 10.0 * std::log10 (bad / good + 1.0e-12);
}

[[nodiscard]] double levelOf (const std::vector<float>& signal, double from, double to)
{
    auto sum = 0.0;

    for (auto i = samplesIn (from); i < samplesIn (to); ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return 10.0 * std::log10 (sum / static_cast<double> (samplesIn (to) - samplesIn (from)) + 1.0e-20);
}

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

struct Shifter
{
    explicit Shifter (const Values& values = {}, double sampleRateHz = rate)
        : node (NodeRegistry::builtin().create (nodetype::pitchShifter))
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

    // Runs it; `bends`, if given, moves Bend sample by sample.
    [[nodiscard]] Stereo run (const std::vector<float>& left, const std::vector<float>& right, int block = 512,
                              const std::vector<float>* bends = nullptr) const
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

            if (bends != nullptr)
            {
                modulated[0] = { 1, bends->data() + at };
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

TEST_CASE ("Pitch Shifter multiplies every overtone of a note by the same ratio, and adds nothing", "[pitchshifter]")
{
    for (const auto sampleRateHz : { 44100.0, 48000.0, 96000.0 })
        for (const auto shift : { -24.0f, -12.0f, -5.0f, 0.0f, 0.1f, 3.0f, 7.0f, 12.0f, 24.0f })
            for (const auto hz : { 55.0, 110.0, 220.0, 523.25 })
            {
                INFO (sampleRateHz << " Hz rate, " << hz << " Hz by " << shift);
                const auto note = notes ({ hz }, 3.0, sampleRateHz);
                const auto heard =
                    Shifter ({ { "shift", std::trunc (shift) }, { "fine", 100.0f * (shift - std::trunc (shift)) } },
                             sampleRateHz)
                        .run (note.signal)
                        .left;
                CHECK (dirt (heard, note.partials, std::exp2 (static_cast<double> (shift) / 12.0), sampleRateHz)
                       < -45.0);
                CHECK_THAT (levelOf (heard, 1.0, 2.5), WithinAbs (levelOf (note.signal, 1.0, 2.5), 0.4));
            }
}

TEST_CASE ("Pitch Shifter: a longer Size is cleaner for a chord", "[pitchshifter]")
{
    const auto chord = notes ({ 220.0, 261.63, 329.63, 392.0 }, 3.0);
    const auto dirtOf = [&chord] (float size, float shift)
    {
        return dirt (Shifter ({ { "shift", shift }, { "sizeMs", size } }).run (chord.signal).left, chord.partials,
                     std::exp2 (static_cast<double> (shift) / 12.0));
    };

    CHECK (dirtOf (300.0f, 12.0f) < dirtOf (40.0f, 12.0f) - 6.0);
    CHECK (dirtOf (300.0f, 12.0f) < -18.0);
    CHECK (dirtOf (300.0f, -12.0f) < -25.0);
}

TEST_CASE ("Pitch Shifter's Bend and Fine add to Shift, and Spread parts the sides", "[pitchshifter]")
{
    const auto note = notes ({ 220.0 }, 3.0);
    const auto heard =
        Shifter ({ { "shift", 5.0f }, { "bend", 1.5f }, { "fine", 50.0f }, { "spread", 20.0f } }).run (note.signal);
    CHECK (dirt (heard.left, note.partials, std::exp2 (7.2 / 12.0)) < -45.0);
    CHECK (dirt (heard.right, note.partials, std::exp2 (6.8 / 12.0)) < -45.0);

    // All of them together stop at two octaves.
    const auto most = Shifter ({ { "shift", 24.0f }, { "bend", 24.0f } }).run (note.signal);
    CHECK (dirt (most.left, note.partials, 4.0) < -45.0);
}

TEST_CASE ("Pitch Shifter's sides stay alike without Spread, and are again once it is back at 0", "[pitchshifter]")
{
    const auto apart = [] (const Stereo& heard)
    {
        auto most = 0.0f;

        for (auto i = heard.left.size() / 2; i < heard.left.size(); ++i)
            most = std::max (most, std::abs (heard.left[i] - heard.right[i]));

        return most;
    };
    const auto chord = notes ({ 220.0, 277.18, 329.63 }, 1.0);
    const Shifter shifter ({ { "shift", 7.0f } });
    CHECK (apart (shifter.run (chord.signal)) == 0.0f);
    shifter.set ({ { "spread", 30.0f } });
    CHECK (apart (shifter.run (chord.signal)) > 0.01f);
    shifter.set ({ { "spread", 0.0f } });
    CHECK (apart (shifter.run (chord.signal)) == 0.0f);
}

TEST_CASE ("Pitch Shifter keeps the two sides' balance", "[pitchshifter]")
{
    const auto note = notes ({ 220.0 }, 1.5);
    const auto none = std::vector<float> (note.signal.size());
    const auto heard = Shifter().run (note.signal, none);
    CHECK (levelOf (heard.left, 0.5, 1.4) > -40.0);
    CHECK (std::ranges::all_of (heard.right, [] (float v) { return juce::exactlyEqual (v, 0.0f); }));

    // Opposite sides don't leave it blind.
    auto opposite = note.signal;
    std::ranges::transform (opposite, opposite.begin(), std::negate<>());
    CHECK (dirt (Shifter().run (note.signal, opposite).left, note.partials, 2.0) < -45.0);
}

TEST_CASE ("Pitch Shifter at 0 semitones is the sound, only a moment late", "[pitchshifter]")
{
    const auto input = notes ({ 220.0, 331.0 }, 0.5).signal;
    const auto heard = Shifter ({ { "shift", 0.0f } }).run (input).left;

    // The low-pass in front passes these unchanged but for a few samples' delay.
    auto best = 1.0;

    for (size_t late = 4; late < 24; ++late)
    {
        auto worst = 0.0;

        for (size_t i = 4800; i < heard.size(); ++i)
            worst = std::max (worst, static_cast<double> (std::abs (heard[i] - input[i - late])));

        best = std::min (best, worst);
    }

    CHECK (best < 0.05);
}

TEST_CASE ("Pitch Shifter lets nothing come back down from above half the sample rate", "[pitchshifter]")
{
    // An octave up, 16 kHz would be 32 kHz, which is 16 kHz again.
    CHECK (levelAt (Shifter ({ { "shift", 12.0f } }).run (tone (16000.0, 1.0)).left, 16000.0) < -40.0);
    CHECK (levelOf (Shifter ({ { "shift", 24.0f } }).run (tone (9000.0, 1.0)).left, 0.5, 1.0) < -45.0);
    CHECK_THAT (levelAt (Shifter ({ { "shift", 12.0f } }).run (tone (5000.0, 1.0)).left, 10000.0),
                WithinAbs (0.0, 1.5));
}

TEST_CASE ("Pitch Shifter follows a Bend without a jump", "[pitchshifter]")
{
    // A glide of an octave up and down again on a sine: no step larger than the highest note's own.
    const auto input = tone (220.0, 2.0);
    std::vector<float> bends (input.size());

    for (size_t i = 0; i < bends.size(); ++i)
        bends[i] = 6.0f - 6.0f * std::cos (2.0f * std::numbers::pi_v<float> * static_cast<float> (i) / 48000.0f);

    const auto heard = Shifter ({ { "shift", 0.0f } }).run (input, input, 512, &bends).left;
    const auto steepest = 0.5 * 2.0 * std::numbers::pi * 440.0 / rate;
    auto largest = 0.0;

    for (size_t i = 4800; i < heard.size(); ++i)
        largest = std::max (largest, static_cast<double> (std::abs (heard[i] - heard[i - 1])));

    CHECK (largest < 1.35 * steepest);
}

TEST_CASE ("Pitch Shifter's Delay comes first, and its Feedback climbs", "[pitchshifter]")
{
    // A short note, then silence: an octave higher every quarter of a second.
    auto input = tone (220.0, 1.2);
    std::fill (input.begin() + 6000, input.end(), 0.0f);
    const auto heard =
        Shifter ({ { "shift", 12.0f }, { "delayMs", 250.0f }, { "feedback", 70.0f }, { "sizeMs", 40.0f } })
            .run (input)
            .left;
    CHECK (levelOf (heard, 0.0, 0.24) < -100.0);

    const auto crossings = [&heard] (double from, double to)
    {
        auto count = 0;

        for (auto i = samplesIn (from) + 1; i < samplesIn (to); ++i)
            count += heard[i - 1] < 0.0f && heard[i] >= 0.0f ? 1 : 0;

        return count / (to - from);
    };
    CHECK_THAT (crossings (0.31, 0.37), WithinAbs (440.0, 35.0));
    CHECK_THAT (crossings (0.60, 0.65), WithinAbs (880.0, 60.0));
    CHECK (levelOf (heard, 0.60, 0.65) < levelOf (heard, 0.31, 0.37) - 1.5);
}

TEST_CASE ("Pitch Shifter with Mix at 0 is the input", "[pitchshifter]")
{
    const auto left = noise (0.2, 1);
    const auto right = noise (0.2, 2);
    const auto heard = Shifter ({ { "mix", 0.0f }, { "feedback", 90.0f } }).run (left, right);
    CHECK (heard.left == left);
    CHECK (heard.right == right);
}

TEST_CASE ("Pitch Shifter gives the same at any block size, also while Bend is modulated", "[pitchshifter]")
{
    const auto left = notes ({ 110.0, 164.8 }, 0.4).signal;
    const auto right = noise (0.4, 4);
    std::vector<float> bends (left.size());

    for (size_t i = 0; i < bends.size(); ++i)
        bends[i] = 5.0f * std::sin (static_cast<float> (i) * 0.001f);

    for (const auto modulated : { false, true })
    {
        const auto* modulation = modulated ? &bends : nullptr;
        const Values values { { "spread", 10.0f }, { "feedback", 50.0f }, { "sizeMs", 40.0f } };
        const auto whole = Shifter (values).run (left, right, 2048, modulation);

        for (const auto block : { 1, 7, 64, 480 })
        {
            INFO ("blocks of " << block << (modulated ? ", modulated" : ""));
            const auto split = Shifter (values).run (left, right, block, modulation);
            CHECK (split.left == whole.left);
            CHECK (split.right == whole.right);
        }
    }
}

TEST_CASE ("Pitch Shifter plays the same after a reset", "[pitchshifter]")
{
    const auto input = notes ({ 98.0, 146.8 }, 0.5).signal;
    const Shifter shifter ({ { "feedback", 60.0f }, { "delayMs", 100.0f } });
    const auto first = shifter.run (input);
    (void) shifter.run (noise (0.5, 9));
    (*shifter.node).reset();
    const auto again = shifter.run (input);
    CHECK (first.left == again.left);
    CHECK (first.right == again.right);
}

TEST_CASE ("Pitch Shifter stays finite and within bounds with all its Feedback, and dies away", "[pitchshifter]")
{
    for (const auto shift : { -24.0f, -12.0f, 0.0f, 7.0f, 24.0f })
    {
        INFO ("Shift " << shift);
        const Shifter shifter ({ { "shift", shift }, { "feedback", 90.0f }, { "delayMs", 20.0f } });

        for (const auto& signal :
             { std::vector<float> (samplesIn (0.6), 1.0f), tone (55.0, 0.6, rate, 1.0), noise (0.6, 5, 1.0f) })
        {
            const auto heard = shifter.run (signal);
            CHECK (
                std::ranges::all_of (heard.left, [] (float v) { return std::isfinite (v) && std::abs (v) < 12.0f; }));
        }

        const auto rest = shifter.run (std::vector<float> (samplesIn (15.0))).left;
        CHECK (std::all_of (rest.end() - 1000, rest.end(), [] (float v) { return std::abs (v) < 1.0e-4f; }));
    }
}

TEST_CASE ("Pitch Shifter takes any change of its knobs without a click or a stray value", "[pitchshifter]")
{
    const auto input = tone (110.0, 0.2);
    const Shifter shifter ({ { "shift", -24.0f }, { "sizeMs", 300.0f } });
    auto largest = 0.0f;
    auto last = 0.0f;

    for (const auto& values : std::vector<Values> { { { "shift", -24.0f } },
                                                    { { "shift", 24.0f }, { "sizeMs", 20.0f } },
                                                    { { "shift", 24.0f }, { "sizeMs", 300.0f } },
                                                    { { "delayMs", 1000.0f } },
                                                    { { "shift", -7.0f } },
                                                    { { "delayMs", 0.0f }, { "spread", 50.0f } },
                                                    { { "shift", 12.0f }, { "spread", 0.0f } } })
    {
        shifter.set (values);
        const auto heard = shifter.run (input).left;

        for (const auto sample : heard)
        {
            REQUIRE (std::isfinite (sample));
            largest = std::max (largest, std::abs (sample - last));
            last = sample;
        }
    }

    // 0.5 at 440 Hz moves by 0.03 a sample.
    CHECK (largest < 0.12f);
}

TEST_CASE ("Pitch Shifter passes the sound when bypassed", "[pitchshifter]")
{
    const Shifter shifter;
    GraphNode node;
    node.bypassed = true;
    shifter.node->configure (node);
    const auto input = noise (0.1, 7);
    CHECK (shifter.run (input).left == input);
}
