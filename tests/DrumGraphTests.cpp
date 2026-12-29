#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/DrumSynth.h"
#include "dawg/DrumVoices.h"
#include "dawg/ProjectFile.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

using namespace dawg;
using namespace dawg::test;

// Pads of a Drum Synth that play voice graphs of their own (docs/design/drum-synth.md, DR17-DR20).

namespace
{
[[nodiscard]] int at (double seconds)
{
    return static_cast<int> (seconds * sampleRate);
}

[[nodiscard]] double rms (const std::vector<float>& x, double from, double to)
{
    double sum = 0.0;
    const auto first = static_cast<size_t> (at (from));
    const auto last = std::min (static_cast<size_t> (at (to)), x.size());

    for (auto i = first; i < last; ++i)
        sum += static_cast<double> (x[i]) * static_cast<double> (x[i]);

    return std::sqrt (sum / static_cast<double> (std::max<size_t> (1, last - first)));
}

[[nodiscard]] double db (double gain)
{
    return 20.0 * std::log10 (std::max (gain, 1.0e-9));
}

struct Hit
{
    double beat = 0.0; // at 120 BPM, so half a second each
    int key = firstDrumKey;
    double velocity = 1.0;
    double beats = 0.25;
};

// A track that plays a Drum Synth.
struct Kit
{
    Kit()
    {
        auto setup = projectWithClip();
        trackId = setup.trackId;
        clipId = setup.clipId;
        project = apply (setup.project, "insertNode", { { "trackId", trackId }, { "type", nodetype::drumSynth } });

        for (const auto& node : project.tracks[0]->graph.nodes)
            if (node.type == nodetype::drumSynth)
                nodeId = node.id;

        REQUIRE (nodeId != 0);
    }

    void edit (const char* command, std::initializer_list<std::pair<const char*, juce::var>> args, ObjectId node = 0)
    {
        auto object = makeObject (args);
        object.getDynamicObject()->setProperty ("trackId", trackId);

        if (! object.hasProperty ("nodeId"))
            object.getDynamicObject()->setProperty ("nodeId", node != 0 ? node : nodeId);

        project = applyCommand (project, command, object);
    }

    void openAsGraph (int pad) { edit ("setDrumPad", { { "pad", pad }, { "model", "graph" } }); }

    void set (const juce::String& id, double value) { edit ("setNodeParam", { { "param", id }, { "value", value } }); }

    void play (std::initializer_list<Hit> hits)
    {
        juce::Array<juce::var> notes;

        for (const auto& hit : hits)
        {
            const auto start = static_cast<Ticks> (hit.beat * ticksPerBeat);
            const auto length = static_cast<Ticks> (hit.beats * ticksPerBeat);
            const auto pitch = static_cast<double> (hit.key);
            auto note = noteArgs (start, length, pitch);
            note.getDynamicObject()->setProperty ("velocity", hit.velocity);
            notes.add (note);
        }

        project = apply (project, "addNotes", { { "clipId", clipId }, { "notes", notes } });
    }

    [[nodiscard]] const Track& track() const { return *project.tracks[0]; }
    [[nodiscard]] const GraphNode& node() const { return *track().findNode (nodeId); }
    [[nodiscard]] const DrumPad& pad (int index) const { return node().drumPads[static_cast<size_t> (index)]; }
    [[nodiscard]] const GraphNode& voice (int index) const
    {
        const auto* found = drumPadVoice (node(), pad (index));
        REQUIRE (found != nullptr);
        return *found;
    }

    // The first node of a type in a pad's graph.
    [[nodiscard]] const GraphNode& inPad (int index, const char* type) const
    {
        const auto& nodes = voice (index).voiceGraph->nodes;
        const auto found = std::ranges::find (nodes, juce::String (type), &GraphNode::type);
        REQUIRE (found != nodes.end());
        return *found;
    }

    [[nodiscard]] std::vector<float> render (double seconds) const { return renderBoth (seconds).left(); }

    [[nodiscard]] StereoBuffer renderBoth (double seconds) const
    {
        GraphCompiler compiler;
        AudioEngine engine;
        engine.setEngine (compiler.compile (project, spec));
        engine.play();
        return test::render (engine, at (seconds));
    }

