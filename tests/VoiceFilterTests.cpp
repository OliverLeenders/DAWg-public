#include "TestUtils.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <span>
#include <vector>

// The voice instrument's filters (docs/design/voice-instrument-roadmap.md, phase E): the Filter's Ladder mode, Comb and
// Formant.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double rate = 48000.0;

// An effect node with some parameters set.
struct Effect
{
    Effect (const char* type, std::initializer_list<std::pair<const char*, float>> settings)
        : node (NodeRegistry::builtin().create (type))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ rate, 48000 });

        for (const auto& [id, value] : settings)
        {
            const auto index = node->descriptor().indexOfParam (id);
            REQUIRE (index >= 0);
            node->params().set (static_cast<size_t> (index), value);
        }

        node->reset();
    }

    // Runs a mono signal through both channels in one block and returns the left output.
    [[nodiscard]] std::vector<float> run (std::vector<float> input,
                                          std::span<const ModulatedParam> modulated = {}) const
    {
        const auto count = static_cast<int> (input.size());
        StereoBuffer out (count);
        const std::array<AudioInput, 1> inputs { AudioInput { input.data(), input.data() } };
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = count;
        context.audioInputs = inputs;
        context.modulatedParams = modulated;
        context.audioOutputs = outputs;
        node->process (context);
        return out.left();
    }

    std::unique_ptr<Node> node;
};

[[nodiscard]] std::vector<float> sine (double frequency, double amplitude, int count = 24000)
{
    std::vector<float> values (static_cast<size_t> (count));

    for (size_t n = 0; n < values.size(); ++n)
        values[n] = static_cast<float> (
            amplitude * std::sin (juce::MathConstants<double>::twoPi * frequency * static_cast<double> (n) / rate));

    return values;
}

[[nodiscard]] double rmsAfter (const std::vector<float>& samples, size_t from)
{
    double sum = 0.0;

    for (auto n = from; n < samples.size(); ++n)
        sum += static_cast<double> (samples[n]) * static_cast<double> (samples[n]);

    return std::sqrt (sum / static_cast<double> (samples.size() - from));
}

// A node's gain in dB for a sine, past the first quarter second.
[[nodiscard]] double gainDb (const Effect& effect, double frequency, double amplitude = 0.01)
{
    const auto out = effect.run (sine (frequency, amplitude));
    return 20.0 * std::log10 (std::max (rmsAfter (out, 12000) / (amplitude / std::sqrt (2.0)), 1.0e-9));
}
} // namespace

TEST_CASE ("the Filter's Ladder mode is a four-pole low-pass whose resonance drive squashes", "[filter][ladder]")
{
    constexpr float ladder = 4.0f;
    const Effect plain (nodetype::filter, { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 0.0f } });
    CHECK_THAT (gainDb (plain, 100.0), WithinAbs (0.0, 0.5));
    CHECK_THAT (gainDb (plain, 1000.0), WithinAbs (-12.0, 1.5)); // four one-poles, each 3 dB down at the cutoff
    CHECK (gainDb (plain, 4000.0) < -40.0);                      // 24 dB an octave, two octaves up

    // Resonance raises a peak at the cutoff; driven hard, the tanh in the loop squashes it.
    const Effect resonant (nodetype::filter, { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 85.0f } });
    const auto peak = gainDb (resonant, 1000.0) - gainDb (resonant, 100.0);
    CHECK (peak > 10.0);

    const Effect driven (nodetype::filter,
                         { { "mode", ladder }, { "cutoff", 1000.0f }, { "resonance", 85.0f }, { "drive", 24.0f } });
    const auto drivenPeak = gainDb (driven, 1000.0, 0.5) - gainDb (driven, 100.0, 0.5);
    INFO ("peak " << peak << " dB, driven " << drivenPeak << " dB");
    CHECK (drivenPeak < peak - 6.0);
}

