#include "TestUtils.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/GraphCompiler.h"
#include "dawg/NodeRegistry.h"
#include "dawg/VoiceAllocator.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <thread>
#include <vector>

// What the voice instrument costs (docs/design/voice-instrument-roadmap.md, open question 2): one Oscillator in each of
// its modes, and a few voice-graph patches at 16 and 32 voices. Measurements, not checks. Hidden: run with
// [.voice-bench], in a Release build.

using namespace dawg;
using namespace dawg::test;

namespace
{
[[nodiscard]] const GraphNode& nodeOfType (const TrackGraph& graph, const char* type)
{
    const auto it = std::ranges::find_if (graph.nodes, [type] (const GraphNode& n) { return n.type == type; });
    REQUIRE (it != graph.nodes.end());
    return *it;
}

// ---------------------------------------------------------------------------------------------------------
// One Oscillator node

struct OscillatorSetup
{
    const char* name;
    std::vector<std::pair<const char*, float>> settings;
    bool fmInput = false;   // a sine on the FM input
    bool syncInput = false; // a sine on the Sync input
};

// Nanoseconds per output sample of one Oscillator, the fastest of five runs of 2 s in 512-sample blocks.
[[nodiscard]] double oscillatorCost (const OscillatorSetup& setup)
{
    auto node = NodeRegistry::builtin().create (nodetype::oscillator);
    REQUIRE (node != nullptr);
    node->prepare ({ sampleRate, blockSize });

    for (const auto& [id, value] : setup.settings)
    {
        const auto index = node->descriptor().indexOfParam (id);
        REQUIRE (index >= 0);
        node->params().set (static_cast<size_t> (index), value);
    }

    GraphNode model;
    model.type = nodetype::oscillator;
    node->configure (model);
    wavetable::Builder::shared().waitIdle();
    (*node).reset();

    std::vector<float> fm (blockSize);
    std::vector<float> sync (blockSize);
    std::vector<float> silence (blockSize, 0.0f);
    StereoBuffer out (blockSize);
    double phase = 0.0;
    constexpr int blocks = static_cast<int> (2.0 * sampleRate / blockSize);
    auto best = std::numeric_limits<double>::max();

    for (int round = 0; round < 5; ++round)
    {
        double total = 0.0;

        for (int b = 0; b < blocks; ++b)
        {
            // An input sine a fifth above A4: the modulator of an FM pair, or a sync master.
            for (size_t n = 0; n < fm.size(); ++n, phase += 660.0 / sampleRate)
                fm[n] = sync[n] = static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * phase));

            const std::array inputs { AudioInput { setup.fmInput ? fm.data() : silence.data(),
                                                   setup.fmInput ? fm.data() : silence.data() },
                                      AudioInput { setup.syncInput ? sync.data() : silence.data(),
                                                   setup.syncInput ? sync.data() : silence.data() } };
            std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
            ProcessContext context;
            context.numSamples = blockSize;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;

            const juce::ScopedNoDenormals noDenormals;
            const auto start = std::chrono::steady_clock::now();
            node->process (context);
            total += std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count();
        }

        best = std::min (best, total / (blocks * blockSize));
    }

    return best;
}

// ---------------------------------------------------------------------------------------------------------
// One effect node

struct EffectSetup
{
    const char* name;
    const char* type;
    std::vector<std::pair<const char*, float>> settings;
    const char* swept = nullptr; // a parameter modulated per sample, swept slowly up and down its range
    bool stereo = false;         // a second saw, at another pitch, on the right; else the same saw on both sides
    bool fm = false;             // the saw at the last input too (the Filter's FM)
};