    Project project;
    ObjectId trackId = 0;
    ObjectId clipId = 0;
    ObjectId nodeId = 0;
};

// The first pad of the default kit that plays each model.
struct Example
{
    DrumModel model;
    int pad;
    double length; // seconds, most of its sound
};

constexpr std::array<Example, 7> examples { { { DrumModel::kick, 0, 0.4 },
                                              { DrumModel::rim, 1, 0.05 },
                                              { DrumModel::snare, 2, 0.15 },
                                              { DrumModel::clap, 3, 0.2 },
                                              { DrumModel::tom, 5, 0.35 },
                                              { DrumModel::hat, 10, 0.3 },
                                              { DrumModel::cymbal, 13, 1.5 } } };

// The level in third-of-a-decade bands from 40 Hz, in dB, of the first `seconds`.
[[nodiscard]] std::vector<double> bands (const std::vector<float>& x, double seconds)
{
    std::vector<double> levels;
    const auto count = std::min (static_cast<size_t> (at (seconds)), x.size());

    for (double centre = 60.0; centre < 16000.0; centre *= 2.0)
    {
        // Two passes of a band-pass an octave wide.
        const auto w = 2.0 * std::numbers::pi * centre / sampleRate;
        const auto alpha = std::sin (w) / (2.0 * 1.4142);
        const auto a0 = 1.0 + alpha;
        std::array<std::array<double, 2>, 2> state {};
        double sum = 0.0;

        for (size_t i = 0; i < count; ++i)
        {
            auto v = static_cast<double> (x[i]);

            for (auto& z : state)
            {
                const auto y = alpha / a0 * v + z[0];
                z[0] = 2.0 * std::cos (w) / a0 * y + z[1];
                z[1] = -alpha / a0 * v - (1.0 - alpha) / a0 * y;
                v = y;
            }

            sum += v * v;
        }

        levels.push_back (db (std::sqrt (sum / static_cast<double> (count))));
    }

    return levels;
}
} // namespace

TEST_CASE ("Drum graphs: a pad opened as a graph sounds as it did", "[drums][drumgraph]")
{
    for (const auto& example : examples)
    {
        DYNAMIC_SECTION (drumModelName (example.model))
        {
            Kit kit;
            REQUIRE (kit.pad (example.pad).model == example.model);

            // Several hits, as no two bursts of noise are the same, and soft ones, as a graph's cymbal doesn't build up.
            constexpr int hits = 4;
            const auto velocity = example.model == DrumModel::cymbal ? 0.4 : 1.0;
            const auto every = std::max (0.5, example.length);

            for (int hit = 0; hit < hits; ++hit)
                kit.play ({ { hit * every * 2.0, firstDrumKey + example.pad, velocity } });

            const auto levels = [&] (const std::vector<float>& played)
            {
                std::vector<double> sums;

                for (int hit = 0; hit < hits; ++hit)
                {
                    const auto from = played.begin() + at (hit * every);
                    const auto now = bands ({ from, from + at (example.length) }, example.length);
                    sums.resize (now.size());

                    for (size_t i = 0; i < now.size(); ++i)
                        sums[i] += std::pow (10.0, now[i] / 10.0) / hits;
                }

                for (auto& sum : sums)
                    sum = 10.0 * std::log10 (sum);

                return sums;
            };

            const auto before = kit.render (hits * every);
            kit.openAsGraph (example.pad);
            REQUIRE (kit.pad (example.pad).model == DrumModel::graph);
            const auto after = kit.render (hits * every);
            CHECK_THAT (db (rms (after, 0.0, hits * every)),
                        Catch::Matchers::WithinAbs (db (rms (before, 0.0, hits * every)),
                                                    example.model == DrumModel::cymbal ? 3.0 : 1.0));

            // Every band within 25 dB of the loudest.
            const auto was = levels (before);
            const auto is = levels (after);
            const auto loudest = *std::ranges::max_element (was);

            for (size_t i = 0; i < was.size(); ++i)
                if (was[i] > loudest - 25.0)
                {
                    INFO ("band " << i);
                    CHECK_THAT (is[i],
                                Catch::Matchers::WithinAbs (was[i], example.model == DrumModel::cymbal ? 6.0 : 4.0));
                }
        }
    }
}

