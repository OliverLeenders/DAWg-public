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

        model.type = type;
        model.modulationShape = shape;
        node->configure (model);
    }

    void bypass (bool bypassed)
    {
        model.bypassed = bypassed;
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

    // Runs one block with the given events, inside a voice slot when `info` is given; returns every output's left
    // channel.
    [[nodiscard]] std::vector<std::vector<float>> play (int numSamples, const std::vector<NoteEvent>& noteEvents,
                                                        const VoiceSlotInfo* info = nullptr) const
    {
        const auto count = node->descriptor().outputs.size();
        std::vector<StereoBuffer> buffers;
        std::vector<AudioOutput> outputs;
        buffers.reserve (count);

        for (size_t i = 0; i < count; ++i)
        {
            buffers.emplace_back (numSamples);
            outputs.push_back ({ buffers.back().channels()[0], buffers.back().channels()[1] });
        }

        EventBuffer events;

        for (const auto& event : noteEvents)
            std::ignore = events.add (event);

        Transport transport;
        ProcessContext context;
        context.numSamples = numSamples;
        context.audioOutputs = outputs;
        context.eventsIn = &events;
        context.transport = &transport;
        context.voiceInfo = info;
        node->process (context);

        std::vector<std::vector<float>> result;

        for (auto& buffer : buffers)
            result.push_back (buffer.left());

        return result;
    }

    std::unique_ptr<Node> node;
    GraphNode model;
};

[[nodiscard]] NoteEvent noteEvent (NoteEventType type, int at, ObjectId noteId = 1)
{
    NoteEvent event;
    event.type = type;
    event.sampleOffset = at;
    event.noteId = noteId;
    return event;
}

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
    const auto inverting = math.run (4800, { { 0.5f } });
    CHECK_THAT (inverting.back(), WithinAbs (0.0, 1.0e-6));
    CHECK (largestStep (inverting) < 0.001f); // over 20 ms, not at once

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