// Nanoseconds per sample of one effect fed a saw on both channels (as a centred oscillator plays), or two saws, the
// fastest of five runs of 2 s in 512-sample blocks.
[[nodiscard]] double effectCost (const EffectSetup& setup)
{
    auto node = NodeRegistry::builtin().create (setup.type);
    REQUIRE (node != nullptr);

    for (const auto& [id, value] : setup.settings)
    {
        const auto index = node->descriptor().indexOfParam (id);
        REQUIRE (index >= 0);
        node->params().set (static_cast<size_t> (index), value);
    }

    // Prepared once set, so a setting read when preparing (the Filter's oversampling) applies.
    node->prepare ({ sampleRate, blockSize });

    // Grains asks for its recording when it is configured.
    GraphNode model;
    model.type = setup.type;
    node->configure (model);
    waitForGrainBuilds();
    std::vector<float> input (blockSize);
    std::vector<float> sweep (blockSize);
    StereoBuffer out (blockSize);
    const auto sweptIndex = setup.swept != nullptr ? node->descriptor().indexOfParam (setup.swept) : -1;
    const ParamInfo* swept = sweptIndex >= 0 ? &node->descriptor().params[static_cast<size_t> (sweptIndex)] : nullptr;
    std::vector<float> right (blockSize);
    double phase = 0.0;
    double rightPhase = 0.0;
    long long sampleIndex = 0;
    constexpr int blocks = static_cast<int> (2.0 * sampleRate / blockSize);
    auto best = std::numeric_limits<double>::max();

    for (int round = 0; round < 5; ++round)
    {
        double total = 0.0;

        for (int b = 0; b < blocks; ++b)
        {
            for (size_t n = 0; n < input.size(); ++n, ++sampleIndex)
            {
                phase = std::fmod (phase + 110.0 / sampleRate, 1.0);
                input[n] = static_cast<float> (0.5 * (2.0 * phase - 1.0));
                rightPhase = std::fmod (rightPhase + 165.0 / sampleRate, 1.0);
                right[n] = setup.stereo ? static_cast<float> (0.5 * (2.0 * rightPhase - 1.0)) : input[n];

                if (swept != nullptr)
                {
                    // Once a second up and down the range, as an envelope or LFO on the parameter would move it.
                    const auto position = 0.5
                                          - 0.5
                                                * std::cos (juce::MathConstants<double>::twoPi
                                                            * static_cast<double> (sampleIndex) / sampleRate);
                    sweep[n] = static_cast<float> (swept->minValue + (swept->maxValue - swept->minValue) * position);
                }
            }

            std::vector<AudioInput> inputs { AudioInput { input.data(), right.data() } };

            if (setup.fm)
                inputs.resize (node->descriptor().inputs.size(), inputs.front());

            std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
            const std::array modulated { ModulatedParam { static_cast<size_t> (std::max (sweptIndex, 0)),
                                                          sweep.data() } };
            ProcessContext context;
            context.numSamples = blockSize;
            context.audioInputs = inputs;
            context.audioOutputs = outputs;

            if (swept != nullptr)
                context.modulatedParams = modulated;

            const juce::ScopedNoDenormals noDenormals;
            const auto start = std::chrono::steady_clock::now();
            node->process (context);
            total += std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count();
        }

        best = std::min (best, total / (blocks * blockSize));
    }

    return best;
}

// ---------------------------------------------------------------------------------------------------------
// Voice-graph patches

// A track whose MPE Synth was converted to a Voice Instrument with the default voice graph, playing `count` held
// notes, two semitones apart.
struct PatchRig
{
    explicit PatchRig (int count)
    {
        auto setup = projectWithClip();
        trackId = setup.trackId;
        project = setup.project;

        juce::Array<juce::var> notes;

        for (int i = 0; i < count; ++i)
            notes.add (noteArgs (0, 32 * ticksPerBeat, 28 + 2 * i));

        project = apply (project, "addNotes", { { "clipId", setup.clipId }, { "notes", juce::var (notes) } });
        voiceId = nodeOfType (project.tracks[0]->graph, nodetype::mpeSynth).id;
        project = apply (project, "convertToVoiceGraph", { { "trackId", trackId }, { "nodeId", voiceId } });
        project = apply (project, "setNodeParam",
                         { { "trackId", trackId }, { "nodeId", voiceId }, { "param", "voices" }, { "value", count } });

        oscillator = nodeOfType (voice(), nodetype::oscillator).id;
        expression = nodeOfType (voice(), nodetype::noteExpression).id;
        adsr = nodeOfType (voice(), nodetype::adsr).id;
        gain = nodeOfType (voice(), nodetype::gain).id;
    }

