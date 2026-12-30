#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Sequence.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <random>

// Low-pass Gate (docs/design/sound-nodes.md, ND14).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr int largestBlock = 2048;
constexpr double rate = 48000.0;
constexpr float both = 0.0f;
constexpr float lowPass = 1.0f;
constexpr float gate = 2.0f;

using Values = std::map<juce::String, float>;

[[nodiscard]] size_t samplesIn (double seconds, double sampleRateHz = rate)
{
    return static_cast<size_t> (std::llround (seconds * sampleRateHz));
}

[[nodiscard]] std::vector<float> tone (double hz, double seconds, double sampleRateHz = rate, double amplitude = 0.1)
{
    std::vector<float> result (samplesIn (seconds, sampleRateHz));

    for (size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<float> (
            amplitude * std::sin (2.0 * std::numbers::pi * hz * static_cast<double> (i) / sampleRateHz));

    return result;
}

[[nodiscard]] std::vector<float> noise (double seconds, float amplitude)
{
    std::mt19937 random (7);
    std::uniform_real_distribution<float> uniform (-amplitude, amplitude);
    std::vector<float> result (samplesIn (seconds));

    for (auto& sample : result)
        sample = uniform (random);

    return result;
}

// A note struck at a sample, with its velocity.
struct Strike
{
    size_t at = 0;
    float velocity = 1.0f;
    NoteOnset onset = NoteOnset::normal;
};

struct Gate
{
    explicit Gate (const Values& values = {}, double sampleRateHz = rate)
        : node (NodeRegistry::builtin().create (nodetype::lowPassGate))
    {
        REQUIRE (node != nullptr);
        set (values);
        (*node).prepare ({ sampleRateHz, largestBlock });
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

    // Runs a mono sound through; `open`, if given, moves Open sample by sample.
    [[nodiscard]] std::vector<float> run (const std::vector<float>& sound, const std::vector<Strike>& strikes = {},
                                          size_t block = 512, const std::vector<float>* open = nullptr) const
    {
        std::vector<float> result (sound.size());
        std::vector<CompiledNote> notes (strikes.size());
        std::vector<AudioInput> inputs (node->descriptor().inputs.size(), AudioInput { nullptr, nullptr });
        std::array<ModulatedParam, 1> modulated {};
        EventBuffer events;

        for (size_t i = 0; i < strikes.size(); ++i)
            notes[i].velocity = strikes[i].velocity;

        for (size_t at = 0; at < sound.size(); at += block)
        {
            const auto count = std::min (block, sound.size() - at);
            events.clear();

            for (size_t i = 0; i < strikes.size(); ++i)
            {
                if (strikes[i].at < at || strikes[i].at >= at + count)
                    continue;

                NoteEvent event;
                event.sampleOffset = static_cast<int> (strikes[i].at - at);
                event.noteId = static_cast<ObjectId> (i + 1);
                event.note = &notes[i];
                event.onset = strikes[i].onset;
                REQUIRE (events.add (event));
            }

            inputs[0] = { sound.data() + at, sound.data() + at };
            const std::array<AudioOutput, 1> outputs { AudioOutput { result.data() + at, result.data() + at } };
            ProcessContext context;
            context.numSamples = static_cast<int> (count);
            context.channels = 1;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;
            context.eventsIn = &events;

            if (open != nullptr)
            {
                modulated[0] = { static_cast<size_t> (node->descriptor().indexOfParam ("open")), open->data() + at };
                context.modulatedParams = modulated;
            }

            const ScopedNoAllocation guard;
            (*node).process (context);
        }

        return result;
    }

    std::unique_ptr<Node> node;
};

// The level of a stretch of a signal in dB.
[[nodiscard]] double levelOf (const std::vector<float>& signal, double from, double seconds, double sampleRateHz = rate)
{
    const auto first = samplesIn (from, sampleRateHz);
    const auto count = samplesIn (seconds, sampleRateHz);
    double sum = 0.0;

    for (size_t i = first; i < first + count; ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return 10.0 * std::log10 (sum / static_cast<double> (count) + 1.0e-20);
}

// What the gate does to a sine, in dB, once it has settled.
[[nodiscard]] double gainAt (const Values& values, double hz, double sampleRateHz = rate)
{
    const auto sound = tone (hz, 1.0, sampleRateHz, 0.001);
    const auto result = Gate (values, sampleRateHz).run (sound);
    return levelOf (result, 0.5, 0.5, sampleRateHz) - levelOf (sound, 0.5, 0.5, sampleRateHz);
}

// The published circuit's own answer: equation 7 with the values of table 1, against the same fully open at 0 Hz.
[[nodiscard]] double circuitGain (float mode, double open, double hz, double resonance)
{
    const auto resistance = [] (double light) { return 3.464 / std::pow (0.04 * light, 1.4) + 1136.212; };
    const auto r = resistance (std::pow (open, 4.0));
    const auto load = mode > 1.5f ? 5.0e3 : 5.0e6;
    const auto c1 = 1.0e-9;
    const auto c2 = 0.22e-9;
    const auto c3 = mode > 0.5f && mode < 1.5f ? 4.7e-9 : 0.0;
    const auto a = c3 > 0.0 ? 0.97 * resonance * (2.0 * c1 * load + (c2 + c3) * (load + r)) / (c3 * load) : 0.0;
    const std::complex<double> s { 0.0, 2.0 * std::numbers::pi * hz };
    const auto below = 1.0 + 2.0 * r / load + s * r * (2.0 * c1 + c2 - c3 * (a - 1.0) + (c2 + c3) * r / load)
                       + s * s * r * r * c1 * (c2 + c3);
    return 20.0 * std::log10 ((1.0 + 2.0 * 1136.212 / load) / std::abs (below));
}

// The seconds until a sound has fallen by `drop` dB from its level right after the strike.
[[nodiscard]] double fallTime (const std::vector<float>& signal, double drop)
{
    const auto start = levelOf (signal, 0.01, 0.02);

    for (double at = 0.02; at + 0.02 < static_cast<double> (signal.size()) / rate; at += 0.005)
        if (levelOf (signal, at, 0.02) < start - drop)
            return at;

    return static_cast<double> (signal.size()) / rate;
}
} // namespace

TEST_CASE ("Low-pass Gate: what it lets through is the published circuit's", "[lowPassGate]")
{
    const auto mode = GENERATE (both, lowPass, gate);
    const auto open = GENERATE (0.2, 0.3, 0.5, 1.0);

    for (const auto hz : { 60.0, 300.0, 1000.0, 3000.0 })
    {
        INFO ("mode " << mode << ", open " << open << ", " << hz << " Hz");
        const auto measured =
            gainAt ({ { "mode", mode }, { "open", static_cast<float> (100.0 * open) }, { "resonance", 60.0f } }, hz);
        CHECK_THAT (measured, WithinAbs (circuitGain (mode, open, hz, 0.6), 0.5));
    }
}

TEST_CASE ("Low-pass Gate: it sounds the same at every sample rate", "[lowPassGate]")
{
    const auto mode = GENERATE (both, lowPass, gate);

    for (const auto hz : { 200.0, 2000.0 })
    {
        const Values values { { "mode", mode }, { "open", 30.0f } };
        const auto reference = gainAt (values, hz);
        CHECK_THAT (gainAt (values, hz, 44100.0), WithinAbs (reference, 0.2));
        CHECK_THAT (gainAt (values, hz, 96000.0), WithinAbs (reference, 0.3));
    }

    // And falls as fast.
    const Values struck { { "mode", mode }, { "decay", 300.0f } };
    const auto fallen = [&struck] (double sampleRateHz)
    {
        const auto result = Gate (struck, sampleRateHz).run (tone (300.0, 0.6, sampleRateHz), { { 0 } });
        return levelOf (result, 0.4, 0.1, sampleRateHz);
    };
    CHECK_THAT (fallen (44100.0), WithinAbs (fallen (rate), 0.3));
    CHECK_THAT (fallen (96000.0), WithinAbs (fallen (rate), 0.3));
}

TEST_CASE ("Low-pass Gate: closed until a note strikes it, and closed again after", "[lowPassGate]")
{
    const auto mode = GENERATE (both, lowPass, gate);
    const auto sound = tone (300.0, 3.0);
    const Gate node ({ { "mode", mode }, { "decay", 300.0f } });
    const auto result = node.run (sound, { { samplesIn (0.5) } });
    CHECK (std::all_of (result.begin(), result.begin() + static_cast<std::ptrdiff_t> (samplesIn (0.5)),
                        [] (float x) { return std::abs (x) <= 0.0f; }));

    // Open within a few milliseconds.
    CHECK (levelOf (result, 0.505, 0.02) > levelOf (sound, 0.505, 0.02) - 6.0);
    CHECK (levelOf (result, 2.8, 0.2) < -90.0);
}

TEST_CASE ("Low-pass Gate: the highs go before the lows", "[lowPassGate]")
{
    const auto fall = [] (float mode, double hz)
    { return fallTime (Gate ({ { "mode", mode } }).run (tone (hz, 3.0), { { 0 } }), 20.0); };

    CHECK (fall (both, 5000.0) < 0.6 * fall (both, 200.0));
    CHECK (fall (lowPass, 5000.0) < 0.6 * fall (lowPass, 200.0));
    CHECK_THAT (fall (gate, 5000.0), WithinAbs (fall (gate, 200.0), 0.05));
}

TEST_CASE ("Low-pass Gate: a harder strike is brighter and rings longer", "[lowPassGate]")
{
    const auto struck = [] (float velocity, double hz) { return Gate().run (tone (hz, 3.0), { { 0, velocity } }); };

    CHECK (levelOf (struck (1.0f, 4000.0), 0.01, 0.05) > levelOf (struck (0.3f, 4000.0), 0.01, 0.05) + 3.0);
    CHECK (fallTime (struck (1.0f, 1000.0), 20.0) > 1.2 * fallTime (struck (0.3f, 1000.0), 20.0));

    // Velocity at 0 % leaves every note alike.
    const Gate even ({ { "velocity", 0.0f } });
    const auto sound = tone (1000.0, 0.5);
    const auto soft = even.run (sound, { { 0, 0.1f } });
    (*even.node).reset();
    CHECK (soft == even.run (sound, { { 0, 1.0f } }));
}

TEST_CASE ("Low-pass Gate: it closes more slowly the darker it gets", "[lowPassGate]")
{
    // In Gate the level follows the light: the time a further 20 dB takes grows.
    const auto result = Gate ({ { "mode", gate }, { "decay", 1000.0f } }).run (tone (500.0, 6.0), { { 0 } });
    const auto twenty = fallTime (result, 20.0);
    const auto forty = fallTime (result, 40.0);
    CHECK (forty - twenty > 1.15 * (fallTime (result, 30.0) - fallTime (result, 10.0)));
    CHECK (levelOf (result, 5.8, 0.2) < -90.0);
}

TEST_CASE ("Low-pass Gate: Decay sets how long it takes", "[lowPassGate]")
{
    const auto fall = [] (float ms)
    { return fallTime (Gate ({ { "decay", ms } }).run (tone (500.0, 6.0), { { 0 } }), 20.0); };

    const auto normal = fall (600.0f);
    CHECK_THAT (fall (1200.0f) / normal, WithinAbs (2.0, 0.15));
    CHECK_THAT (fall (300.0f) / normal, WithinAbs (0.5, 0.06));
}

TEST_CASE ("Low-pass Gate: a cable on Open drives the light", "[lowPassGate]")
{
    const auto sound = tone (500.0, 2.0);
    std::vector<float> open (sound.size(), 0.0f);
    std::fill (open.begin() + static_cast<std::ptrdiff_t> (samplesIn (0.5)),
               open.begin() + static_cast<std::ptrdiff_t> (samplesIn (1.0)), 80.0f);
    const auto result = Gate ({ { "decay", 200.0f } }).run (sound, {}, 512, &open);
    CHECK (levelOf (result, 0.2, 0.2) < -150.0);
    CHECK (levelOf (result, 0.6, 0.3) > levelOf (sound, 0.6, 0.3) - 1.0);
    CHECK (levelOf (result, 1.8, 0.2) < -80.0);
}

TEST_CASE ("Low-pass Gate: a tied note strikes nothing, a second strike opens it again", "[lowPassGate]")
{
    const auto sound = tone (2000.0, 2.0);
    const Gate node;
    const auto once = node.run (sound, { { 0 } });
    (*node.node).reset();
    CHECK (once == node.run (sound, { { 0 }, { samplesIn (1.0), 1.0f, NoteOnset::tied } }));
    (*node.node).reset();
    const auto twice = node.run (sound, { { 0 }, { samplesIn (1.0) } });
    CHECK (levelOf (twice, 1.01, 0.05) > levelOf (once, 1.01, 0.05) + 12.0);
}

TEST_CASE ("Low-pass Gate: Colour lets more or fewer highs through", "[lowPassGate]")
{
    const auto at = [] (float colour) { return gainAt ({ { "open", 30.0f }, { "colour", colour } }, 3000.0); };
    CHECK (at (100.0f) > at (0.0f) + 4.0);
    CHECK (at (-100.0f) < at (0.0f) - 4.0);
}

TEST_CASE ("Low-pass Gate: Resonance peaks in Low-pass and stays within bounds", "[lowPassGate]")
{
    const auto peak = [] (float resonance, float mode)
    {
        auto most = -200.0;

        for (double hz = 100.0; hz < 8000.0; hz *= 1.1)
            most = std::max (most, gainAt ({ { "mode", mode }, { "open", 30.0f }, { "resonance", resonance } }, hz));

        return most;
    };

    CHECK (peak (95.0f, lowPass) > 10.0);
    CHECK (peak (0.0f, lowPass) < 0.5);
    CHECK_THAT (peak (95.0f, both), WithinAbs (peak (0.0f, both), 1.0e-6));

    // Loud noise, everything open and moving at the most resonance.
    const auto sound = noise (4.0, 1.0f);
    std::vector<float> open (sound.size());

    for (size_t i = 0; i < open.size(); ++i)
        open[i] = static_cast<float> (
            50.0 + 50.0 * std::sin (2.0 * std::numbers::pi * 37.0 * static_cast<double> (i) / rate));

    const auto colour = GENERATE (-100.0f, 0.0f, 100.0f);
    const auto result =
        Gate ({ { "mode", lowPass }, { "resonance", 100.0f }, { "colour", colour } }).run (sound, {}, 512, &open);
    CHECK (std::ranges::all_of (result, [] (float x) { return std::isfinite (x) && std::abs (x) < 12.0f; }));
}

TEST_CASE ("Low-pass Gate: the same however the blocks are cut", "[lowPassGate]")
{
    const auto sound = noise (0.6, 0.3f);
    const auto mode = GENERATE (both, lowPass, gate);
    const std::vector<Strike> strikes { { 0, 0.9f }, { 5003, 0.5f }, { 12001, 1.0f } };
    const Gate node ({ { "mode", mode } });
    const auto whole = node.run (sound, strikes, 2048);

    for (const auto block : { size_t { 1 }, size_t { 37 }, size_t { 512 } })
    {
        (*node.node).reset();
        CHECK (node.run (sound, strikes, block) == whole);
    }
}