TEST_CASE ("Drum graphs: they follow the pad's settings, and softer hits are softer", "[drums][drumgraph]")
{
    for (const auto velocity : { 1.0, 0.4 })
    {
        DYNAMIC_SECTION ("kick at velocity " << velocity)
        {
            Kit kit;
            kit.set ("p1.kick.pitch", 70.0);
            kit.set ("p1.kick.drive", 9.0);
            kit.set ("p1.decay", 180.0);
            kit.set ("p1.velocity", 60.0);
            kit.set ("p1.tune", 5.0);
            kit.play ({ { 0.0, firstDrumKey, velocity } });
            const auto before = kit.render (1.0);
            kit.openAsGraph (0);
            const auto after = kit.render (1.0);

            for (const auto from : { 0.02, 0.1, 0.3, 0.5 })
            {
                INFO ("from " << from << " s");
                CHECK_THAT (db (rms (after, from, from + 0.1)),
                            Catch::Matchers::WithinAbs (db (rms (before, from, from + 0.1)), 1.0));
            }
        }
    }
}

TEST_CASE ("Drum graphs: a pad's graph hears its own key only", "[drums][drumgraph]")
{
    Kit kit;
    kit.openAsGraph (0);

    // The other pads play nothing, so any sound is the graph's.
    for (int pad = 1; pad < drumPadCount; ++pad)
        kit.edit ("setDrumPad", { { "pad", pad }, { "model", "off" } });

    kit.play ({ { 0.0, firstDrumKey + 1 }, { 0.5, firstDrumKey - 1 }, { 1.0, firstDrumKey } });
    const auto played = kit.render (1.0);
    CHECK (rms (played, 0.0, 0.49) < 1.0e-6);
    CHECK (rms (played, 0.5, 0.6) > 0.05);
}

TEST_CASE ("Drum graphs: choke groups and Mono reach graphs and models alike", "[drums][drumgraph]")
{
    constexpr int openHat = 10;
    constexpr int closedHat = 6;

    for (const auto graph : { openHat, closedHat })
    {
        DYNAMIC_SECTION ("pad " << graph << " is a graph")
        {
            Kit kit;
            kit.set ("p11.decay", 1000.0);
            kit.set ("p7.level", -60.0); // so what is left after it is the open hat's
            kit.openAsGraph (graph);
            REQUIRE (kit.pad (openHat).chokeGroup == kit.pad (closedHat).chokeGroup);
            kit.play ({ { 0.0, firstDrumKey + openHat }, { 0.5, firstDrumKey + closedHat } });
            const auto played = kit.render (0.5);
            CHECK (rms (played, 0.2, 0.25) > 0.005);
            CHECK (rms (played, 0.27, 0.5) < 0.001);
        }
    }
}

TEST_CASE ("Drum graphs: Level, Pan, Tune and the output are the pad's", "[drums][drumgraph]")
{
    Kit kit;
    kit.openAsGraph (0);
    kit.play ({ { 0.0, firstDrumKey } });
    const auto before = kit.renderBoth (0.5);

    SECTION ("level and pan")
    {
        kit.set ("p1.level", -12.0);
        kit.set ("p1.pan", -100.0);
        const auto after = kit.renderBoth (0.5);
        CHECK_THAT (db (rms (after.left(), 0.05, 0.4)) - db (rms (before.left(), 0.05, 0.4)),
                    Catch::Matchers::WithinAbs (-12.0, 0.2));
        CHECK (rms (after.right(), 0.0, 0.5) < 1.0e-4);
    }

    SECTION ("tune")
    {
        const auto crossings = [] (const std::vector<float>& x)
        {
            auto count = 0;

            for (auto i = static_cast<size_t> (at (0.25)); i < static_cast<size_t> (at (0.45)); ++i)
                count += x[i - 1] < 0.0f && x[i] >= 0.0f ? 1 : 0;

            return count;
        };
        kit.set ("p1.tune", 12.0);
        CHECK (std::abs (crossings (kit.render (0.5)) - 2 * crossings (before.left())) <= 1);
    }

    SECTION ("an output nothing is wired to plays in Main")
    {
        kit.edit ("setDrumPad", { { "pad", 0 }, { "output", 5 } });
        CHECK_THAT (rms (kit.render (0.5), 0.0, 0.5),
                    Catch::Matchers::WithinRel (rms (before.left(), 0.0, 0.5), 1.0e-4));
    }

    SECTION ("a track of its own")
    {
        juce::Array<juce::var> pads { 0 };
        juce::Array<juce::var> outputs { makeObject ({ { "name", "Kick" }, { "pads", pads } }) };
        kit.edit ("splitInstrumentOutputs", { { "outputs", outputs } });
        REQUIRE (kit.pad (0).output > 1);
        REQUIRE (kit.project.tracks.size() > 1);
        CHECK (rms (kit.render (0.5), 0.0, 0.5) > 0.05);
    }

    SECTION ("a bypassed Drum Synth is silent")
    {
        kit.edit ("setNodeBypass", { { "bypassed", true } });
        CHECK (rms (kit.render (0.5), 0.0, 0.5) < 1.0e-6);
    }
}