    [[nodiscard]] const TrackGraph& voice() const
    {
        const auto& graph = project.tracks[0]->graph;
        return *graph.nodes[static_cast<size_t> (graph.indexOfNode (voiceId))].voiceGraph;
    }

    void edit (const char* command, std::initializer_list<std::pair<const char*, juce::var>> args)
    {
        auto object = makeObject (args);
        object.getDynamicObject()->setProperty ("trackId", trackId);
        object.getDynamicObject()->setProperty ("voiceNodeId", voiceId);
        project = applyCommand (project, command, object);
    }

    void set (ObjectId node, const char* param, double value)
    {
        edit ("setNodeParam", { { "nodeId", node }, { "param", param }, { "value", value } });
    }

    void connect (ObjectId from, int fromPort, ObjectId to, int toPort)
    {
        edit ("connect", { { "fromNode", from }, { "fromPort", fromPort }, { "toNode", to }, { "toPort", toPort } });
    }

    // A signal on a modulation port, driving a parameter.
    void modulate (ObjectId from, int fromPort, ObjectId to, int toPort, const char* param, double depth)
    {
        connect (from, fromPort, to, toPort);
        edit ("setModulation", { { "nodeId", to }, { "port", toPort }, { "param", param }, { "depth", depth } });
    }

    [[nodiscard]] ObjectId add (const char* type)
    {
        edit ("addNode", { { "type", type } });
        return voice().nodes.back().id;
    }

    // Puts effects between the oscillator and the gain.
    void insert (std::initializer_list<ObjectId> effects)
    {
        edit ("disconnect", { { "fromNode", oscillator }, { "fromPort", 0 }, { "toNode", gain }, { "toPort", 0 } });
        auto previous = oscillator;

        for (const auto effect : effects)
        {
            connect (previous, 0, effect, 0);
            previous = effect;
        }

        connect (previous, 0, gain, 0);
    }

    [[nodiscard]] int activeVoices() const
    {
        const auto* node = compiler.findInstance (trackId, voiceId);
        REQUIRE (node != nullptr);
        return static_cast<int> (node->meters()["voices"]);
    }

    // The time 4 s of output take to render, as a share of real time, after half a second to settle: on one core, or
    // with the voices spread over the engine's threads.
    [[nodiscard]] double realTimeShare (bool everyCore = false)
    {
        engine.setParallelTracks (everyCore);
        engine.setEngine (compiler.compile (project, spec));
        engine.play();
        wavetable::Builder::shared().waitIdle();
        StereoBuffer buffer (blockSize);

        for (int block = 0; block < static_cast<int> (0.5 * sampleRate / blockSize); ++block)
            engine.renderOffline (buffer.channels(), 2, blockSize, sampleRate);

        constexpr double seconds = 4.0;
        const auto blocks = static_cast<int> (seconds * sampleRate / blockSize);
        const auto started = std::chrono::steady_clock::now();

        for (int block = 0; block < blocks; ++block)
            engine.renderOffline (buffer.channels(), 2, blockSize, sampleRate);

        const auto elapsed = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
        return elapsed / (blocks * blockSize / sampleRate);
    }

    Project project;
    ObjectId trackId = 0;
    ObjectId voiceId = 0;
    ObjectId oscillator = 0;
    ObjectId expression = 0;
    ObjectId adsr = 0;
    ObjectId gain = 0;
    GraphCompiler compiler;
    AudioEngine engine;
};

