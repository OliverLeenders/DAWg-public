#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/AudioSource.h"
#include "dawg/FaustNode.h"
#include "dawg/GraphCompiler.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <optional>
#include <utility>

// The voice compiler and runtime (docs/design/phase12-voice-scope.md, V8 to V12).

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
[[nodiscard]] juce::var list (std::initializer_list<juce::var> items)
{
    juce::Array<juce::var> result;

    for (const auto& item : items)
        result.add (item);

    return result;
}

[[nodiscard]] const GraphNode& nodeOfType (const TrackGraph& graph, const char* type)
{
    const auto it = std::ranges::find_if (graph.nodes, [type] (const GraphNode& n) { return n.type == type; });
    REQUIRE (it != graph.nodes.end());
    return *it;
}

constexpr auto samplesPerBeat = 24000; // 120 bpm at 48 kHz

// A track whose MPE Synth was converted to a Voice Instrument with the default voice graph, its oscillator a sine.
struct VoiceRig
{
    explicit VoiceRig (std::initializer_list<juce::var> notes)
    {
        auto setup = projectWithClip();
        trackId = setup.trackId;
        clipId = setup.clipId;
        project = setup.project;

        if (notes.size() > 0)
            project = apply (project, "addNotes", { { "clipId", clipId }, { "notes", list (notes) } });

        voiceId = nodeOfType (project.tracks[0]->graph, nodetype::mpeSynth).id;
        project = apply (project, "convertToVoiceGraph", { { "trackId", trackId }, { "nodeId", voiceId } });
        oscillatorId = nodeOfType (voice(), nodetype::oscillator).id;
        edit ("setNodeParam", { { "nodeId", oscillatorId }, { "param", "position" }, { "value", 0.0 } });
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

    void start()
    {
        engine.setEngine (compiler.compile (project, spec));
        engine.play();
    }

    // Sets a parameter of the Voice Instrument itself (docs/design/voice-instrument-roadmap.md, A6).
    void setInstrument (const char* param, double value)
    {
        project = apply (project, "setNodeParam",
                         { { "trackId", trackId }, { "nodeId", voiceId }, { "param", param }, { "value", value } });
    }

    [[nodiscard]] int activeVoices() const
    {
        const auto* node = compiler.findInstance (trackId, voiceId);
        REQUIRE (node != nullptr);
        return static_cast<int> (node->meters()["voices"]);
    }

    Project project;
    ObjectId trackId = 0;
    ObjectId clipId = 0;
    ObjectId voiceId = 0;
    ObjectId oscillatorId = 0;
    GraphCompiler compiler;
    AudioEngine engine;
};

[[nodiscard]] std::vector<float> renderNotes (std::initializer_list<juce::var> notes, int numSamples)
{
    VoiceRig rig (notes);
    rig.start();
    return render (rig.engine, numSamples).left();
}

[[nodiscard]] float largestStep (const std::vector<float>& samples, size_t from, size_t to)
{
    float largest = 0.0f;

    for (auto i = std::max<size_t> (from, 1); i < to; ++i)
        largest = std::max (largest, std::abs (samples[i] - samples[i - 1]));

    return largest;
}

// The frequency in [from, to), from its zero crossings.
[[nodiscard]] double frequencyIn (const std::vector<float>& samples, size_t from, size_t to)
{
    return static_cast<double> (zeroCrossings (samples, from, to)) / 2.0 * 48000.0 / static_cast<double> (to - from);
}

[[nodiscard]] float peak (const std::vector<float>& samples, size_t from, size_t to)
{
    float result = 0.0f;

    for (auto i = from; i < to; ++i)
        result = std::max (result, std::abs (samples[i]));

    return result;
}
} // namespace

TEST_CASE ("a Voice Instrument plays its voice graph at the note's pitch", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    rig.start();
    const auto output = render (rig.engine, 48000).left();

    // Half a second of A4, after the attack.
    const auto crossings = zeroCrossings (output, 2048, 2048 + 24000);
    CHECK_THAT (static_cast<double> (crossings) / 2.0 / 0.5, WithinAbs (440.0, 3.0));
    CHECK (rig.activeVoices() == 1);
}

TEST_CASE ("a bypassed Voice Instrument is silent", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    rig.project = apply (rig.project, "setNodeBypass",
                         { { "trackId", rig.trackId }, { "nodeId", rig.voiceId }, { "bypassed", true } });
    rig.start();
    const auto output = render (rig.engine, 12000).left();
    CHECK (peak (output, 0, output.size()) == 0.0f);
}

TEST_CASE ("each note plays in its own voice, with its own envelope and pitch", "[voice][engine]")
{
    // Two notes that overlap, starting at different times, at different pitches. Voices share nothing, so together
    // they play exactly what each plays alone.
    const auto first = noteArgs (0, 2 * ticksPerBeat, 60);
    const auto second = noteArgs (ticksPerBeat / 2, 2 * ticksPerBeat, 67);
    constexpr auto length = 4 * samplesPerBeat;

    const auto alone = renderNotes ({ first }, length);
    const auto other = renderNotes ({ second }, length);
    const auto both = renderNotes ({ first, second }, length);

    float difference = 0.0f;

    for (size_t i = 0; i < both.size(); ++i)
        difference = std::max (difference, std::abs (both[i] - (alone[i] + other[i])));

    CHECK (difference < 1.0e-5f);
    CHECK (peak (other, 0, samplesPerBeat / 2) == 0.0f); // the second note starts on its own sample
    CHECK (peak (other, samplesPerBeat / 2, samplesPerBeat / 2 + 1000) > 0.01f);
}

TEST_CASE ("a released voice ends once its release tail is silent", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, ticksPerBeat, 60) });
    rig.start();

    std::ignore = render (rig.engine, samplesPerBeat / 2);
    CHECK (rig.activeVoices() == 1);

    // The note ends after one beat; the release takes 200 ms, then 50 ms of silence end the voice.
    const auto tail = render (rig.engine, samplesPerBeat + 24000).left();
    CHECK (peak (tail, tail.size() - 4800, tail.size()) == 0.0f);
    CHECK (rig.activeVoices() == 0);
}