TEST_CASE ("Drum graphs: a one-shot rings on after a short note, and its voice ends", "[drums][drumgraph][voice]")
{
    Kit kit;
    kit.openAsGraph (0);
    kit.play ({ { 0.0, firstDrumKey, 1.0, 0.02 } });
    const auto shortNote = kit.render (0.5);
    Kit held;
    held.openAsGraph (0);
    held.play ({ { 0.0, firstDrumKey, 1.0, 2.0 } });
    const auto longNote = held.render (0.5);
    CHECK_THAT (rms (shortNote, 0.05, 0.4), Catch::Matchers::WithinRel (rms (longNote, 0.05, 0.4), 1.0e-3));

    GraphCompiler compiler;
    AudioEngine engine;
    engine.setEngine (compiler.compile (held.project, spec));
    engine.play();
    const auto voices = [&]
    {
        const auto* node = compiler.findInstance (held.trackId, held.voice (0).id);
        REQUIRE (node != nullptr);
        return static_cast<int> (node->meters()["voices"]);
    };
    std::ignore = test::render (engine, at (0.2));
    CHECK (voices() == 1);
    std::ignore = test::render (engine, at (1.6));
    CHECK (voices() == 0);
}

TEST_CASE ("Drum graphs: a pad keeps its graph while it plays a model", "[drums][drumgraph][commands]")
{
    Kit kit;
    kit.openAsGraph (0);
    const auto voice = kit.pad (0).voice;
    CHECK (kit.voice (0).type == nodetype::voiceInstrument);
    CHECK (kit.voice (0).params.at ("oneShot") == 1.0);

    kit.edit ("setDrumPad", { { "pad", 0 }, { "model", "kick" } });
    CHECK (kit.pad (0).voice == voice);
    kit.openAsGraph (0);
    CHECK (kit.pad (0).voice == voice);

    // Made again only when asked to.
    kit.edit ("setDrumPad", { { "pad", 0 }, { "model", "snare" } });
    kit.edit ("setDrumPad", { { "pad", 0 }, { "newGraph", true } });
    CHECK (kit.pad (0).model == DrumModel::graph);
    CHECK (kit.pad (0).voice != voice);
    CHECK (kit.track().findNode (voice) == nullptr);
    CHECK (kit.node().component->graph.nodes.size() == 1);
}

TEST_CASE ("Drum graphs: a node inside is edited as in any voice graph", "[drums][drumgraph][commands]")
{
    Kit kit;
    kit.openAsGraph (0);
    const auto oscillator = kit.inPad (0, nodetype::oscillator).id;
    kit.edit ("setNodeParam", { { "param", "position" }, { "value", 100.0 } }, oscillator);
    CHECK (kit.inPad (0, nodetype::oscillator).params.at ("position") == 100.0);

    kit.edit ("addNode",
              { { "type", nodetype::utility }, { "voiceNodeId", kit.pad (0).voice }, { "x", 0 }, { "y", 0 } });
    std::ignore = kit.inPad (0, nodetype::utility);

    // What holds the graphs isn't one to edit.
    CHECK_THROWS_AS (kit.edit ("insertNode", { { "type", nodetype::utility }, { "voiceNodeId", kit.nodeId } }),
                     CommandError);
    CHECK_THROWS_AS (kit.edit ("removeNode", {}, kit.pad (0).voice), CommandError);
}

TEST_CASE ("Drum graphs: copying a pad copies its graph", "[drums][drumgraph][commands]")
{
    Kit kit;
    kit.openAsGraph (0);
    kit.edit ("copyDrumPad", { { "from", 0 }, { "to", 4 } });
    CHECK (kit.pad (4).model == DrumModel::graph);
    CHECK (kit.pad (4).voice != kit.pad (0).voice);
    CHECK (kit.voice (4).voiceGraph->nodes.size() == kit.voice (0).voiceGraph->nodes.size());

    // Onto itself, nothing.
    const auto before = kit.pad (0).voice;
    kit.edit ("copyDrumPad", { { "from", 0 }, { "to", 0 } });
    CHECK (kit.pad (0).voice == before);
    CHECK (kit.track().findNode (before) != nullptr);

    // A pad without one takes the copy's away.
    kit.edit ("copyDrumPad", { { "from", 2 }, { "to", 4 } });
    CHECK (kit.pad (4).voice == 0);
    CHECK (kit.node().component->graph.nodes.size() == 1);
}