struct Patch
{
    const char* name;
    std::function<void (PatchRig&)> build;
};

const std::vector<Patch>& patches()
{
    static const std::vector<Patch> all {
        { "Default (sine, ADSR, gain)", [] (PatchRig& rig) { rig.set (rig.oscillator, "position", 0.0); } },

        { "Default, and four Stages in Decibels",
          [] (PatchRig& rig)
          {
              rig.set (rig.oscillator, "position", 0.0);
              const auto input = nodeOfType (rig.voice(), nodetype::voiceInput).id;

              for (int port = 2; port < 6; ++port) // after the ADSR
              {
                  const auto stages = rig.add (nodetype::stages);
                  rig.set (stages, "curve", 1.0);
                  rig.set (stages, "time3Ms", 60000.0);
                  rig.connect (input, 0, stages, 0);
                  rig.modulate (stages, 0, rig.gain, port, "amplitude", 0.01);
              }
          } },

        { "Default, and four Steps",
          [] (PatchRig& rig)
          {
              rig.set (rig.oscillator, "position", 0.0);
              const auto input = nodeOfType (rig.voice(), nodetype::voiceInput).id;

              for (int port = 2; port < 6; ++port) // after the ADSR
              {
                  const auto steps = rig.add (nodetype::steps);
                  rig.connect (input, 0, steps, 0);
                  rig.modulate (steps, 0, rig.gain, port, "amplitude", 0.01);
              }
          } },

        { "Saw, Unison 8, Ladder + ADSR on cutoff",
          [] (PatchRig& rig)
          {
              rig.set (rig.oscillator, "unison", 8.0);
              const auto filter = rig.add (nodetype::filter);
              rig.set (filter, "mode", 4.0);
              rig.set (filter, "cutoff", 800.0);
              rig.set (filter, "resonance", 50.0);
              rig.insert ({ filter });
              rig.modulate (rig.adsr, 0, filter, 1, "cutoff", 0.5);
          } },

        { "FM pair (sine modulator, 2x)",
          [] (PatchRig& rig)
          {
              rig.set (rig.oscillator, "position", 0.0);
              rig.set (rig.oscillator, "fmAmount", 50.0);
              const auto modulator = rig.add (nodetype::oscillator);
              rig.set (modulator, "position", 0.0);
              rig.set (modulator, "level", 0.0);
              rig.modulate (rig.expression, 0, modulator, 2, "pitch", 1.0);
              rig.connect (modulator, 0, rig.oscillator, 0);
          } },

        { "Wavetable 4x, Unison 4, Fold, PD, Comb, Formant",
          [] (PatchRig& rig)
          {
              rig.set (rig.oscillator, "position", 50.0);
              rig.set (rig.oscillator, "quality", 2.0);
              rig.set (rig.oscillator, "unison", 4.0);
              rig.set (rig.oscillator, "fold", 40.0);
              rig.set (rig.oscillator, "phaseDistortion", 30.0);
              const auto comb = rig.add (nodetype::comb);
              const auto formant = rig.add (nodetype::formant);
              rig.insert ({ comb, formant });
              rig.modulate (rig.expression, 0, comb, 1, "pitch", 1.0);
          } },
    };
    return all;
}
} // namespace