TEST_CASE ("Comb's feedback peaks at its pitch's harmonics, and its feed-forward notches between", "[comb]")
{
    // 480 Hz: a period of exactly 100 samples. C4 is pitch 0.
    const auto pitch = static_cast<float> (12.0 * std::log2 (480.0 / 440.0) + 69.0 - 60.0);

    const Effect feedback (nodetype::comb,
                           { { "mode", 1.0f }, { "pitch", pitch }, { "amount", 90.0f }, { "damping", 0.0f } });
    CHECK_THAT (gainDb (feedback, 480.0), WithinAbs (0.0, 1.0));
    CHECK_THAT (gainDb (feedback, 960.0), WithinAbs (0.0, 1.0));
    CHECK (gainDb (feedback, 720.0) < -20.0);

    // Damping takes the high harmonics down more than the low ones.
    const Effect damped (nodetype::comb,
                         { { "mode", 1.0f }, { "pitch", pitch }, { "amount", 90.0f }, { "damping", 50.0f } });
    CHECK (gainDb (damped, 4800.0) < gainDb (damped, 480.0) - 6.0);

    const Effect forward (nodetype::comb, { { "mode", 0.0f }, { "pitch", pitch }, { "amount", 100.0f } });
    CHECK_THAT (gainDb (forward, 480.0), WithinAbs (0.0, 0.5));
    CHECK (gainDb (forward, 240.0) < -30.0);

    // A pitch between samples (440 Hz, 109.09 samples) still peaks on its harmonics.
    const Effect tuned (nodetype::comb,
                        { { "mode", 1.0f }, { "pitch", 9.0f }, { "amount", 90.0f }, { "damping", 0.0f } });
    CHECK_THAT (gainDb (tuned, 440.0), WithinAbs (0.0, 1.5));
    CHECK (gainDb (tuned, 660.0) < -20.0);

    // No mix: the input passes.
    const Effect dry (nodetype::comb, { { "mix", 0.0f } });
    CHECK_THAT (gainDb (dry, 720.0), WithinAbs (0.0, 0.01));
}

TEST_CASE ("Formant passes a vowel's formants and moves them with Shift", "[formant]")
{
    // A (0 %): the first formant at 600 Hz; I (50 %): at 250 Hz, with its second far up at 1750 Hz.
    const Effect a (nodetype::formant, { { "vowel", 0.0f } });
    CHECK (gainDb (a, 600.0) > gainDb (a, 1400.0) + 15.0);
    CHECK (gainDb (a, 600.0) > gainDb (a, 250.0) + 10.0);

    const Effect i (nodetype::formant, { { "vowel", 50.0f } });
    CHECK (gainDb (i, 250.0) > gainDb (i, 600.0) + 10.0);

    // An octave up, the first formant moves to 1200 Hz.
    const Effect shifted (nodetype::formant, { { "vowel", 0.0f }, { "shift", 12.0f } });
    CHECK_THAT (gainDb (shifted, 1200.0), WithinAbs (gainDb (a, 600.0), 1.0));

    // A saw comes through the vowel A at about its own level.
    std::vector<float> saw (24000);

    for (size_t n = 0; n < saw.size(); ++n)
        saw[n] = static_cast<float> (0.5 * (2.0 * std::fmod (110.0 * static_cast<double> (n) / rate, 1.0) - 1.0));

    const auto level = 20.0 * std::log10 (rmsAfter (a.run (saw), 12000) / rmsAfter (saw, 12000));
    INFO ("saw through A: " << level << " dB");
    CHECK_THAT (level, WithinAbs (0.0, 3.0));
}

TEST_CASE ("Comb, Formant and Ring Mod move to a new setting without a jump", "[comb][formant][ringmod]")
{
    // A steady input, settled, then a parameter set to the other end: the output gets there in small steps.
    const std::vector<float> steady (24000, 0.5f);

    struct Case
    {
        const char* type;
        const char* param;
        float from;
        float to;
    };

    const auto largestStep = [] (float last, const std::vector<float>& values)
    {
        auto step = 0.0f;

        for (const auto value : values)
        {
            step = std::max (step, std::abs (value - last));
            last = value;
        }

        return step;
    };
    const auto set = [] (const Effect& effect, const char* param, float value)
    { effect.node->params().set (static_cast<size_t> (effect.node->descriptor().indexOfParam (param)), value); };

    for (const auto& [type, param, from, to] :
         { Case { nodetype::comb, "mix", 0.0f, 100.0f }, Case { nodetype::formant, "mix", 0.0f, 100.0f },
           Case { nodetype::ringMod, "mix", 0.0f, 100.0f } })
    {
        INFO (type << " " << param);
        const Effect effect (type, {
                                       { param, from },
                                   });

        if (effect.node->descriptor().indexOfParam ("amount") >= 0)
            set (effect, "amount", -80.0f); // so that the comb changes a steady input's level

        const auto before = effect.run (steady).back();
        set (effect, param, to);
        const auto after = effect.run (steady);
        CHECK (std::abs (after.back() - before) > 0.05f); // it does change
        CHECK (largestStep (before, after) < 0.02f);
    }

    // The Comb's pitch glides, instead of the line being read from elsewhere at once.
    const auto wave = sine (110.0, 0.5);
    const Effect comb (nodetype::comb, { { "mode", 0.0f }, { "amount", 100.0f }, { "pitch", 0.0f } });
    const auto before = comb.run (wave).back();
    set (comb, "pitch", -12.0f);
    const auto step = largestStep (before, comb.run (wave)); // 24000 samples hold 55 whole cycles, so the wave goes on
    INFO ("largest step " << step);
    CHECK (step < 0.03f);
}