TEST_CASE ("a seventeenth note steals the oldest voice after a 5 ms fade", "[voice][engine]")
{
    // Sixteen held notes, one every 1/16 beat, then a seventeenth: it takes the first note's voice.
    std::vector<juce::var> held;
    held.reserve (16);

    for (int i = 0; i < 16; ++i)
        held.push_back (noteArgs (i * ticksPerBeat / 16, 8 * ticksPerBeat, 48 + i));

    const auto stealAt = 2 * ticksPerBeat;
    const auto stealSample = size_t { 2 } * samplesPerBeat;
    const auto stealing = noteArgs (stealAt, 2 * ticksPerBeat, 84);

    VoiceRig without ({});
    VoiceRig with ({});

    for (const auto& note : held)
    {
        without.project =
            apply (without.project, "addNotes", { { "clipId", without.clipId }, { "notes", list ({ note }) } });
        with.project = apply (with.project, "addNotes", { { "clipId", with.clipId }, { "notes", list ({ note }) } });
    }

    with.project = apply (with.project, "addNotes", { { "clipId", with.clipId }, { "notes", list ({ stealing }) } });
    without.start();
    with.start();

    constexpr auto length = 3 * samplesPerBeat;
    const auto a = render (without.engine, length).left();
    const auto b = render (with.engine, length).left();
    CHECK (with.activeVoices() == 16);

    // The change: the first note fades out over 5 ms (240 samples) from the note-on, then the new note starts.
    std::vector<float> change (a.size());

    for (size_t i = 0; i < a.size(); ++i)
        change[i] = b[i] - a[i];

    CHECK (peak (change, 0, stealSample) == 0.0f);
    CHECK (peak (change, stealSample, stealSample + 240) > 0.01f);            // the fade
    CHECK (largestStep (change, stealSample - 1, stealSample + 240) < 0.01f); // no click
    CHECK (peak (b, stealSample + 240, stealSample + 2000) > 0.0f);
}

TEST_CASE ("the sustain pedal holds released voices", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, ticksPerBeat / 2, 60) });
    rig.start();

    LiveInput pedal;
    pedal.trackId = rig.trackId;
    pedal.type = NoteEventType::sustain;
    pedal.value = 1.0f;
    REQUIRE (rig.engine.sendLiveInput (pedal));

    // The note ends after half a beat, but the pedal is down: its envelope sustains.
    const auto held = render (rig.engine, 2 * samplesPerBeat).left();
    CHECK (peak (held, held.size() - 4800, held.size()) > 0.01f);
    CHECK (rig.activeVoices() == 1);

    pedal.value = 0.0f;
    REQUIRE (rig.engine.sendLiveInput (pedal));
    const auto released = render (rig.engine, samplesPerBeat).left();
    CHECK (peak (released, released.size() - 4800, released.size()) == 0.0f);
    CHECK (rig.activeVoices() == 0);
}

TEST_CASE ("a seek chokes the voices without a click", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, 8 * ticksPerBeat, 60) });
    rig.start();

    std::ignore = render (rig.engine, samplesPerBeat);
    rig.engine.seek (12.0); // past the clip
    const auto after = render (rig.engine, 4800).left();

    CHECK (largestStep (after, 0, after.size()) < 0.02f);
    CHECK (peak (after, 480, after.size()) == 0.0f);
    CHECK (rig.activeVoices() == 0);
}

TEST_CASE ("a structural edit to the voice graph keeps the sounding voices", "[voice][engine]")
{
    // Adding an unconnected LFO to the voice graph recompiles it; the note plays on as if nothing happened.
    const auto note = noteArgs (0, 4 * ticksPerBeat, 60);
    const auto reference = renderNotes ({ note }, 2 * samplesPerBeat);

    VoiceRig rig ({ note });
    rig.start();
    auto output = render (rig.engine, samplesPerBeat).left();

    rig.edit ("addNode", { { "type", nodetype::lfo } });
    const auto engine = rig.compiler.update (rig.project, spec);
    REQUIRE (engine != nullptr);
    rig.engine.setEngine (engine);
    const auto rest = render (rig.engine, samplesPerBeat).left();
    output.insert (output.end(), rest.begin(), rest.end());

    float difference = 0.0f;

    for (size_t i = 0; i < output.size(); ++i)
        difference = std::max (difference, std::abs (output[i] - reference[i]));

    CHECK (difference < 1.0e-6f);
    CHECK (rig.activeVoices() == 1);
}

TEST_CASE ("parameter edits reach every voice slot", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 60) });
    rig.start();
    rig.edit ("setNodeParam", { { "nodeId", rig.oscillatorId }, { "param", "coarse" }, { "value", 12.0 } });
    REQUIRE (rig.compiler.update (rig.project, spec) == nullptr); // in place

    for (int voice = 0; std::cmp_less (voice, VoiceAllocator::numVoices); ++voice)
    {
        const auto* instance = rig.compiler.findVoiceInstance (rig.trackId, rig.oscillatorId, voice);
        REQUIRE (instance != nullptr);
        const auto coarse = instance->descriptor().indexOfParam ("coarse");
        CHECK (instance->params().get (static_cast<size_t> (coarse)) == 12.0f);
    }
}

TEST_CASE ("a voice starts on its note's sample", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (ticksPerBeat, ticksPerBeat, 60) });
    rig.start();
    const auto output = render (rig.engine, 2 * samplesPerBeat).left();
    CHECK (firstAudible (output) >= samplesPerBeat);
    CHECK (firstAudible (output) <= samplesPerBeat + 2); // a sine starts at 0, and so does the envelope
}

TEST_CASE ("voices render without allocating", "[voice][engine][realtime]")
{
    if constexpr (! allocationGuardEnabled)
        SKIP ("Allocation guard is compiled out in this configuration");

    std::vector<juce::var> notes;
    notes.reserve (20);

    for (int i = 0; i < 20; ++i)
        notes.push_back (noteArgs (i * ticksPerBeat / 8, ticksPerBeat, 48 + i));

    VoiceRig rig ({});

    for (const auto& note : notes)
        rig.project = apply (rig.project, "addNotes", { { "clipId", rig.clipId }, { "notes", list ({ note }) } });

    rig.start();
    StereoBuffer buffer (blockSize);
    std::ignore = render (rig.engine, blockSize); // first block outside the guard: lazy setup may allocate

    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation guard;

        for (int block = 0; block < 4 * samplesPerBeat / blockSize; ++block)
            rig.engine.renderOffline (buffer.channels(), 2, blockSize, sampleRate);
    }

    CHECK (allocationViolationCount() == before);
}