TEST_CASE ("Drum graphs: projects and pasted kits keep them", "[drums][drumgraph][project]")
{
    Kit kit;
    kit.openAsGraph (0);
    kit.openAsGraph (2);
    kit.play ({ { 0.0, firstDrumKey }, { 0.5, firstDrumKey + 2 } });
    const auto before = kit.render (0.6);

    SECTION ("in the file")
    {
        std::map<juce::String, std::shared_ptr<const juce::MemoryBlock>> states;
        const auto json = projectfile::toVar (kit.project, {}, states);
        kit.project = projectfile::fromVar (json, [] (const juce::String&)
                                            { return std::shared_ptr<const juce::MemoryBlock> {}; })
                          .project;
        CHECK (kit.render (0.6) == before);
    }

    SECTION ("pasted")
    {
        const auto was = kit.nodeId;
        const auto model = toVar (kit.track())["graph"]["nodes"][juce::Identifier (juce::String (kit.nodeId))];
        juce::Array<juce::var> nodes { makeObject ({ { "type", nodetype::drumSynth },
                                                     { "params", model["params"] },
                                                     { "pads", model["pads"] },
                                                     { "padVoices", model["padVoices"] },
                                                     { "x", 0 },
                                                     { "y", 0 } }) };
        kit.project = apply (kit.project, "addNodes", { { "trackId", kit.trackId }, { "nodes", nodes } });

        for (const auto& node : kit.track().graph.nodes)
            if (node.type == nodetype::drumSynth && node.id != was)
                kit.nodeId = node.id;

        REQUIRE (kit.nodeId != was);
        CHECK (kit.voice (0).id != kit.track().findNode (was)->drumPads[0].voice);
        CHECK (kit.voice (2).voiceGraph->nodes.size() > 5);
    }

    SECTION ("onto another pad, from a saved kit")
    {
        const auto model = toVar (kit.track())["graph"]["nodes"][juce::Identifier (juce::String (kit.nodeId))];
        const auto id = juce::String (kit.pad (0).voice);
        const auto graph = makeObject ({ { "nodes", makeObject ({}) }, { "connections", makeObject ({}) } });
        graph["nodes"].getDynamicObject()->setProperty (juce::Identifier (id),
                                                        model["padVoices"]["nodes"][juce::Identifier (id)]);
        kit.edit ("setDrumPad", { { "pad", 5 }, { "model", "graph" }, { "graph", graph } });
        CHECK (kit.pad (5).model == DrumModel::graph);
        CHECK (kit.voice (5).voiceGraph->nodes.size() == kit.voice (0).voiceGraph->nodes.size());
    }
}

TEST_CASE ("Drum graphs: randomising leaves them alone", "[drums][drumgraph][commands]")
{
    Kit kit;
    kit.openAsGraph (0);
    const auto before = kit.node().params;
    kit.edit ("randomiseDrumPads",
              { { "mode", "randomise" }, { "seed", 3 }, { "pads", juce::Array<juce::var> { 0 } } });
    CHECK (kit.node().params == before);
}

TEST_CASE ("Drum graphs: they play without allocating", "[drums][drumgraph][realtime]")
{
    if constexpr (! allocationGuardEnabled)
        SKIP ("Allocation guard is compiled out in this configuration");

    Kit kit;

    // Models and graphs, more hits than a pad has voices, and choke groups between the two.
    for (int pad = 0; pad < drumPadCount; ++pad)
    {
        if (pad != 6)
            kit.openAsGraph (pad);

        for (int hit = 0; hit < 6; ++hit)
            kit.play ({ { 0.25 + hit * 0.25 + pad * 0.02, firstDrumKey + pad } });
    }

    GraphCompiler compiler;
    AudioEngine engine;
    engine.setEngine (compiler.compile (kit.project, spec));
    engine.play();
    StereoBuffer buffer (blockSize);
    std::ignore = test::render (engine, blockSize); // lazy setup may allocate
    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation guard;

        for (int block = 0; block < at (2.0) / blockSize; ++block)
            engine.renderOffline (buffer.channels(), 2, blockSize, sampleRate);
    }

    CHECK (allocationViolationCount() == before);
}