TEST_CASE ("Oscillator: cost per sample of each mode", "[.voice-bench]")
{
    using S = std::vector<std::pair<const char*, float>>;
    const S a4 { { "pitch", 9.0f } };
    const auto with = [&] (S extra)
    {
        auto all = a4;
        all.insert (all.end(), extra.begin(), extra.end());
        return all;
    };

    const std::vector<OscillatorSetup> setups {
        { "Sine", with ({ { "position", 0.0f } }) },
        { "Triangle", with ({ { "position", 100.0f / 3.0f } }) },
        { "Saw", with ({}) },
        { "Square", with ({ { "position", 100.0f } }) },
        { "Between saw and square", with ({ { "position", 80.0f } }) },
        { "Pulse width", with ({ { "table", 1.0f }, { "position", 50.0f } }) },
        { "Saw, Unison 4", with ({ { "unison", 4.0f } }) },
        { "Saw, Unison 8", with ({ { "unison", 8.0f } }) },
        { "Saw, 2x", with ({ { "quality", 1.0f } }) },
        { "Saw, 4x", with ({ { "quality", 2.0f } }) },
        { "Sine, FM (2x)", with ({ { "position", 0.0f }, { "fmAmount", 50.0f } }), true },
        { "Sine, FM 4x", with ({ { "position", 0.0f }, { "fmAmount", 50.0f }, { "quality", 2.0f } }), true },
        { "Sine, Feedback (2x)", with ({ { "position", 0.0f }, { "feedback", 50.0f } }) },
        { "Saw, Sync (2x)", with ({}), false, true },
        { "Saw, Fold (2x)", with ({ { "fold", 50.0f } }) },
        { "Saw, Phase dist. (2x)", with ({ { "phaseDistortion", 50.0f } }) },
        { "Sine, Pulse (2x)", with ({ { "position", 0.0f }, { "phaseShape", 1.0f }, { "phaseDistortion", 50.0f } }) },
        { "Sine, Resonant (2x)",
          with ({ { "position", 0.0f }, { "phaseShape", 2.0f }, { "phaseDistortion", 50.0f } }) },
        { "Sine, Fixed formant (2x)",
          with ({ { "position", 0.0f }, { "phaseShape", 3.0f }, { "phaseDistortion", 50.0f } }) },
        { "Sine, Soft resonant (2x)",
          with ({ { "position", 0.0f }, { "phaseShape", 4.0f }, { "phaseDistortion", 50.0f } }) },
        { "Resonant, Unison 4 (2x)",
          with ({ { "position", 0.0f }, { "phaseShape", 2.0f }, { "phaseDistortion", 50.0f }, { "unison", 4.0f } }) },
        { "Sine, FM, Unison 4 (2x)", with ({ { "position", 0.0f }, { "fmAmount", 50.0f }, { "unison", 4.0f } }), true },
        { "Saw, Sync, Unison 4 (2x)", with ({ { "unison", 4.0f } }), false, true },
        { "Saw, Unison 8, Fold, 4x", with ({ { "unison", 8.0f }, { "fold", 50.0f }, { "quality", 2.0f } }) },
    };

    std::printf ("\nOscillator, one voice, A4, 512-sample blocks at 48 kHz:\n");

    for (const auto& setup : setups)
    {
        const auto ns = oscillatorCost (setup);
        // A share of one core at real time: ns per sample over the 20833 ns a sample lasts.
        std::printf ("  %-26s %7.1f ns/sample  %6.3f %% of a core\n", setup.name, ns,
                     ns / (1.0e9 / sampleRate) * 100.0);
    }
}

TEST_CASE ("Voice Instrument: cost of a few patches at 16 and 32 voices", "[.voice-bench]")
{
    std::printf ("\nVoice Instrument patches, held notes, 512-sample blocks at 48 kHz (share of one core; the last "
                 "column is the share of real time with the voices on every core, %u threads):\n",
                 std::thread::hardware_concurrency());

    for (const auto& patch : patches())
    {
        std::array<double, 3> shares {};

        for (size_t i = 0; i < shares.size(); ++i)
        {
            const auto count = i == 0 ? 16 : static_cast<int> (VoiceAllocator::maxVoices);
            PatchRig rig (count);
            patch.build (rig);
            shares[i] = rig.realTimeShare (i == 2);
            CHECK (rig.activeVoices() == count);
        }

        std::printf ("  %-48s 16 voices %6.2f %%   32 voices %6.2f %%   per voice %5.3f %%   every core %6.2f %%\n",
                     patch.name, shares[0] * 100.0, shares[1] * 100.0, shares[1] * 100.0 / VoiceAllocator::maxVoices,
                     shares[2] * 100.0);
    }
}