TEST_CASE ("starting in the middle of a note chases it into a voice", "[voice][engine]")
{
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    rig.engine.setEngine (rig.compiler.compile (rig.project, spec));
    rig.engine.seek (1.0);
    rig.engine.play();
    const auto output = render (rig.engine, samplesPerBeat).left();

    CHECK (firstAudible (output) <= 2);
    const auto crossings = zeroCrossings (output, 2048, 2048 + 12000);
    CHECK_THAT (static_cast<double> (crossings) / 2.0 / 0.25, WithinAbs (440.0, 6.0));
}

namespace
{
// Adds a second track playing `notes` through a Voice Instrument with the default voice graph.
[[nodiscard]] Project addSecondTrack (Project project, const std::vector<juce::var>& notes)
{
    project = apply (project, "addTrack", { { "name", "B" } });
    const auto other = project.tracks.back()->id;
    project = apply (project, "addClip", { { "trackId", other }, { "start", 0 }, { "length", 4 * ticksPerBeat } });
    const auto otherClip = project.findTrack (other)->clips.back()->id;

    for (const auto& note : notes)
        project = apply (project, "addNotes", { { "clipId", otherClip }, { "notes", list ({ note }) } });

    const auto synth = nodeOfType (project.findTrack (other)->graph, nodetype::mpeSynth).id;
    return apply (project, "convertToVoiceGraph", { { "trackId", other }, { "nodeId", synth } });
}
} // namespace

TEST_CASE ("voices rendering at once play exactly what they play one after another", "[voice][engine]")
{
    // More notes than voices on one Voice Instrument track, then on two: voices start mid-block, are stolen and fade,
    // and end after their release, each on whichever thread takes it.
    std::vector<juce::var> notes;
    notes.reserve (24);

    for (int i = 0; i < 24; ++i)
        notes.push_back (noteArgs (i * ticksPerBeat / 6, (i % 3 + 1) * ticksPerBeat / 2, 40 + (i * 7) % 36));

    const auto renderWith = [&notes] (bool parallel, bool twoTracks)
    {
        VoiceRig rig ({});

        for (const auto& note : notes)
            rig.project = apply (rig.project, "addNotes", { { "clipId", rig.clipId }, { "notes", list ({ note }) } });

        if (twoTracks)
            rig.project = addSecondTrack (rig.project, notes);

        rig.engine.setParallelTracks (parallel);
        rig.start();

        // Blocks that don't divide the beat, so notes start and fades end anywhere in a block.
        constexpr int length = 300;
        StereoBuffer buffer (length);
        std::vector<float> left (6 * samplesPerBeat);
        std::vector<float> right (left.size());
        const auto before = allocationViolationCount();

        // After the first block (lazy setup may allocate), the helpers and the voices' own buffers allocate nothing.
        std::optional<ScopedNoAllocation> guard;

        for (size_t done = 0; done + length <= left.size(); done += length)
        {
            rig.engine.renderOffline (buffer.channels(), 2, length, sampleRate);
            std::ranges::copy (buffer.left(), left.begin() + static_cast<std::ptrdiff_t> (done));
            std::ranges::copy (buffer.right(), right.begin() + static_cast<std::ptrdiff_t> (done));

            if (! guard.has_value())
                guard.emplace();
        }

        guard.reset();
        CHECK (allocationViolationCount() == before);
        return std::pair { left, right };
    };

    for (const auto twoTracks : { false, true })
    {
        INFO ((twoTracks ? "two tracks" : "one track"));
        const auto [serialLeft, serialRight] = renderWith (false, twoTracks);
        const auto [parallelLeft, parallelRight] = renderWith (true, twoTracks);

        CHECK (peak (serialLeft, 0, serialLeft.size()) > 0.01f);
        CHECK (serialLeft == parallelLeft);
        CHECK (serialRight == parallelRight);
    }
}

TEST_CASE ("a track running ahead of the playhead starts a looped note once", "[voice][engine][loop]")
{
    // A short note at the loop start. A track ahead of the playhead (latency elsewhere, or a negative offset) wraps
    // early and must not be told again that it looped until it wraps again: each repeat of the flag restarted the note
    // and its envelopes, stacking voices.
    constexpr auto ahead = 2400; // 50 ms
    constexpr auto noteSamples = samplesPerBeat / 2;
    constexpr auto loopSamples = 2 * samplesPerBeat;
    const auto loopEnd = 2 * ticksPerBeat;

    VoiceRig plain ({ noteArgs (0, ticksPerBeat / 2, 60) });
    plain.project = apply (plain.project, "setLoop", { { "enabled", true }, { "start", 0 }, { "end", loopEnd } });
    plain.start();
    const auto reference = render (plain.engine, loopSamples).left();

    VoiceRig rig ({ noteArgs (0, ticksPerBeat / 2, 60) });
    rig.project = apply (rig.project, "setLoop", { { "enabled", true }, { "start", 0 }, { "end", loopEnd } });
    rig.project =
        apply (rig.project, "setTrackOffset", { { "id", rig.trackId }, { "offsetMs", -1000.0 * ahead / 48000.0 } });
    rig.start();
    const auto output = render (rig.engine, 3 * loopSamples).left();

    // Past the playhead's own wrap and its declick, each repeat plays exactly what the first pass of the plain track did.
    for (auto iteration = 1; iteration <= 2; ++iteration)
    {
        const auto start = iteration * loopSamples - ahead;
        float largest = 0.0f;

        for (auto i = ahead + 1000; i < noteSamples; ++i)
            largest = std::max (
                largest, std::abs (output[static_cast<size_t> (start + i)] - reference[static_cast<size_t> (i)]));

        CHECK (largest < 1.0e-3f);
    }
}

TEST_CASE ("automation of a voice-graph node plays in every voice", "[voice][engine][automation]")
{
    // Coarse tuning automated to +12 semitones (0.625 of -48..48): A4 sounds as A5.
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    const auto point = list ({ 0, 0.625 });
    rig.project = apply (
        rig.project, "addAutomationLane",
        { { "trackId", rig.trackId },
          { "target", makeObject ({ { "kind", "node" }, { "nodeId", rig.oscillatorId }, { "param", "coarse" } }) },
          { "points", list ({ point }) } });
    rig.start();
    const auto output = render (rig.engine, 48000).left();

    const auto crossings = zeroCrossings (output, 2048, 2048 + 24000);
    CHECK_THAT (static_cast<double> (crossings) / 2.0 / 0.5, WithinAbs (880.0, 4.0));

    for (int voice = 0; std::cmp_less (voice, VoiceAllocator::numVoices); ++voice)
    {
        const auto* instance = rig.compiler.findVoiceInstance (rig.trackId, rig.oscillatorId, voice);
        REQUIRE (instance != nullptr);
        CHECK (instance->params().get (static_cast<size_t> (instance->descriptor().indexOfParam ("coarse"))) == 12.0f);
    }
}

