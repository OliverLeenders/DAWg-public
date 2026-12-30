#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

// Steps, the modulation source of up to sixteen steps (docs/design/sound-nodes.md, ND17).

namespace
{
constexpr double beatSamples = 24000.0; // at the tests' 120 bpm
constexpr int stepSamples = 6000;       // a sixteenth note
constexpr auto stepSize = static_cast<size_t> (stepSamples);

// A Steps run directly, block after block.
struct Rig
{
    explicit Rig (const std::vector<std::pair<std::string, float>>& settings = {})
        : node (NodeRegistry::builtin().create (nodetype::steps))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ sampleRate, 48000 });

        for (const auto& [id, value] : settings)
            set (id, value);
    }

    void set (const std::string& id, float value) const { node->params().set (indexOf (id), value); }

    [[nodiscard]] size_t indexOf (const std::string& id) const
    {
        const auto index = node->descriptor().indexOfParam (id.c_str());
        INFO (id);
        REQUIRE (index >= 0);
        return static_cast<size_t> (index);
    }

    // Runs a block from where the last one ended.
    std::vector<float> run (int numSamples, const std::vector<NoteEvent>& noteEvents = {},
                            const std::vector<float>* triggerInput = nullptr,
                            std::span<const ModulatedParam> modulated = {})
    {
        StereoBuffer out (numSamples);
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        const auto* trigger = triggerInput != nullptr ? triggerInput->data() : nullptr;
        const std::array<AudioInput, 2> inputs { AudioInput { nullptr, nullptr }, AudioInput { trigger, trigger } };
        EventBuffer events;

        for (const auto& event : noteEvents)
            REQUIRE (events.add (event));

        Transport transport;
        transport.playing = playing;
        transport.timeMap = TimeMap (constantTempo(), sampleRate);
        transport.startTick = tick;

        if (playing)
            tick += static_cast<double> (numSamples) * ticksPerBeat / beatSamples;

        transport.endTick = tick;
        ProcessContext context;
        context.numSamples = numSamples;
        context.audioInputs = inputs;
        context.audioOutputs = outputs;
        context.eventsIn = &events;
        context.transport = &transport;
        context.modulatedParams = modulated;
        const auto before = allocationViolationCount();

        {
            const ScopedNoAllocation guard;
            node->process (context);
        }

        CHECK (allocationViolationCount() == before);
        return out.left();
    }

    std::unique_ptr<Node> node;
    double tick = 0.0;
    bool playing = true;
};

[[nodiscard]] NoteEvent noteOn (int at, NoteOnset onset = NoteOnset::normal)
{
    NoteEvent event { at, NoteEventType::noteOn, static_cast<ObjectId> (at + 1), nullptr };
    event.onset = onset;
    return event;
}

// Four steps of 10, 20, 30 and 40 %.
[[nodiscard]] Rig fourSteps (const std::vector<std::pair<std::string, float>>& more = {})
{
    Rig rig {
        { { "steps", 4.0f }, { "value1", 10.0f }, { "value2", 20.0f }, { "value3", 30.0f }, { "value4", 40.0f } }
    };

    for (const auto& [id, value] : more)
        rig.set (id, value);

    return rig;
}

// What a signal is in the middle of each of its first steps.
[[nodiscard]] std::vector<int> middles (const std::vector<float>& signal, size_t count, size_t length = stepSamples)
{
    std::vector<int> result;
    result.reserve (count);

    for (size_t i = 0; i < count; ++i)
        result.push_back (static_cast<int> (std::lround (signal.at (i * length + length / 2) * 100.0f)));

    return result;
}
} // namespace

TEST_CASE ("Steps plays its values in turn, from the note and round again", "[modulation][steps][realtime]")
{
    auto rig = fourSteps();
    const auto played = rig.run (6 * stepSamples, { noteOn (0) });
    CHECK (middles (played, 6) == std::vector { 10, 20, 30, 40, 10, 20 });

    // A step without a glide begins at once, on its sample.
    CHECK_THAT (played[stepSamples - 2], WithinAbs (0.1, 1.0e-6));
    CHECK_THAT (played[stepSamples + 1], WithinAbs (0.2, 1.0e-6));

    // The next note begins again; a tied one, as Legato's, goes on.
    rig.run (stepSamples);
    CHECK (middles (rig.run (2 * stepSamples, { noteOn (0) }), 2) == std::vector { 10, 20 });
    CHECK (middles (rig.run (2 * stepSamples, { noteOn (0, NoteOnset::tied) }), 2) == std::vector { 30, 40 });
}

TEST_CASE ("Steps gives each step its own length", "[modulation][steps]")
{
    auto rig = fourSteps ({ { "length1", 3.0f }, { "length3", 2.0f } });
    CHECK (middles (rig.run (9 * stepSamples, { noteOn (0) }), 9)
           == std::vector { 10, 10, 10, 20, 30, 30, 40, 10, 10 });
}