TEST_CASE ("a modulated Comb's pitch is exact from its first sample", "[comb]")
{
    // So that a note is in tune from its start: as the same pitch set.
    auto wave = sine (110.0, 0.5);
    const Effect modulated (nodetype::comb, {});
    const Effect fixed (nodetype::comb, { { "pitch", 7.0f } });
    std::vector<float> values (wave.size(), 7.0f);
    const std::array params { ModulatedParam {
        static_cast<size_t> (modulated.node->descriptor().indexOfParam ("pitch")), values.data() } };
    CHECK (modulated.run (wave, params) == fixed.run (wave));
}

TEST_CASE ("the Filter runs twin channels once and plays what it plays on each alone", "[filter]")
{
    // A stereo input whose channels are the same for half the time, then part: the Filter runs the twin half once and
    // gives the right channel the left's state. Each channel must come out as it does run on its own, to the bit.
    constexpr int block = 480;
    constexpr int blocks = 40;
    std::vector<float> left (block * blocks);
    std::vector<float> right (left.size());

    for (size_t n = 0; n < left.size(); ++n)
    {
        left[n] = static_cast<float> (0.5 * (2.0 * std::fmod (110.0 * static_cast<double> (n) / rate, 1.0) - 1.0));
        right[n] = n < left.size() / 2 ? left[n] : static_cast<float> (0.4 * std::sin (0.02 * static_cast<double> (n)));
    }

    for (const auto& [mode, oversampling] :
         { std::pair { 4.0f, 1.0f }, { 4.0f, 0.0f }, { 0.0f, 1.0f }, { 2.0f, 2.0f } })
    {
        INFO ("mode " << mode << ", oversampling " << oversampling);
        const std::initializer_list<std::pair<const char*, float>> settings {
            { "mode", mode }, { "resonance", 80.0f }, { "drive", 6.0f }, { "oversampling", oversampling }
        };
        const auto make = [&settings]
        {
            auto node = NodeRegistry::builtin().create (nodetype::filter);

            for (const auto& [id, value] : settings)
                node->params().set (static_cast<size_t> (node->descriptor().indexOfParam (id)), value);

            node->prepare ({ rate, block });
            return node;
        };

        auto stereo = make();
        auto leftAlone = make();
        auto rightAlone = make();
        std::vector<float> outLeft (block);
        std::vector<float> outRight (block);
        std::vector<float> alone (block);

        const auto run = [] (Node& node, const float* l, const float* r, float* outL, float* outR, int channels)
        {
            const std::array<AudioInput, 1> inputs { AudioInput { l, r } };
            std::array<AudioOutput, 1> outputs { AudioOutput { outL, outR } };
            ProcessContext context;
            context.numSamples = block;
            context.channels = channels;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;
            node.process (context);
        };

        auto same = true;

        for (size_t b = 0; b < blocks; ++b)
        {
            const auto* l = left.data() + b * block;
            const auto* r = right.data() + b * block;
            run (*stereo, l, r, outLeft.data(), outRight.data(), 2);
            run (*leftAlone, l, nullptr, alone.data(), nullptr, 1);
            same = same && outLeft == alone;
            run (*rightAlone, r, nullptr, alone.data(), nullptr, 1);
            same = same && outRight == alone;
        }

        CHECK (same);
    }
}