namespace
{
// A voice graph playing the Voice synth example: Note Expression's Pitch and Gate drive the script's sliders
// (docs/design/phase12-voice-scope.md, V15).
void useFaustVoice (VoiceRig& rig)
{
    const auto code = juce::File (DAWG_FAUST_EXAMPLES_DIR).getChildFile ("voice-synth.dsp").loadFileAsString();
    const auto program = FaustCompiler::shared().request (code).program;
    REQUIRE (program != nullptr);

    const auto pathOf = [&] (const char* name)
    {
        const auto& params = program->descriptor().params;
        const auto it =
            std::ranges::find_if (params, [name] (const ParamInfo& p) { return std::string_view (p.name) == name; });
        REQUIRE (it != params.end());
        return juce::String (it->id);
    };

    const auto& inputs = program->descriptor().inputs;
    const auto firstModulation = static_cast<int> (
        std::ranges::find_if (inputs, [] (const PortInfo& p) { return p.type == PortType::modulation; })
        - inputs.begin());

    const auto expression = nodeOfType (rig.voice(), nodetype::noteExpression).id;
    const auto output = nodeOfType (rig.voice(), nodetype::voiceOutput).id;
    rig.edit ("removeNodes", { { "nodeIds", list ({ rig.oscillatorId, nodeOfType (rig.voice(), nodetype::adsr).id,
                                                    nodeOfType (rig.voice(), nodetype::gain).id }) } });
    rig.edit ("addNode", { { "type", nodetype::faust }, { "code", code } });
    const auto faust = rig.voice().nodes.back().id;

    const auto connect = [&] (ObjectId from, int fromPort, ObjectId to, int toPort)
    {
        rig.edit ("connect",
                  { { "fromNode", from }, { "fromPort", fromPort }, { "toNode", to }, { "toPort", toPort } });
    };

    connect (expression, 0, faust, firstModulation);     // Pitch
    connect (expression, 4, faust, firstModulation + 1); // Gate
    connect (faust, 0, output, 0);
    rig.edit ("setModulation",
              { { "nodeId", faust }, { "port", firstModulation }, { "param", pathOf ("pitch") }, { "depth", 1.0 } });
    rig.edit ("setModulation",
              { { "nodeId", faust }, { "port", firstModulation + 1 }, { "param", pathOf ("gate") }, { "depth", 1.0 } });
}

[[nodiscard]] std::vector<float> renderFaustNotes (std::initializer_list<juce::var> notes, int numSamples)
{
    VoiceRig rig (notes);
    useFaustVoice (rig);
    rig.start();
    return render (rig.engine, numSamples).left();
}
} // namespace

TEST_CASE ("a Faust script plays once per voice", "[voice][engine][faust]")
{
    // As with the built-in nodes, two overlapping notes play exactly what each plays alone: every voice has its own
    // DSP, cleared when its note starts.
    const auto first = noteArgs (0, 2 * ticksPerBeat, 57);
    const auto second = noteArgs (ticksPerBeat / 2, 2 * ticksPerBeat, 64);
    constexpr auto length = 4 * samplesPerBeat;

    const auto alone = renderFaustNotes ({ first }, length);
    const auto other = renderFaustNotes ({ second }, length);
    const auto both = renderFaustNotes ({ first, second }, length);

    float difference = 0.0f;

    for (size_t i = 0; i < both.size(); ++i)
        difference = std::max (difference, std::abs (both[i] - (alone[i] + other[i])));

    CHECK (peak (alone, 1000, samplesPerBeat) > 0.01f);
    CHECK (difference < 1.0e-5f);

    // The gate closes at the note-off: the release (0.3 s) ends, and the voice with it.
    CHECK (peak (alone, size_t { 3 } * samplesPerBeat, length) < 1.0e-4f);
}

namespace
{
// Renders 16 held voices for `seconds` and returns the time it took as a share of real time.
[[nodiscard]] double realTimeShare (VoiceRig& rig, double seconds)
{
    rig.start();
    StereoBuffer buffer (blockSize);
    const auto blocks = static_cast<int> (seconds * sampleRate / blockSize);
    const auto started = std::chrono::steady_clock::now();

    for (int block = 0; block < blocks; ++block)
        rig.engine.renderOffline (buffer.channels(), 2, blockSize, sampleRate);

    const auto elapsed = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
    CHECK (rig.activeVoices() == 16);
    return elapsed / seconds;
}

[[nodiscard]] std::vector<juce::var> sixteenNotes()
{
    std::vector<juce::var> notes;
    notes.reserve (16);

    for (int i = 0; i < 16; ++i)
        notes.push_back (noteArgs (0, 16 * ticksPerBeat, 40 + 2 * i));

    return notes;
}
} // namespace

// A measurement, not a check: run with "[benchmark]" to see what 16 voices cost (docs/design/phase12-voice-scope.md,
// step 6).
TEST_CASE ("sixteen voices: CPU", "[.][benchmark][voice]")
{
    VoiceRig builtin ({});
    VoiceRig faust ({});

    for (auto* rig : { &builtin, &faust })
        rig->project = apply (rig->project, "addNotes",
                              { { "clipId", rig->clipId },
                                { "notes", []
                                  {
                                      juce::Array<juce::var> all;
                                      for (const auto& note : sixteenNotes())
                                          all.add (note);
                                      return juce::var (all);
                                  }() } });

    useFaustVoice (faust);
    const auto builtinShare = realTimeShare (builtin, 8.0);
    const auto faustShare = realTimeShare (faust, 8.0);
    WARN ("16 voices of the default voice graph: " << builtinShare * 100.0 << " % of real time");
    WARN ("16 voices of the Voice synth Faust script: " << faustShare * 100.0 << " % of real time");
}

// ---------------------------------------------------------------------------------------------------------
// Voice modes, unison, glide and controllers (docs/design/voice-instrument-roadmap.md, A4, A6)

