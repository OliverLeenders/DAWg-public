#include "TestUtils.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <set>

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

// The Random source and the modulation utilities (docs/design/voice-instrument-roadmap.md, B1 to B3).

namespace
{
// A node of a type with some parameters set, run directly.
struct Rig
{
    Rig (const char* type, std::initializer_list<std::pair<const char*, float>> settings, const Curve& shape = {})
        : node (NodeRegistry::builtin().create (type))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ sampleRate, 48000 });

        for (const auto& [id, value] : settings)
            set (id, value);

        GraphNode model;
        model.type = type;
        model.modulationShape = shape;
        node->configure (model);
    }

    void set (const char* id, float value) const
    {
        const auto index = node->descriptor().indexOfParam (id);
        REQUIRE (index >= 0);
        node->params().set (static_cast<size_t> (index), value);
    }

    // Runs one block with constant or given signal inputs and note-ons at the given samples.
    [[nodiscard]] std::vector<float> run (int numSamples, std::vector<std::vector<float>> inputs = {},
                                          std::initializer_list<int> noteOns = {}) const
    {
        StereoBuffer out (numSamples);
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        std::vector<AudioInput> ins;

        for (auto& input : inputs)
        {
            input.resize (static_cast<size_t> (numSamples), input.empty() ? 0.0f : input.back());
            ins.push_back ({ input.data(), input.data() });
        }

        EventBuffer events;

        for (const auto at : noteOns)
        {
            NoteEvent event;
            event.type = NoteEventType::noteOn;
            event.sampleOffset = at;
            event.noteId = static_cast<ObjectId> (at + 1);
            std::ignore = events.add (event);
        }

        ProcessContext context;
        context.numSamples = numSamples;
        context.audioOutputs = outputs;
        context.audioInputs = ins;
        context.eventsIn = &events;
        node->process (context);
        return out.left();
    }

    std::unique_ptr<Node> node;
};

[[nodiscard]] std::set<float> distinct (const std::vector<float>& values)
{
    return { values.begin(), values.end() };
}

[[nodiscard]] float largestStep (const std::vector<float>& values)
{
    auto largest = 0.0f;

    for (size_t i = 1; i < values.size(); ++i)
        largest = std::max (largest, std::abs (values[i] - values[i - 1]));

    return largest;
}
} // namespace

TEST_CASE ("Random steps to a new value at its rate, repeatably for a seed", "[modulation][random]")
{
    // 100 ms steps over half a second: five values, each held for 4800 samples.
    Rig stepped (nodetype::random, { { "mode", 1.0f }, { "rateMs", 100.0f } });
    const auto out = stepped.run (24000);
    CHECK (distinct (out).size() == 5);
    CHECK (std::ranges::all_of (out, [] (float x) { return x >= -1.0f && x <= 1.0f; }));
    CHECK (juce::exactlyEqual (out[0], out[4790]));
    CHECK_FALSE (juce::exactlyEqual (out[4790], out[4810]));

    // The same seed gives the same values; another gives others.
    Rig same (nodetype::random, { { "mode", 1.0f }, { "rateMs", 100.0f } });
    CHECK (same.run (24000) == out);
    Rig other (nodetype::random, { { "mode", 1.0f }, { "rateMs", 100.0f }, { "seed", 7.0f } });
    CHECK (other.run (24000) != out);

    // Two steps are -1 and 1; Zero at 100 % puts them at 0 and 1.
    Rig coarse (nodetype::random, { { "mode", 1.0f }, { "rateMs", 10.0f }, { "steps", 1.0f }, { "zero", 2.0f } });
    const auto levels = distinct (coarse.run (48000));
    CHECK (levels == std::set<float> { 0.0f, 1.0f });
}

TEST_CASE ("Random on trigger holds until a note or a rising edge", "[modulation][random]")
{
    Rig held (nodetype::random, { { "mode", 0.0f } });
    const auto out = held.run (4000, {}, { 1000, 3000 });
    CHECK (distinct (std::vector (out.begin(), out.begin() + 1000)).size() == 1);
    CHECK (distinct (std::vector (out.begin() + 1000, out.begin() + 3000)).size() == 1);
    CHECK_FALSE (juce::exactlyEqual (out[999], out[1000]));
    CHECK_FALSE (juce::exactlyEqual (out[2999], out[3000]));

    // An audio trigger's rising edge, on the second input.
    Rig triggered (nodetype::random, { { "mode", 0.0f } });
    std::vector<float> trigger (2000, 0.0f);
    std::fill (trigger.begin() + 500, trigger.end(), 1.0f);
    const auto edged = triggered.run (2000, { {}, trigger });
    CHECK (distinct (edged).size() == 2);
    CHECK_FALSE (juce::exactlyEqual (edged[499], edged[500]));
}

TEST_CASE ("Random's smooth mode and smoothing leave no jumps", "[modulation][random]")
{
    // Smooth at 100 ms: no sample moves far, yet it wanders.
    Rig smooth (nodetype::random, { { "mode", 2.0f }, { "rateMs", 100.0f } });
    const auto wander = smooth.run (48000);
    CHECK (largestStep (wander) < 0.01f);
    CHECK (std::ranges::max (wander) - std::ranges::min (wander) > 0.3f);

    // Stepped with 20 ms of smoothing: the steps are glides.
    Rig glided (nodetype::random, { { "mode", 1.0f }, { "rateMs", 100.0f }, { "smoothMs", 20.0f } });
    CHECK (largestStep (glided.run (48000)) < 0.01f);
}