TEST_CASE ("Voice effects: cost per sample of the filters", "[.voice-bench]")
{
    const std::vector<EffectSetup> setups {
        { "Filter, Low-pass 12", nodetype::filter, { { "mode", 0.0f }, { "resonance", 50.0f } } },
        { "Filter, Low-pass 12, swept", nodetype::filter, { { "mode", 0.0f }, { "resonance", 50.0f } }, "cutoff" },
        { "Filter, Ladder", nodetype::filter, { { "mode", 4.0f }, { "resonance", 50.0f } } },
        { "Filter, Ladder, swept", nodetype::filter, { { "mode", 4.0f }, { "resonance", 50.0f } }, "cutoff" },
        { "Filter, Low-pass 12, 1x",
          nodetype::filter,
          { { "mode", 0.0f }, { "resonance", 50.0f }, { "oversampling", 0.0f } } },
        { "Filter, Ladder, 1x",
          nodetype::filter,
          { { "mode", 4.0f }, { "resonance", 50.0f }, { "oversampling", 0.0f } } },
        { "Filter, Ladder, 4x",
          nodetype::filter,
          { { "mode", 4.0f }, { "resonance", 50.0f }, { "oversampling", 2.0f } } },
        { "Filter, Low-pass 12, stereo",
          nodetype::filter,
          { { "mode", 0.0f }, { "resonance", 50.0f } },
          nullptr,
          true },
        { "Filter, Ladder, stereo", nodetype::filter, { { "mode", 4.0f }, { "resonance", 50.0f } }, nullptr, true },
        { "Filter, Low-pass 12, FM",
          nodetype::filter,
          { { "mode", 0.0f }, { "resonance", 50.0f } },
          nullptr,
          false,
          true },
        { "Filter, Low-pass 12, 1x, FM",
          nodetype::filter,
          { { "mode", 0.0f }, { "resonance", 50.0f }, { "oversampling", 0.0f } },
          nullptr,
          false,
          true },
        { "Filter, Ladder, FM", nodetype::filter, { { "mode", 4.0f }, { "resonance", 50.0f } }, nullptr, false, true },
        { "Filter, Ladder, 4x, FM",
          nodetype::filter,
          { { "mode", 4.0f }, { "resonance", 50.0f }, { "oversampling", 2.0f } },
          nullptr,
          false,
          true },
        { "Filter, Ladder, stereo, FM",
          nodetype::filter,
          { { "mode", 4.0f }, { "resonance", 50.0f } },
          nullptr,
          true,
          true },
        { "Filter, Diode, FM", nodetype::filter, { { "mode", 5.0f }, { "resonance", 50.0f } }, nullptr, false, true },
        { "Filter, Diode", nodetype::filter, { { "mode", 5.0f }, { "resonance", 50.0f } } },
        { "Filter, Diode, swept", nodetype::filter, { { "mode", 5.0f }, { "resonance", 50.0f } }, "cutoff" },
        { "Filter, Diode, stereo", nodetype::filter, { { "mode", 5.0f }, { "resonance", 50.0f } }, nullptr, true },
        { "Filter, Sallen-Key", nodetype::filter, { { "mode", 6.0f }, { "resonance", 50.0f } } },
        { "Filter, Sallen-Key, swept", nodetype::filter, { { "mode", 6.0f }, { "resonance", 50.0f } }, "cutoff" },
        { "Filter, Sallen-Key, stereo", nodetype::filter, { { "mode", 6.0f }, { "resonance", 50.0f } }, nullptr, true },
        { "Filter, Notches, 8", nodetype::filter, { { "mode", 7.0f }, { "oversampling", 0.0f } } },
        { "Filter, Notches, 8, swept", nodetype::filter, { { "mode", 7.0f }, { "oversampling", 0.0f } }, "cutoff" },
        { "Filter, Disperser, 32",
          nodetype::filter,
          { { "mode", 8.0f }, { "oversampling", 0.0f }, { "count", 8.0f } } },
        { "Filter, Disperser, 64, swept, stereo",
          nodetype::filter,
          { { "mode", 8.0f }, { "oversampling", 0.0f }, { "count", 16.0f } },
          "cutoff",
          true },
        { "Filter, Peak", nodetype::filter, { { "mode", 11.0f }, { "resonance", 50.0f } } },
        { "Filter, Peak, swept", nodetype::filter, { { "mode", 11.0f }, { "resonance", 50.0f } }, "cutoff" },
        { "Filter, Band-reject 12", nodetype::filter, { { "mode", 12.0f }, { "resonance", 50.0f } } },
        { "Filter, Band-reject 48, swept",
          nodetype::filter,
          { { "mode", 12.0f }, { "resonance", 50.0f }, { "slope", 3.0f } },
          "cutoff" },
        { "Filter, Band-reject 24, width swept",
          nodetype::filter,
          { { "mode", 12.0f }, { "resonance", 50.0f }, { "slope", 1.0f } },
          "width" },
        { "Filter, Comb +", nodetype::filter, { { "mode", 9.0f }, { "oversampling", 0.0f }, { "resonance", 50.0f } } },
        { "Filter, Comb +, swept",
          nodetype::filter,
          { { "mode", 9.0f }, { "oversampling", 0.0f }, { "resonance", 50.0f } },
          "cutoff" },
        { "Filter, Comb -, swept, stereo",
          nodetype::filter,
          { { "mode", 10.0f }, { "oversampling", 0.0f }, { "resonance", 50.0f } },
          "cutoff",
          true },
        { "Comb, Feedback", nodetype::comb, { { "mode", 1.0f } } },
        { "Comb, Feedback, pitch swept", nodetype::comb, { { "mode", 1.0f } }, "pitch" },
        { "Resonators, 16", nodetype::resonators, {} },
        { "Resonators, 64", nodetype::resonators, { { "partials", 64.0f }, { "pitch", -24.0f } } },
        { "String", nodetype::string, {} },
        { "String, stiff", nodetype::string, { { "stiffness", 50.0f } } },
        { "String, stiff, 3 strings", nodetype::string, { { "stiffness", 50.0f }, { "strings", 3.0f } } },
        { "String, stiff, 3, pitch swept", nodetype::string, { { "stiffness", 50.0f }, { "strings", 3.0f } }, "pitch" },
        { "Pipe", nodetype::pipe, {} },
        { "Pipe, pitch swept", nodetype::pipe, {}, "pitch" },
        { "Reed, Straight", nodetype::reed, {} },
        { "Reed, Cone", nodetype::reed, { { "bore", 1.0f } } },
        { "Reed, Cone, breath swept", nodetype::reed, { { "bore", 1.0f } }, "breath" },
        { "Lips", nodetype::lips, {} },
        { "Lips, breath swept", nodetype::lips, {}, "breath" },
        { "Partials, 32", nodetype::partials, {} },
        { "Partials, 64", nodetype::partials, { { "partials", 64.0f }, { "tilt", 0.0f }, { "pitch", -24.0f } } },
        { "Partials, 64, all of it",
          nodetype::partials,
          { { "partials", 64.0f },
            { "pitch", -24.0f },
            { "tilt", 0.0f },
            { "fall", 1.0f },
            { "levelDrift", 50.0f },
            { "pitchDrift", 10.0f } },
          "combShift" },
        { "Resonators, 64, pitch swept", nodetype::resonators, { { "partials", 64.0f } }, "pitch" },
        { "OTT", nodetype::ott, {} },
        { "Frequency Shifter", nodetype::frequencyShifter, {} },
        { "Frequency Shifter, shift swept", nodetype::frequencyShifter, { { "feedback", 50.0f } }, "shift" },
        { "Pitch Shifter", nodetype::pitchShifter, {} },
        { "Pitch Shifter, Spread, Size 300",
          nodetype::pitchShifter,
          { { "spread", 10.0f }, { "sizeMs", 300.0f }, { "feedback", 50.0f } } },
        { "Low-pass Gate", nodetype::lowPassGate, { { "open", 40.0f } } },
        { "Low-pass Gate, open swept", nodetype::lowPassGate, {}, "open" },
        { "Low-pass Gate, Low-pass", nodetype::lowPassGate, { { "mode", 1.0f }, { "open", 40.0f } } },
        { "Low-pass Gate, stereo", nodetype::lowPassGate, { { "open", 40.0f } }, nullptr, true },
        { "Rotary", nodetype::rotary, { { "speed", 100.0f }, { "drive", 6.0f } } },
        { "Formant", nodetype::formant, {} },
        { "Grains, 6 at once", nodetype::grains, {} },
        { "Grains, 6 at once, pitch swept", nodetype::grains, {}, "pitch" },
        { "Grains, 16 at once", nodetype::grains, { { "density", 16.0f }, { "spray", 300.0f } } },
        { "Grains, 32 at once", nodetype::grains, { { "density", 32.0f }, { "spray", 300.0f } } },
        { "Formant, vowel swept", nodetype::formant, {}, "vowel" },
    };

    std::printf ("\nVoice effects, one voice, a 110 Hz saw on both channels (stereo: 165 Hz on the right), 512-sample "
                 "blocks at 48 kHz:\n");

    for (const auto& setup : setups)
    {
        const auto ns = effectCost (setup);
        std::printf ("  %-30s %7.1f ns/sample  %6.3f %% of a core\n", setup.name, ns,
                     ns / (1.0e9 / sampleRate) * 100.0);
    }
}