TEST_CASE ("Voices sets how many notes sound at once", "[voice][engine][modes]")
{
    VoiceRig rig (
        { noteArgs (0, 4 * ticksPerBeat, 60), noteArgs (0, 4 * ticksPerBeat, 64), noteArgs (0, 4 * ticksPerBeat, 67) });
    rig.setInstrument ("voices", 2.0);
    rig.start();
    std::ignore = render (rig.engine, 4800);
    CHECK (rig.activeVoices() == 2);

    // Its panel's lights: a state per voice, two of them held (1) and the rest free (0).
    const auto* node = rig.compiler.findInstance (rig.trackId, rig.voiceId);
    REQUIRE (node != nullptr);
    const auto states = node->meters()["states"];
    REQUIRE (states.isArray());
    CHECK (states.size() >= 2);
    int held = 0;

    for (const auto& state : *states.getArray())
        held += static_cast<int> (state) == 1 ? 1 : 0;

    CHECK (held == 2);
}

TEST_CASE ("Mono plays every note in one voice, and goes back to a note still held", "[voice][engine][modes]")
{
    // A4 held for two beats; A5 from half a beat to one beat.
    VoiceRig rig ({ noteArgs (0, 2 * ticksPerBeat, 69), noteArgs (ticksPerBeat / 2, ticksPerBeat / 2, 81) });
    rig.setInstrument ("mode", 1.0);
    rig.start();
    const auto output = render (rig.engine, 46000).left();

    CHECK_THAT (frequencyIn (output, 2048, 11648), WithinAbs (440.0, 5.0));
    CHECK_THAT (frequencyIn (output, 14048, 23048), WithinAbs (880.0, 5.0));
    CHECK_THAT (frequencyIn (output, 26048, 45048), WithinAbs (440.0, 5.0));
    CHECK (rig.activeVoices() == 1);
}

TEST_CASE ("Mono starts the envelope again on each note; Legato doesn't", "[voice][engine][modes]")
{
    // A short decay to a low sustain: a restarted attack is much louder than the sustain it would stay at.
    const auto levelAfterSecond = [] (double mode)
    {
        VoiceRig rig ({ noteArgs (0, 2 * ticksPerBeat, 69), noteArgs (ticksPerBeat / 2, ticksPerBeat / 2, 72) });
        const auto adsr = nodeOfType (rig.voice(), nodetype::adsr).id;
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "attackMs" }, { "value", 1.0 } });
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "decayMs" }, { "value", 30.0 } });
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "sustain" }, { "value", 10.0 } });
        rig.setInstrument ("mode", mode);
        rig.start();
        const auto output = render (rig.engine, 16000).left();
        return std::pair { peak (output, 9000, 11000), peak (output, 12100, 12600) };
    };

    const auto [monoBefore, mono] = levelAfterSecond (1.0);
    const auto [legatoBefore, legato] = levelAfterSecond (2.0);
    CHECK (mono > 3.0f * monoBefore);
    CHECK (legato < 1.5f * legatoBefore);
}

TEST_CASE ("Glide takes the pitch to the next note over its time", "[voice][engine][modes]")
{
    VoiceRig rig ({ noteArgs (0, 2 * ticksPerBeat, 69), noteArgs (ticksPerBeat / 2, ticksPerBeat, 81) });
    rig.setInstrument ("mode", 2.0);
    rig.setInstrument ("glideMs", 200.0);
    rig.start();
    const auto output = render (rig.engine, 36000).left();

    // On its way during the first 100 ms (from 440 to 880 Hz), there after 200 ms.
    const auto early = frequencyIn (output, 12000, 14400);
    CHECK (early > 450.0);
    CHECK (early < 700.0);
    CHECK_THAT (frequencyIn (output, 24000, 33600), WithinAbs (880.0, 5.0));
}

TEST_CASE ("Unison starts several voices per note, spread across the stereo field", "[voice][engine][modes]")
{
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    rig.setInstrument ("unison", 3.0);
    rig.setInstrument ("unisonSpread", 100.0);
    rig.start();
    const auto output = render (rig.engine, 24000);
    CHECK (rig.activeVoices() == 3);
    CHECK (output.left() != output.right());
    CHECK_THAT (frequencyIn (output.left(), 2048, 23048), WithinAbs (440.0, 5.0));
}

TEST_CASE ("Unison's low and high voices sit on both sides, so that neither side is flat", "[voice][engine][modes]")
{
    // The power of one frequency over the second of sound after the attack, by a Hann-windowed DFT.
    const auto powerAt = [] (const std::vector<float>& samples, double frequency)
    {
        constexpr size_t from = 12000;
        constexpr size_t length = 48000;
        std::complex<double> sum;

        for (size_t n = 0; n < length; ++n)
        {
            const auto turns = static_cast<double> (n) / static_cast<double> (length);
            const auto window = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * turns);
            const auto angle = -juce::MathConstants<double>::twoPi * frequency * turns; // a second long
            sum += static_cast<double> (samples[from + n]) * window * std::polar (1.0, angle);
        }

        return std::norm (sum);
    };

    for (const size_t count : { 4U, 5U, 6U, 7U, 8U })
    {
        VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 93) });
        rig.setInstrument ("voices", 8.0);
        rig.setInstrument ("unison", static_cast<double> (count));
        rig.setInstrument ("unisonDetune", 100.0);
        rig.setInstrument ("unisonSpread", 100.0);
        rig.start();
        const auto output = render (rig.engine, 60000);
        REQUIRE (rig.activeVoices() == static_cast<int> (count));
        // Each side's pitch: its voices' detuning, from -1 to 1, by how loud each of them is there.
        std::array<double, 2> lean {};
        std::array<double, 2> power {};

        for (size_t i = 0; i < count; ++i)
        {
            const auto detuned = 2.0 * static_cast<double> (i) / static_cast<double> (count - 1) - 1.0;
            const auto frequency = 1760.0 * std::exp2 (detuned * 50.0 / 1200.0);
            const std::array<double, 2> heard { powerAt (output.left(), frequency),
                                                powerAt (output.right(), frequency) };

            for (size_t side = 0; side < heard.size(); ++side)
            {
                lean[side] += detuned * heard[side];
                power[side] += heard[side];
            }
        }

        INFO (count << " voices: " << lean[0] / power[0] << " left, " << lean[1] / power[1] << " right");
        CHECK (std::abs (lean[0] / power[0]) < 0.12);
        CHECK (std::abs (lean[1] / power[1]) < 0.12);
        CHECK (output.left() != output.right());
    }
}