TEST_CASE ("Math scales, offsets, inverts and combines with B", "[modulation][utilities]")
{
    Rig math (nodetype::math, { { "scale", 50.0f }, { "offset", 25.0f } });
    CHECK_THAT (math.run (4, { { 0.5f } })[0], WithinAbs (0.5, 1.0e-6));

    math.set ("invert", 1.0f);
    CHECK_THAT (math.run (4, { { 0.5f } })[0], WithinAbs (0.0, 1.0e-6));

    // Multiplying by B is depth modulation (A5); the output stays within -1..1.
    Rig depth (nodetype::math, { { "combine", 2.0f } });
    CHECK_THAT (depth.run (4, { { 0.8f }, { 0.5f } })[0], WithinAbs (0.4, 1.0e-6));
    depth.set ("combine", 1.0f);
    CHECK_THAT (depth.run (4, { { 0.8f }, { 0.5f } })[0], WithinAbs (1.0, 1.0e-6));
    depth.set ("combine", 3.0f);
    CHECK_THAT (depth.run (4, { { 0.8f }, { 0.5f } })[0], WithinAbs (0.5, 1.0e-6));

    // B unconnected and Off: B plays no part.
    Rig plain (nodetype::math, {});
    CHECK_THAT (plain.run (4, { { -0.3f } })[0], WithinAbs (-0.3, 1.0e-6));
}

TEST_CASE ("Curve remaps its input through the drawn curve", "[modulation][utilities]")
{
    Rig identity (nodetype::modCurve, {});
    CHECK_THAT (identity.run (4, { { 0.3f } })[0], WithinAbs (0.3, 1.0e-6));

    // A falling line inverts; the input is clamped to -1..1 first.
    const Curve falling { { 0, 1.0 }, { modulationShapeTicks, -1.0 } };
    Rig inverted (nodetype::modCurve, {}, falling);
    CHECK_THAT (inverted.run (4, { { 0.3f } })[0], WithinAbs (-0.3, 1.0e-6));
    CHECK_THAT (inverted.run (4, { { 3.0f } })[0], WithinAbs (-1.0, 1.0e-6));
}

TEST_CASE ("Quantise moves its input to steps or to a scale's keys", "[modulation][utilities]")
{
    Rig steps (nodetype::quantise, { { "steps", 4.0f } });
    CHECK_THAT (steps.run (4, { { 0.37f } })[0], WithinAbs (0.25, 1.0e-6));
    CHECK_THAT (steps.run (4, { { -0.9f } })[0], WithinAbs (-1.0, 1.0e-6));

    // A pitch signal: C#4 in C major goes down to C4 (ties go down), F#4 in G major stays.
    Rig major (nodetype::quantise, { { "mode", 1.0f }, { "scale", 0.0f }, { "root", 0.0f } });
    CHECK_THAT (major.run (4, { { static_cast<float> (pitchSignal (61.0)) } })[0],
                WithinAbs (pitchSignal (60.0), 1.0e-6));
    CHECK_THAT (major.run (4, { { static_cast<float> (pitchSignal (63.2)) } })[0],
                WithinAbs (pitchSignal (62.0), 1.0e-6));
    major.set ("root", 7.0f);
    CHECK_THAT (major.run (4, { { static_cast<float> (pitchSignal (66.0)) } })[0],
                WithinAbs (pitchSignal (66.0), 1.0e-6));
}

TEST_CASE ("Slew limits how fast its input rises and falls", "[modulation][utilities]")
{
    // Rise 100 ms for a whole swing: from 0 to 1 takes 50 ms. Fall 0 follows at once.
    Rig slew (nodetype::slew, { { "riseMs", 100.0f }, { "fallMs", 0.0f } });
    std::vector<float> input (4800, 1.0f);
    input[0] = 0.0f;
    const auto rising = slew.run (4800, { input });
    CHECK_THAT (rising[1200], WithinAbs (0.5, 0.01));
    CHECK_THAT (rising[2500], WithinAbs (1.0, 1.0e-6));

    const auto falling = slew.run (4, { { -1.0f } });
    CHECK_THAT (falling[0], WithinAbs (-1.0, 1.0e-6));
}

TEST_CASE ("a new voice graph has analog drift on the oscillator's fine tuning, at no depth", "[modulation][random]")
{
    auto project = apply ({}, "addTrack", {});
    const auto trackId = project.tracks[0]->id;
    project = apply (project, "addNode", { { "trackId", trackId }, { "type", nodetype::mpeSynth } });
    const auto synthId = project.tracks[0]->graph.nodes.back().id;
    project = apply (project, "convertToVoiceGraph", { { "trackId", trackId }, { "nodeId", synthId } });

    const auto& graph = project.tracks[0]->graph;
    const auto& voice = *graph.nodes[static_cast<size_t> (graph.indexOfNode (synthId))].voiceGraph;
    const auto random = std::ranges::find (voice.nodes, juce::String (nodetype::random), &GraphNode::type);
    const auto oscillator = std::ranges::find (voice.nodes, juce::String (nodetype::oscillator), &GraphNode::type);
    REQUIRE (random != voice.nodes.end());
    REQUIRE (oscillator != voice.nodes.end());
    CHECK (juce::exactlyEqual (random->params.at ("mode"), 2.0));
    CHECK (oscillator->modulations.at (1).param == "fine");
    CHECK (juce::exactlyEqual (oscillator->modulations.at (1).depth, 0.0));
    CHECK (std::ranges::any_of (voice.connections, [&] (const Connection& c)
                                { return c.fromNode == random->id && c.toNode == oscillator->id && c.toPort == 1; }));
}