TEST_CASE ("Steps glides into a step from the one before, for a share of its length", "[modulation][steps]")
{
    auto rig = fourSteps ({ { "glide1", 100.0f }, { "glide2", 50.0f }, { "length3", 2.0f }, { "glide3", 100.0f } });
    const auto played = rig.run (6 * stepSamples, { noteOn (0) });
    const auto at = [&played] (double step) { return played.at (static_cast<size_t> (step * stepSamples)); };
    CHECK_THAT (at (0.0), WithinAbs (0.1, 1.0e-6)); // nothing before the first to glide from
    CHECK_THAT (at (0.9), WithinAbs (0.1, 1.0e-6));
    CHECK_THAT (at (1.25), WithinAbs (0.15, 1.0e-4));
    CHECK_THAT (at (1.75), WithinAbs (0.2, 1.0e-6));
    CHECK_THAT (at (3.0), WithinAbs (0.25, 1.0e-4)); // half of the third's two
    CHECK_THAT (at (5.5), WithinAbs (0.25, 1.0e-4)); // the second time round, from the last
}

TEST_CASE ("Steps runs with the song when no note starts it", "[modulation][steps]")
{
    auto rig = fourSteps ({ { "retrigger", 0.0f }, { "glide1", 100.0f }, { "mode", 1.0f } });
    rig.tick = 2.5 * ticksPerBeat / 4.0; // in the third step
    const auto played = rig.run (3 * stepSamples, { noteOn (100) });
    CHECK_THAT (played.front(), WithinAbs (0.3, 1.0e-6));
    CHECK_THAT (played[stepSamples], WithinAbs (0.4, 1.0e-6));
    // On the song's time the first step has one before it, and the sequence goes round although Mode is Once.
    CHECK_THAT (played[2 * stepSize], WithinAbs (0.25, 1.0e-4));

    // Its place is the song's, so it may miss blocks nobody hears; one a note started may not.
    CHECK (rig.node->canPause());
    rig.set ("retrigger", 1.0f);
    CHECK_FALSE (rig.node->canPause());
}

TEST_CASE ("Steps plays at the song's tempo while the song is stopped", "[modulation][steps]")
{
    const auto retrigger = GENERATE (0.0f, 1.0f);
    auto rig = fourSteps ({ { "retrigger", retrigger } });
    rig.playing = false;
    CHECK (middles (rig.run (5 * stepSamples, { noteOn (0) }), 5) == std::vector { 10, 20, 30, 40, 10 });
}

TEST_CASE ("Steps runs free in milliseconds", "[modulation][steps]")
{
    auto rig = fourSteps ({ { "sync", 0.0f }, { "rateMs", 10.0f } });
    CHECK (middles (rig.run (5 * 480, { noteOn (0) }), 5, 480) == std::vector { 10, 20, 30, 40, 10 });
}

TEST_CASE ("Steps played once stays on its last step", "[modulation][steps]")
{
    auto rig = fourSteps ({ { "mode", 1.0f }, { "length4", 2.0f }, { "glide4", 100.0f } });
    const auto played = rig.run (8 * stepSamples, { noteOn (0) });
    CHECK (middles (played, 3) == std::vector { 10, 20, 30 });
    CHECK_THAT (played[4 * stepSize], WithinAbs (0.35, 1.0e-4));
    CHECK_THAT (played[5 * stepSize + 1], WithinAbs (0.4, 1.0e-4));
    CHECK_THAT (played.back(), WithinAbs (0.4, 1.0e-6));
}

TEST_CASE ("Steps starts on an audio trigger", "[modulation][steps]")
{
    auto rig = fourSteps();
    rig.run (stepSamples * 5 / 2);
    std::vector<float> trigger (static_cast<size_t> (2 * stepSamples), 0.0f);
    std::fill (trigger.begin() + 1000, trigger.begin() + 3000, -0.5f);
    const auto played = rig.run (2 * stepSamples, {}, &trigger);
    CHECK_THAT (played[999], WithinAbs (0.3, 1.0e-6));
    CHECK_THAT (played[1000], WithinAbs (0.1, 1.0e-6));
    CHECK_THAT (played[1010 + stepSamples], WithinAbs (0.2, 1.0e-6));
}

TEST_CASE ("Steps takes modulation of its values and its step length", "[modulation][steps][realtime]")
{
    auto rig = fourSteps();
    const std::vector<float> value (static_cast<size_t> (4 * stepSamples), -70.0f);
    std::vector<float> note (value.size(),
                             7.0f); // 1/16, and from half of the second step 1/32, three of the list's back
    std::fill (note.begin() + stepSamples * 3 / 2, note.end(), 4.0f);
    const std::array modulated { ModulatedParam { rig.indexOf ("value2"), value.data() },
                                 ModulatedParam { rig.indexOf ("cycle"), note.data() } };
    const auto played = rig.run (4 * stepSamples, { noteOn (0) }, nullptr, modulated);
    CHECK_THAT (played[stepSamples + 10], WithinAbs (-0.7, 1.0e-6));
    // Six halves of a sixteenth are over by the third: the sequence is where steps of 1/32 would have put it.
    CHECK (middles ({ played.begin() + std::ptrdiff_t { 3 } * stepSamples, played.end() }, 2, stepSamples / 2)
           == std::vector { 30, 40 });
}