TEST_CASE ("a glide between held notes isn't taken over by a separate note after them", "[voice][engine][modes]")
{
    // A3 to A4 with a glide far longer than A4 lasts, then, in the release of both, a separate E4: it starts there.
    VoiceRig rig ({ noteArgs (0, ticksPerBeat / 2, 57), noteArgs (ticksPerBeat / 4, ticksPerBeat / 4, 69),
                    noteArgs (ticksPerBeat, ticksPerBeat, 64) });
    const auto adsr = nodeOfType (rig.voice(), nodetype::adsr).id;
    rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "releaseMs" }, { "value", 4000.0 } });
    rig.setInstrument ("mode", 1.0);
    rig.setInstrument ("glideMs", 2000.0);
    rig.setInstrument ("glideMode", 1.0);
    rig.start();
    const auto output = render (rig.engine, 2 * samplesPerBeat).left();
    CHECK_THAT (frequencyIn (output, samplesPerBeat + 1000, samplesPerBeat + 13000), WithinAbs (329.6, 4.0));
}

TEST_CASE ("a stolen voice keeps its place in the unison while it fades", "[voice][engine][modes]")
{
    // Three copies in four voices, then three more: the first note's voices are taken by copies panned elsewhere.
    const auto play = [] (const std::vector<juce::var>& notes)
    {
        VoiceRig rig ({});

        for (const auto& note : notes)
            rig.project = apply (rig.project, "addNotes", { { "clipId", rig.clipId }, { "notes", list ({ note }) } });

        const auto adsr = nodeOfType (rig.voice(), nodetype::adsr).id;
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "attackMs" }, { "value", 100.0 } });
        rig.setInstrument ("voices", 4.0);
        rig.setInstrument ("unison", 3.0);
        rig.setInstrument ("unisonSpread", 100.0);
        rig.setInstrument ("unisonDetune", 50.0);
        rig.start();
        return render (rig.engine, samplesPerBeat + 480);
    };

    const auto first = noteArgs (0, 4 * ticksPerBeat, 69);
    const auto held = play ({ first });
    const auto stolen = play ({ first, noteArgs (ticksPerBeat, ticksPerBeat, 45) });

    for (const auto& [a, b] : { std::pair { held.left(), stolen.left() }, std::pair { held.right(), stolen.right() } })
    {
        // Over the first quarter of a millisecond the fade has hardly begun, and the new note's attack too.
        float largest = 0.0f;

        for (size_t i = samplesPerBeat; i < samplesPerBeat + 12; ++i)
            largest = std::max (largest, std::abs (b[i] - a[i]));

        CHECK (peak (a, samplesPerBeat - 480, samplesPerBeat) > 0.05f);
        CHECK (largest < 0.02f);
    }
}

TEST_CASE ("a linked note goes on in every Unison voice of the note before it", "[voice][engine][modes][links]")
{
    VoiceRig rig ({ noteArgs (0, ticksPerBeat, 69), noteArgs (ticksPerBeat, ticksPerBeat, 81) });
    rig.setInstrument ("unison", 3.0);
    const auto& notes = rig.project.tracks[0]->clips[0]->notes;
    rig.project = apply (
        rig.project, "setNoteLinks",
        { { "clipId", rig.clipId },
          { "links",
            list ({ makeObject ({ { "from", notes[0]->id }, { "to", notes[1]->id }, { "glideMs", 20.0 } }) }) } });
    rig.start();

    // All three play the second note, and none is left on the first.
    const auto during = render (rig.engine, 2 * samplesPerBeat).left();
    CHECK (rig.activeVoices() == 3);
    CHECK_THAT (frequencyIn (during, samplesPerBeat + 4800, 2 * samplesPerBeat - 2400), WithinAbs (880.0, 10.0));

    // They all end with it.
    std::ignore = render (rig.engine, 4 * samplesPerBeat);
    CHECK (rig.activeVoices() == 0);
}

TEST_CASE ("a Controller source follows a controller in each voice, from its value at the note's start",
           "[voice][engine][controller]")
{
    // Pitch bend drives the oscillator's pitch beside the note's: 0.05 of the 240-semitone signal is an octave.
    VoiceRig rig ({ noteArgs (ticksPerBeat / 4, 2 * ticksPerBeat, 69) });
    rig.edit ("addNode", { { "type", nodetype::controller } });
    const auto controller = rig.voice().nodes.back().id;
    const auto input = nodeOfType (rig.voice(), nodetype::voiceInput).id;
    rig.edit ("setNodeParam", { { "nodeId", controller }, { "param", "kind" }, { "value", 1.0 } });
    rig.edit ("setNodeParam", { { "nodeId", controller }, { "param", "smoothMs" }, { "value", 0.0 } });
    rig.edit ("connect", { { "fromNode", input }, { "fromPort", 0 }, { "toNode", controller }, { "toPort", 0 } });
    rig.edit ("connect",
              { { "fromNode", controller }, { "fromPort", 0 }, { "toNode", rig.oscillatorId }, { "toPort", 4 } });
    rig.edit ("setModulation",
              { { "nodeId", rig.oscillatorId }, { "port", 4 }, { "param", "pitch" }, { "depth", 1.0 } });
    rig.start();

    // Bent before the note starts: no voice hears the event, but the note starts from it.
    LiveInput bend;
    bend.trackId = rig.trackId;
    bend.type = NoteEventType::controller;
    bend.lane = controllerPitchBend;
    bend.value = 0.05f;
    REQUIRE (rig.engine.sendLiveInput (bend));
    const auto first = render (rig.engine, 24000).left();
    CHECK_THAT (frequencyIn (first, 8048, 23048), WithinAbs (880.0, 5.0));

    // Back to the centre while the note plays.
    bend.value = 0.0f;
    REQUIRE (rig.engine.sendLiveInput (bend));
    const auto second = render (rig.engine, 24000).left();
    CHECK_THAT (frequencyIn (second, 2048, 23048), WithinAbs (440.0, 5.0));
}