TEST_CASE ("Voice Instrument: what the default voice graph's parts cost", "[.voice-bench]")
{
    // The default voice graph, taken apart: each line removes more of it. 32 held voices; the cost per voice of each.
    const auto remove = [] (PatchRig& rig, std::initializer_list<ObjectId> nodes)
    {
        juce::Array<juce::var> ids;

        for (const auto id : nodes)
            ids.add (id);

        rig.edit ("removeNodes", { { "nodeIds", juce::var (ids) } });
    };
    const auto drift = [] (const PatchRig& rig) { return nodeOfType (rig.voice(), nodetype::random).id; };
    const auto output = [] (const PatchRig& rig) { return nodeOfType (rig.voice(), nodetype::voiceOutput).id; };

    const std::vector<Patch> parts {
        { "Whole (Note Expression, Drift, Oscillator, ADSR, Gain)", [] (PatchRig&) {} },
        { "Without Drift", [&] (PatchRig& rig) { remove (rig, { drift (rig) }); } },
        { "Without Drift, ADSR, Gain (Oscillator to output)",
          [&] (PatchRig& rig)
          {
              remove (rig, { drift (rig), rig.adsr, rig.gain });
              rig.connect (rig.oscillator, 0, output (rig), 0);
          } },
        { "Note Expression and output only",
          [&] (PatchRig& rig) { remove (rig, { drift (rig), rig.adsr, rig.gain, rig.oscillator }); } },
        { "Output only",
          [&] (PatchRig& rig) { remove (rig, { drift (rig), rig.adsr, rig.gain, rig.oscillator, rig.expression }); } },
    };

    std::printf ("\nThe default voice graph's parts, 32 held voices, 512-sample blocks at 48 kHz:\n");

    for (const auto& part : parts)
    {
        PatchRig rig (static_cast<int> (VoiceAllocator::maxVoices));
        part.build (rig);
        const auto share = rig.realTimeShare();
        std::printf ("  %-56s %6.2f %% of a core   %6.1f ns a sample a voice\n", part.name, share * 100.0,
                     share * 1.0e9 / sampleRate / VoiceAllocator::maxVoices);
    }
}