TEST_CASE ("Steps plays the same in blocks of any size", "[modulation][steps]")
{
    const std::vector<std::pair<std::string, float>> settings {
        { "glide2", 70.0f }, { "length2", 3.0f }, { "glide4", 100.0f }, { "cycle", 5.0f }
    };
    const auto free = GENERATE (false, true);
    const auto make = [&]
    {
        auto rig = fourSteps (settings);
        rig.set ("sync", free ? 0.0f : 1.0f);
        return rig;
    };
    constexpr int length = 40000;
    auto whole = make();
    const auto expected = whole.run (length, { noteOn (0) });
    auto pieces = make();
    std::vector<float> played;

    for (int block = 1; static_cast<int> (played.size()) < length; block = block * 7 % 613)
    {
        const auto count = std::min (block, length - static_cast<int> (played.size()));
        const auto part = pieces.run (count, played.empty() ? std::vector { noteOn (0) } : std::vector<NoteEvent> {});
        played.insert (played.end(), part.begin(), part.end());
    }

    // A boundary may fall to either side of a sample that lies on it.
    int apart = 0;

    for (size_t i = 0; i < expected.size(); ++i)
        apart += std::abs (expected[i] - played[i]) > 1.0e-4f ? 1 : 0;

    CHECK (apart < 20);
}

TEST_CASE ("Steps plays the same with a cable that doesn't move as without one", "[modulation][steps]")
{
    // A modulated Steps is worked out sample by sample, a still one from corner to corner.
    const auto sync = GENERATE (0.0f, 1.0f);
    const auto once = GENERATE (0.0f, 1.0f);
    const std::vector<std::pair<std::string, float>> settings { { "glide1", 40.0f },   { "glide2", 70.0f },
                                                                { "length2", 3.0f },   { "glide4", 100.0f },
                                                                { "value3", -100.0f }, { "rateMs", 33.0f },
                                                                { "sync", sync },      { "mode", once } };
    constexpr int length = 48000;
    auto still = fourSteps (settings);
    auto moving = fourSteps (settings);
    const std::vector<float> value (static_cast<size_t> (length), 20.0f);
    const std::array modulated { ModulatedParam { moving.indexOf ("value2"), value.data() } };
    const std::vector<NoteEvent> notes { noteOn (0), noteOn (17001), noteOn (30000, NoteOnset::tied) };
    const auto a = still.run (length, notes);
    const auto b = moving.run (length, notes, nullptr, modulated);
    int apart = 0;

    for (size_t i = 0; i < a.size(); ++i)
        apart += std::abs (a[i] - b[i]) > 1.0e-4f ? 1 : 0;

    CHECK (apart < 20); // a corner may fall to either side of a sample that lies on it
}

TEST_CASE ("Steps begins afresh after a reset, and is silent bypassed", "[modulation][steps]")
{
    auto rig = fourSteps();
    rig.run (stepSamples * 5 / 2, { noteOn (0) });
    (*rig.node).reset();
    CHECK_THAT (rig.run (10).front(), WithinAbs (0.1, 1.0e-6));

    GraphNode model;
    model.type = nodetype::steps;
    model.bypassed = true;
    rig.node->configure (model);
    CHECK (std::ranges::all_of (rig.run (100, { noteOn (0) }), [] (float v) { return juce::exactlyEqual (v, 0.0f); }));
}

TEST_CASE ("Steps has a value, a length and a glide for each of sixteen steps", "[modulation][steps]")
{
    const auto& descriptor = NodeRegistry::builtin().create (nodetype::steps)->descriptor();
    CHECK (nodetype::isModulationSource (nodetype::steps));

    for (int step = 1; step <= 16; ++step)
    {
        const auto number = juce::String (step);
        const auto value = descriptor.indexOfParam ("value" + number);
        const auto length = descriptor.indexOfParam ("length" + number);
        const auto glide = descriptor.indexOfParam ("glide" + number);
        REQUIRE (value >= 0);
        REQUIRE (length >= 0);
        REQUIRE (glide >= 0);
        CHECK (juce::String (descriptor.params[static_cast<size_t> (value)].name) == "Step " + number);
        CHECK (juce::String (descriptor.params[static_cast<size_t> (glide)].name) == "Step " + number + " glide");
        CHECK_FALSE (descriptor.params[static_cast<size_t> (length)].modulatable);
    }

    // All sixteen play.
    Rig rig { { { "steps", 16.0f }, { "value16", -100.0f } } };
    CHECK_THAT (rig.run (16 * stepSamples, { noteOn (0) }).back(), WithinAbs (-1.0, 1.0e-6));
}