TEST_CASE ("a Controller source on CC 64 follows the sustain pedal", "[voice][engine][controller]")
{
    // An octave up while the pedal is down, both for a note that plays and for one that starts under it.
    VoiceRig rig ({ noteArgs (0, 2 * ticksPerBeat, 69), noteArgs (3 * ticksPerBeat, 2 * ticksPerBeat, 69) });
    rig.edit ("addNode", { { "type", nodetype::controller } });
    const auto controller = rig.voice().nodes.back().id;
    const auto input = nodeOfType (rig.voice(), nodetype::voiceInput).id;
    rig.edit ("setNodeParam", { { "nodeId", controller }, { "param", "cc" }, { "value", 64.0 } });
    rig.edit ("setNodeParam", { { "nodeId", controller }, { "param", "smoothMs" }, { "value", 0.0 } });
    rig.edit ("connect", { { "fromNode", input }, { "fromPort", 0 }, { "toNode", controller }, { "toPort", 0 } });
    rig.edit ("connect",
              { { "fromNode", controller }, { "fromPort", 0 }, { "toNode", rig.oscillatorId }, { "toPort", 4 } });
    rig.edit ("setModulation",
              { { "nodeId", rig.oscillatorId }, { "port", 4 }, { "param", "pitch" }, { "depth", 0.05 } });
    rig.start();

    CHECK_THAT (frequencyIn (render (rig.engine, 24000).left(), 2048, 23048), WithinAbs (440.0, 5.0));

    LiveInput pedal;
    pedal.trackId = rig.trackId;
    pedal.type = NoteEventType::sustain;
    pedal.value = 1.0f;
    REQUIRE (rig.engine.sendLiveInput (pedal));
    CHECK_THAT (frequencyIn (render (rig.engine, 24000).left(), 2048, 23048), WithinAbs (880.0, 5.0));

    std::ignore = render (rig.engine, 3 * samplesPerBeat - 48000);
    CHECK_THAT (frequencyIn (render (rig.engine, 24000).left(), 2048, 23048), WithinAbs (880.0, 5.0));

    pedal.value = 0.0f;
    REQUIRE (rig.engine.sendLiveInput (pedal));
    CHECK_THAT (frequencyIn (render (rig.engine, 12000).left(), 2048, 11048), WithinAbs (440.0, 5.0));
}

TEST_CASE ("Note Expression's Release velocity is the released note's", "[voice][engine][controller]")
{
    // Release velocity 0.5 at depth 0.1 lifts the pitch by an octave (0.05 of 240 semitones) once the note is released.
    auto note = noteArgs (0, ticksPerBeat, 69);
    note.getDynamicObject()->setProperty ("releaseVelocity", 0.5);
    VoiceRig rig ({ note });
    const auto expression = nodeOfType (rig.voice(), nodetype::noteExpression).id;
    rig.edit ("connect",
              { { "fromNode", expression }, { "fromPort", 5 }, { "toNode", rig.oscillatorId }, { "toPort", 4 } });
    rig.edit ("setModulation",
              { { "nodeId", rig.oscillatorId }, { "port", 4 }, { "param", "pitch" }, { "depth", 0.1 } });
    rig.start();
    const auto output = render (rig.engine, 30000).left();

    CHECK_THAT (frequencyIn (output, 2048, 21048), WithinAbs (440.0, 5.0));
    CHECK_THAT (frequencyIn (output, 24480, 28800), WithinAbs (880.0, 10.0));
}

TEST_CASE ("a note's velocity sets its own envelope's attack", "[voice][engine][adsr]")
{
    // Velocity drives the ADSR's Attack, from 0 ms at velocity 0 to the knob's middle, 100 ms, at velocity 1. The note
    // starts inside a block: its attack is the velocity's from its first sample.
    const auto play = [] (double velocity)
    {
        auto note = noteArgs (ticksPerBeat / 4 + 7, 2 * ticksPerBeat, 69);
        note.getDynamicObject()->setProperty ("velocity", velocity);
        VoiceRig rig ({ note });
        const auto expression = nodeOfType (rig.voice(), nodetype::noteExpression).id;
        const auto adsr = nodeOfType (rig.voice(), nodetype::adsr).id;
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "attackMs" }, { "value", 0.0 } });
        rig.edit ("setNodeParam", { { "nodeId", adsr }, { "param", "sustain" }, { "value", 100.0 } });
        rig.edit ("connect", { { "fromNode", expression }, { "fromPort", 3 }, { "toNode", adsr }, { "toPort", 2 } });
        rig.edit ("setModulation", { { "nodeId", adsr }, { "port", 2 }, { "param", "attackMs" }, { "depth", 0.5 } });
        rig.start();
        return render (rig.engine, 24000).left();
    };

    constexpr size_t start = samplesPerBeat / 4;
    const auto soft = play (0.0);
    const auto hard = play (1.0);
    const auto full = peak (soft, 16000, 24000);
    REQUIRE (full > 0.01f);
    CHECK (peak (soft, start, start + 480) > full * 0.9f);
    // A tenth of the way through a 100 ms attack, then nearly up, then up.
    CHECK_THAT (peak (hard, start, start + 480) / full, WithinAbs (0.1, 0.05));
    CHECK_THAT (peak (hard, start, start + 2400) / full, WithinAbs (0.5, 0.06));
    CHECK_THAT (peak (hard, start + 6000, start + 8000) / full, WithinAbs (1.0, 0.02));
}

TEST_CASE ("every voice slot's oscillator plays the wavetable file, and the next one loaded", "[voice][wavetable]")
{
    // Two pool files: a cycle of a sine, and silence.
    juce::AudioBuffer<float> sine (1, wavetable::frameLength);

    for (int i = 0; i < wavetable::frameLength; ++i)
        sine.setSample (
            0, i, static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * i / wavetable::frameLength)));

    juce::AudioBuffer<float> silence (1, wavetable::frameLength);
    silence.clear();
    const auto sineSource = AudioSource::fromBuffer (std::move (sine), sampleRate);
    const auto silentSource = AudioSource::fromBuffer (std::move (silence), sampleRate);

    // Two notes at once, so two voice slots play.
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 60), noteArgs (0, 4 * ticksPerBeat, 67) });
    rig.compiler.setAudioSourceResolver ([&] (const AudioFile& file)
                                         { return file.path.contains ("silent") ? silentSource : sineSource; });

    const auto fileArgs = [] (const char* path)
    {
        return makeObject ({ { "path", path },
                             { "name", path },
                             { "sampleRate", sampleRate },
                             { "channels", 1 },
                             { "frames", wavetable::frameLength } });
    };

    // Both pooled first: pooling a new file recompiles anyway.
    rig.edit ("setNodeFile", { { "nodeId", rig.oscillatorId }, { "file", fileArgs ("Audio/silent.wav") } });
    const auto silentId = rig.project.audioFiles.back().id;
    rig.edit ("setNodeFile", { { "nodeId", rig.oscillatorId }, { "file", fileArgs ("Audio/sine.wav") } });
    rig.start();
    wavetable::Builder::shared().waitIdle();
    const auto playing = render (rig.engine, 12000).left();
    const auto loud = std::ranges::max (playing, {}, [] (float x) { return std::abs (x); });
    CHECK (std::abs (loud) > 0.05f);

    // Choosing another pooled file is no structural change: every voice slot gets it.
    rig.edit ("setNodeFile", { { "nodeId", rig.oscillatorId }, { "fileId", silentId } });
    REQUIRE (rig.compiler.update (rig.project, spec) == nullptr);
    wavetable::Builder::shared().waitIdle();
    const auto quiet = render (rig.engine, 12000).left();
    CHECK (std::ranges::all_of (std::span (quiet).subspan (6000), [] (float x) { return std::abs (x) < 1.0e-4f; }));
}