TEST_CASE ("Curve gives the drawn curve's value however its input moves", "[modulation][utilities]")
{
    // Straight, bent, held and free segments, a jump, and nothing drawn before the first point or after the last.
    constexpr auto at = [] (double share)
    { return static_cast<Ticks> (share * static_cast<double> (modulationShapeTicks)); };
    const Curve shape { { at (0.1), -0.8 },
                        { at (0.1), -0.6 },
                        { at (0.3), 0.9, CurveShape::power, 0.5 },
                        { at (0.4), 0.2, CurveShape::hold },
                        { at (0.5), 0.5 },
                        { at (0.6), 0.1 },
                        { at (0.6), 0.7, CurveShape::free, 0.0, 0.2, 0.8 },
                        { at (0.7), -0.3, CurveShape::smooth },
                        { at (0.8), 0.4 },
                        { at (0.95), -1.0 } };
    Rig curve (nodetype::modCurve, {}, shape);

    // Rising, falling, held still, and jumping about; past the ends of -1..1 too.
    std::vector<float> input;

    for (int i = 0; i <= 2200; ++i)
        input.push_back (-1.1f + 0.001f * static_cast<float> (i));

    for (int i = 0; i <= 500; ++i)
        input.push_back (1.0f - 0.004f * static_cast<float> (i));

    input.insert (input.end(), 50, 0.25f);

    for (int i = 0; i < 500; ++i)
        input.push_back (std::sin (static_cast<float> (i * i)));

    const auto out = curve.run (static_cast<int> (input.size()), { input });
    size_t different = 0;

    for (size_t s = 0; s < input.size(); ++s)
    {
        const auto time = (static_cast<double> (std::clamp (input[s], -1.0f, 1.0f)) + 1.0) * 0.5
                          * static_cast<double> (modulationShapeTicks);
        const auto expected = static_cast<float> (std::clamp (evaluateCurve (shape, time, 0.0), -1.0, 1.0));
        different += juce::exactlyEqual (out[s], expected) ? 0U : 1U;
    }

    CHECK (different == 0);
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

TEST_CASE ("a bypassed modulation utility passes its input, and a bypassed source gives nothing",
           "[modulation][utilities]")
{
    const Curve falling { { 0, 1.0 }, { modulationShapeTicks, -1.0 } };

    // Each changes 0.3 when it is on.
    Rig math (nodetype::math, { { "scale", 50.0f } });
    Rig curve (nodetype::modCurve, {}, falling);
    Rig quantise (nodetype::quantise, { { "steps", 1.0f } });
    Rig slew (nodetype::slew, { { "riseMs", 10000.0f } });
    std::ignore = slew.run (4, { { 0.0f } });

    for (auto* rig : { &math, &curve, &quantise, &slew })
    {
        INFO (rig->model.type);
        CHECK (std::abs (rig->run (4, { { 0.3f } })[3] - 0.3f) > 0.01f);
        rig->bypass (true);
        CHECK (juce::exactlyEqual (rig->run (4, { { 0.3f } })[3], 0.3f));
    }

    // Back on, the Slew goes on from where its input has got to.
    slew.bypass (false);
    CHECK_THAT (slew.run (4, { { 0.3f } })[3], WithinAbs (0.3, 1.0e-6));

    Rig follower (nodetype::envelopeFollower, { { "attackMs", 0.0f } });
    CHECK_THAT (follower.run (4, { { 0.3f } })[3], WithinAbs (0.3, 1.0e-6));
    follower.bypass (true);
    CHECK (juce::exactlyEqual (follower.run (4, { { 0.3f } })[3], 0.0f));

    // Voice Info counts on while bypassed: the second note is still the second.
    Rig info (nodetype::voiceInfo, {});
    info.bypass (true);
    std::ignore = info.play (10, { noteEvent (NoteEventType::noteOn, 0, 1) });
    CHECK (juce::exactlyEqual (info.play (10, { noteEvent (NoteEventType::noteOn, 0, 2) })[1][5], 0.0f));
    info.bypass (false);
    CHECK_THAT (info.play (10, {})[1][5], WithinAbs (1.0, 1.0e-6));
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
    CHECK (oscillator->modulations.at (3).param == "fine");
    CHECK (juce::exactlyEqual (oscillator->modulations.at (3).depth, 0.0));
    CHECK (std::ranges::any_of (voice.connections, [&] (const Connection& c)
                                { return c.fromNode == random->id && c.toNode == oscillator->id && c.toPort == 3; }));
}

TEST_CASE ("Voice Info gives a voice's slot, a round robin and its unison place", "[modulation][voiceinfo]")
{
    // In a voice slot: the third of five voices, the second of three unison copies, the seventh note played.
    VoiceSlotInfo info;
    info.slotIndex = 2;
    info.slotCount = 5;
    info.unisonIndex = 1;
    info.unisonCount = 3;
    info.noteNumber = 6;

    Rig unipolar (nodetype::voiceInfo, { { "cycle", 4.0f } });
    const auto out = unipolar.play (8, { noteEvent (NoteEventType::noteOn, 4) }, &info);
    REQUIRE (out.size() == 3);
    CHECK (juce::exactlyEqual (out[0][3], 0.0f)); // nothing before the note
    CHECK_THAT (out[0][4], WithinAbs (0.5, 1.0e-6));
    CHECK_THAT (out[1][4], WithinAbs (2.0 / 3.0, 1.0e-6)); // 6 % 4 = 2 of 0..3
    CHECK_THAT (out[2][4], WithinAbs (0.5, 1.0e-6));

    Rig bipolar (nodetype::voiceInfo, { { "range", 1.0f }, { "cycle", 4.0f } });
    const auto centred = bipolar.play (8, { noteEvent (NoteEventType::noteOn, 0) }, &info);
    CHECK_THAT (centred[0][0], WithinAbs (0.0, 1.0e-6));
    CHECK_THAT (centred[1][0], WithinAbs (1.0 / 3.0, 1.0e-6));
    CHECK_THAT (centred[2][0], WithinAbs (0.0, 1.0e-6));

    // Outside a Voice Instrument it counts its own notes: a round robin of 2 alternates 0 and 1.
    Rig track (nodetype::voiceInfo, {});
    const auto alternating =
        track.play (30, { noteEvent (NoteEventType::noteOn, 0, 1), noteEvent (NoteEventType::noteOn, 10, 2),
                          noteEvent (NoteEventType::noteOn, 20, 3) });
    CHECK (juce::exactlyEqual (alternating[1][5], 0.0f));
    CHECK (juce::exactlyEqual (alternating[1][15], 1.0f));
    CHECK (juce::exactlyEqual (alternating[1][25], 0.0f));
    CHECK (juce::exactlyEqual (alternating[0][25], 0.0f));
}

TEST_CASE ("the ADSR's delay, hold and loop", "[modulation][adsr]")
{
    // Delay 10 ms, attack 10 ms, hold 10 ms, decay 10 ms to 50 %: still 0 at 9 ms, at the top from 20 to 30 ms.
    Rig adsr (nodetype::adsr, { { "delayMs", 10.0f },
                                { "attackMs", 10.0f },
                                { "holdMs", 10.0f },
                                { "decayMs", 10.0f },
                                { "sustain", 50.0f } });
    const auto env = adsr.play (4800, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK (juce::exactlyEqual (env[430], 0.0f));
    CHECK (env[700] > 0.0f);
    CHECK_THAT (env[1000], WithinAbs (1.0, 1.0e-6));
    CHECK_THAT (env[1400], WithinAbs (1.0, 1.0e-6));
    CHECK (env[1700] < 1.0f);
    CHECK_THAT (env[2500], WithinAbs (0.5, 1.0e-6));

    // Looping: the attack starts again after each decay, so the level keeps moving between the sustain and the top.
    Rig looping (
        nodetype::adsr,
        { { "attackMs", 10.0f }, { "decayMs", 10.0f }, { "sustain", 0.0f }, { "loop", 1.0f }, { "releaseMs", 10.0f } });
    const auto loop = looping.play (4800, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK (std::ranges::max (std::vector (loop.begin() + 2400, loop.end())) > 0.99f);
    CHECK (std::ranges::min (std::vector (loop.begin() + 2400, loop.end())) < 0.01f);

    // Released, it leaves the loop.
    const auto released = looping.play (4800, { noteEvent (NoteEventType::noteOff, 0) })[0];
    CHECK (juce::exactlyEqual (released.back(), 0.0f));
}

// A Stages that takes 100, 200, 300 and 400 samples at the rig's rate, to 80, 20 and 60 % and back to 10 %.
[[nodiscard]] Rig stagesRig (std::initializer_list<std::pair<const char*, float>> more = {})
{
    constexpr float msFor100Samples = 100.0f / 48.0f;
    Rig rig (nodetype::stages, { { "level1", 80.0f },
                                 { "level2", 20.0f },
                                 { "level3", 60.0f },
                                 { "level4", 10.0f },
                                 { "time1Ms", msFor100Samples },
                                 { "time2Ms", 2.0f * msFor100Samples },
                                 { "time3Ms", 3.0f * msFor100Samples },
                                 { "time4Ms", 4.0f * msFor100Samples } });

    for (const auto& [id, value] : more)
        rig.set (id, value);

    return rig;
}

TEST_CASE ("Stages goes to each level in its time, holds the third and ends at the fourth", "[modulation][stages]")
{
    const auto rig = stagesRig();
    CHECK_THAT (rig.play (50, {})[0].back(), WithinAbs (0.1, 1.0e-6)); // at rest at Level 4

    const auto held = rig.play (1000, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK_THAT (held[49], WithinAbs (0.45, 1.0e-4)); // halfway from 10 to 80 %
    CHECK_THAT (held[100], WithinAbs (0.8, 0.005));
    CHECK_THAT (held[200], WithinAbs (0.5, 0.005));
    CHECK_THAT (held[300], WithinAbs (0.2, 0.005));
    CHECK_THAT (held[450], WithinAbs (0.4, 0.005));
    CHECK_THAT (held[620], WithinAbs (0.6, 1.0e-6));
    CHECK_THAT (held[999], WithinAbs (0.6, 1.0e-6));
    CHECK (largestStep (held) < 0.0075f);

    const auto released = rig.play (1000, { noteEvent (NoteEventType::noteOff, 0) })[0];
    CHECK_THAT (released[199], WithinAbs (0.35, 1.0e-4));
    CHECK_THAT (released[420], WithinAbs (0.1, 1.0e-6));
    CHECK_THAT (released[999], WithinAbs (0.1, 1.0e-6));
}

TEST_CASE ("Stages leaves any stage for the fourth when the note ends, without a jump", "[modulation][stages]")
{
    for (const auto off : { 50, 200, 450, 800 })
    {
        const auto rig = stagesRig();
        const auto out =
            rig.play (2000, { noteEvent (NoteEventType::noteOn, 0), noteEvent (NoteEventType::noteOff, off) })[0];
        const auto at = static_cast<size_t> (off);
        CAPTURE (off, out[at - 1]);
        CHECK (largestStep (out) < 0.0075f);
        CHECK_THAT (out[at + 199], WithinAbs ((static_cast<double> (out[at - 1]) + 0.1) / 2.0, 1.0e-3));
        CHECK_THAT (out[at + 420], WithinAbs (0.1, 1.0e-6));
    }
}

TEST_CASE ("Stages at a constant rate, sped up and looping", "[modulation][stages]")
{
    // From 10 to 80 % is 70 % of the way, so it takes 70 of the 100 samples.
    const auto constantRate = stagesRig ({ { "constantRate", 1.0f } });
    const auto rated = constantRate.play (300, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK_THAT (rated[34], WithinAbs (0.45, 1.0e-3));
    CHECK (std::abs (std::distance (rated.begin(), std::ranges::max_element (rated)) - 70) <= 1);

    // An octave faster, each stage takes half its time.
    const auto fast = stagesRig ({ { "speed", 1.0f } });
    const auto sped = fast.play (400, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK_THAT (sped[24], WithinAbs (0.45, 1.0e-4));
    CHECK_THAT (sped[150], WithinAbs (0.2, 0.005));
    CHECK_THAT (sped[320], WithinAbs (0.6, 1.0e-6));

    // Looping, it goes from Level 3 to Level 1 again while the note is held, and leaves the loop at its end.
    const auto looping = stagesRig ({ { "loop", 1.0f } });
    const auto loop = looping.play (4800, { noteEvent (NoteEventType::noteOn, 0) })[0];
    const std::vector late (loop.begin() + 2400, loop.end());
    CHECK (std::ranges::max (late) > 0.79f);
    CHECK (std::ranges::min (late) < 0.21f);
    CHECK (largestStep (loop) < 0.0075f);
    CHECK_THAT (looping.play (4800, { noteEvent (NoteEventType::noteOff, 0) })[0].back(), WithinAbs (0.1, 1.0e-6));
}

TEST_CASE ("Stages in Decibels falls in a straight line in dB and rises as a DX7 does", "[modulation][stages]")
{
    const Rig rig (nodetype::stages, { { "level1", 100.0f },
                                       { "level2", 50.0f },
                                       { "level3", 50.0f },
                                       { "level4", 0.0f },
                                       { "time1Ms", 100.0f },
                                       { "time2Ms", 100.0f },
                                       { "time3Ms", 0.0f },
                                       { "time4Ms", 100.0f },
                                       { "curve", 1.0f } });
    CHECK (juce::exactlyEqual (rig.play (10, {})[0].back(), 0.0f)); // 0 % is silence, not 96 dB down

    const auto dB = [] (float amplitude) { return 20.0 * std::log10 (static_cast<double> (amplitude)); };
    const auto out = rig.play (12000, { noteEvent (NoteEventType::noteOn, 0) })[0];

    // A rise goes from 50 dB down towards 12 dB over the top, and is at the top at the end of the stage.
    for (const auto part : { 0.1, 0.25, 0.5, 0.9 })
        CHECK_THAT (dB (out[static_cast<size_t> (part * 4800.0) - 1]),
                    WithinAbs (96.0 * (0.125 - 0.645 * std::pow (0.125 / 0.645, part)), 0.01));

    CHECK_THAT (dB (out[4799]), WithinAbs (0.0, 0.02));
    CHECK_THAT (dB (out[4799 + 1200]), WithinAbs (-12.0, 0.02));
    CHECK_THAT (dB (out[4799 + 2400]), WithinAbs (-24.0, 0.02));
    CHECK_THAT (dB (out[11999]), WithinAbs (-48.0, 0.001));

    const auto released = rig.play (6000, { noteEvent (NoteEventType::noteOff, 0) })[0];
    CHECK_THAT (dB (released[2399]), WithinAbs (-72.0, 0.02));
    CHECK (juce::exactlyEqual (released.back(), 0.0f));
}

TEST_CASE ("Stages plays the same at any block size, and its times reach a minute", "[modulation][stages]")
{
    for (const auto curve : { 0.0f, 1.0f })
    {
        const auto whole = stagesRig ({ { "curve", curve } });
        const auto pieces = stagesRig ({ { "curve", curve } });
        const auto expected =
            whole.play (1700, { noteEvent (NoteEventType::noteOn, 0), noteEvent (NoteEventType::noteOff, 1000) })[0];
        std::vector<float> joined;

        for (int at = 0; at < 1700; at += 100)
        {
            std::vector<NoteEvent> events;

            if (at == 0)
                events.push_back (noteEvent (NoteEventType::noteOn, 0));

            if (at == 1000)
                events.push_back (noteEvent (NoteEventType::noteOff, 0));

            const auto piece = pieces.play (100, events)[0];
            joined.insert (joined.end(), piece.begin(), piece.end());
        }

        CHECK (joined == expected);
    }

    const Rig slow (nodetype::stages, { { "time1Ms", 60000.0f } });
    CHECK_THAT (slow.play (48000, { noteEvent (NoteEventType::noteOn, 0) })[0].back(), WithinAbs (1.0 / 60.0, 1.0e-6));
}

TEST_CASE ("the LFO's Envelope mode plays its shape once and holds at the sustain point", "[modulation][lfo]")
{
    // A ramp from -1 to 1 over 100 ms, held at 50 % (the middle, 0) until the note ends.
    const Curve ramp { { 0, -1.0 }, { modulationShapeTicks, 1.0 } };
    Rig envelope (nodetype::lfo, { { "mode", 1.0f }, { "rateMs", 100.0f }, { "sustain", 50.0f } }, ramp);

    const auto before = envelope.play (100, {})[0];
    CHECK_THAT (before.back(), WithinAbs (-1.0, 1.0e-6)); // at rest at the start

    const auto held = envelope.play (9600, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK_THAT (held[1200], WithinAbs (-0.5, 0.01));
    CHECK_THAT (held[9599], WithinAbs (0.0, 1.0e-6));

    // Let go: it plays the second half, then holds the end.
    const auto released = envelope.play (4800, { noteEvent (NoteEventType::noteOff, 0) })[0];
    CHECK_THAT (released[1200], WithinAbs (0.5, 0.01));
    CHECK_THAT (released[4799], WithinAbs (1.0, 1.0e-6));

    // A new note starts it again from the beginning.
    const auto again = envelope.play (10, { noteEvent (NoteEventType::noteOn, 0, 2) })[0];
    CHECK_THAT (again[0], WithinAbs (-1.0, 1.0e-3));
}

TEST_CASE ("the LFO's Delay and Fade bring it in after each note", "[modulation][lfo]")
{
    // A square at full level, delayed 10 ms and faded in over 20 ms after the note.
    const Curve square { { 0, 1.0, CurveShape::hold }, { modulationShapeTicks, 1.0 } };
    Rig lfo (nodetype::lfo, { { "delayMs", 10.0f }, { "fadeMs", 20.0f } }, square);

    // Before any note it plays at full depth.
    CHECK_THAT (lfo.play (10, {})[0][5], WithinAbs (1.0, 1.0e-6));

    const auto out = lfo.play (2400, { noteEvent (NoteEventType::noteOn, 0) })[0];
    CHECK (juce::exactlyEqual (out[400], 0.0f));
    CHECK_THAT (out[480 + 480], WithinAbs (0.5, 0.01));
    CHECK_THAT (out[2000], WithinAbs (1.0, 1.0e-6));

    // The next note starts the delay again; a tied one doesn't.
    auto tied = noteEvent (NoteEventType::noteOn, 0, 2);
    tied.onset = NoteOnset::tied;
    CHECK_THAT (lfo.play (10, { tied })[0][5], WithinAbs (1.0, 1.0e-6));
    CHECK (juce::exactlyEqual (lfo.play (10, { noteEvent (NoteEventType::noteOn, 0, 3) })[0][5], 0.0f));
}

TEST_CASE ("the Envelope Follower follows its input's level, or its key's", "[modulation][follower]")
{
    // A steady 0.5: attack 10 ms gets most of the way in 30 ms; +6 dB of gain makes it about 1.
    Rig follower (nodetype::envelopeFollower, { { "attackMs", 10.0f }, { "releaseMs", 100.0f } });
    const auto rising = follower.run (4800, { std::vector<float> (4800, 0.5f) });
    CHECK (rising[100] < 0.25f);
    CHECK_THAT (rising[4799], WithinAbs (0.5, 0.01));

    // Silence: it falls by its release, a third of the way in about 100 ms.
    const auto falling = follower.run (4800, { std::vector<float> (4800, 0.0f) });
    CHECK_THAT (falling[4799], WithinAbs (0.5 * std::exp (-1.0), 0.01));

    Rig gained (nodetype::envelopeFollower, { { "attackMs", 0.0f }, { "gainDb", 6.0f } });
    CHECK_THAT (gained.run (4, { { -0.5f } })[3], WithinAbs (0.5 * std::pow (10.0, 6.0 / 20.0), 1.0e-4));
    CHECK_THAT (gained.run (4, { { 0.9f } })[3], WithinAbs (1.0, 1.0e-6)); // clamped

    // A jump of the gain is a ramp.
    Rig steady (nodetype::envelopeFollower, { { "attackMs", 0.0f }, { "gainDb", -24.0f } });
    std::ignore = steady.run (4, { { 0.5f } });
    steady.set ("gainDb", 0.0f);
    const auto raised = steady.run (4800, { { 0.5f } });
    CHECK (largestStep (raised) < 0.001f);
    CHECK_THAT (raised.back(), WithinAbs (0.5, 1.0e-6));

    // A key send's signal on the second input is followed too.
    Rig keyed (nodetype::envelopeFollower, { { "attackMs", 0.0f } });
    CHECK_THAT (keyed.run (4, { {}, { 0.3f } })[3], WithinAbs (0.3, 1.0e-6));
}