TEST_CASE ("a recording cut at each cycle plays at the note's pitch", "[voice][wavetable][cutter]")
{
    // A second of a sine at 100 Hz, which no frame length fits.
    juce::AudioBuffer<float> recording (1, 48000);

    for (int i = 0; i < recording.getNumSamples(); ++i)
        recording.setSample (0, i,
                             static_cast<float> (std::sin (juce::MathConstants<double>::twoPi * 100.0 * i / 48000.0)));

    const auto source = AudioSource::fromBuffer (std::move (recording), 48000.0);
    VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
    rig.compiler.setAudioSourceResolver ([&] (const AudioFile&) { return source; });
    const auto file = makeObject ({ { "path", "Audio/held.wav" },
                                    { "name", "held" },
                                    { "sampleRate", 48000.0 },
                                    { "channels", 1 },
                                    { "frames", 48000 } });
    rig.edit ("setNodeFile", { { "nodeId", rig.oscillatorId }, { "file", file } });
    rig.start();

    // The choice after the frame lengths. It is no structural change.
    rig.edit ("setNodeParam", { { "nodeId", rig.oscillatorId }, { "param", "frameSize" }, { "value", 5.0 } });
    REQUIRE (rig.compiler.update (rig.project, spec) == nullptr);
    wavetable::Builder::shared().waitIdle();
    std::ignore = render (rig.engine, 4800);
    const auto playing = render (rig.engine, static_cast<int> (sampleRate / 2.0)).left();
    auto rises = 0;

    for (size_t i = 1; i < playing.size(); ++i)
        rises += playing[i - 1] < 0.0f && playing[i] >= 0.0f ? 1 : 0;

    CHECK (rises >= 219);
    CHECK (rises <= 221);
}

TEST_CASE ("Voice Info's round robin alternates from one note to the next", "[voice][engine][voiceinfo]")
{
    // Two A4s one after another; the round robin (0, then 1) at depth 0.05 lifts the second by an octave.
    VoiceRig rig ({ noteArgs (0, ticksPerBeat / 2, 69), noteArgs (ticksPerBeat, ticksPerBeat / 2, 69) });
    rig.edit ("addNode", { { "type", nodetype::voiceInfo } });
    const auto info = rig.voice().nodes.back().id;
    const auto input = nodeOfType (rig.voice(), nodetype::voiceInput).id;
    rig.edit ("connect", { { "fromNode", input }, { "fromPort", 0 }, { "toNode", info }, { "toPort", 0 } });
    rig.edit ("connect", { { "fromNode", info }, { "fromPort", 1 }, { "toNode", rig.oscillatorId }, { "toPort", 4 } });
    rig.edit ("setModulation",
              { { "nodeId", rig.oscillatorId }, { "port", 4 }, { "param", "pitch" }, { "depth", 0.05 } });
    rig.start();
    const auto output = render (rig.engine, 2 * samplesPerBeat).left();
    CHECK_THAT (frequencyIn (output, 2048, samplesPerBeat / 2 - 1000), WithinAbs (440.0, 5.0));
    CHECK_THAT (frequencyIn (output, samplesPerBeat + 2048, samplesPerBeat * 3 / 2 - 1000), WithinAbs (880.0, 10.0));
}

TEST_CASE ("one oscillator frequency-modulates another in a voice", "[voice][engine][fm]")
{
    // A second oscillator, a sine at the note's pitch, into the template's saw's FM input: the compiler runs it first,
    // and the voice's sound changes while its pitch holds.
    const auto renderWith = [] (double amount)
    {
        VoiceRig rig ({ noteArgs (0, 4 * ticksPerBeat, 69) });
        rig.edit ("addNode", { { "type", nodetype::oscillator } });
        const auto modulator = rig.voice().nodes.back().id;
        const auto expression = nodeOfType (rig.voice(), nodetype::noteExpression).id;
        rig.edit ("setNodeParam", { { "nodeId", modulator }, { "param", "position" }, { "value", 0.0 } });
        rig.edit ("setNodeParam", { { "nodeId", modulator }, { "param", "level" }, { "value", 0.0 } });
        rig.edit ("connect",
                  { { "fromNode", expression }, { "fromPort", 0 }, { "toNode", modulator }, { "toPort", 2 } });
        rig.edit ("setModulation", { { "nodeId", modulator }, { "port", 2 }, { "param", "pitch" }, { "depth", 1.0 } });
        rig.edit ("connect",
                  { { "fromNode", modulator }, { "fromPort", 0 }, { "toNode", rig.oscillatorId }, { "toPort", 0 } });
        rig.edit ("setNodeParam", { { "nodeId", rig.oscillatorId }, { "param", "fmAmount" }, { "value", amount } });
        rig.start();
        return render (rig.engine, 24000).left();
    };

    const auto plain = renderWith (0.0);
    const auto modulated = renderWith (5.0); // a small index, which adds no zero crossings
    float difference = 0.0f;

    for (size_t i = 4800; i < plain.size(); ++i)
        difference = std::max (difference, std::abs (plain[i] - modulated[i]));

    CHECK (difference > 0.05f);
    CHECK_THAT (frequencyIn (modulated, 4800, 23800), WithinAbs (440.0, 5.0));
}
