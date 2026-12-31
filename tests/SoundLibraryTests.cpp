#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/Export.h"
#include "dawg/ProjectFile.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>

using namespace dawg;
using namespace dawg::test;

// The stock sounds in app/sounds (docs/design/sound-library.md, section 7). Every file there is tested, so a new sound is
// covered by being there. What they sound like is for ears.

namespace
{
constexpr const char* soundExtension = ".dawgcomponent";

struct Hit
{
    double beat = 0.0;
    double beats = 1.0;
    double pitch = 60.0;
    double velocity = 0.8;
};

// Two bars each at 120 BPM: what a sound of the category would play, so that sounds are compared as they are used (SL9).
struct Category
{
    const char* name;
    std::vector<Hit> phrase;
};

[[nodiscard]] std::vector<Hit> chords (std::span<const std::array<double, 4>> played, double every, double held)
{
    std::vector<Hit> hits;
    double beat = 0.0;

    for (const auto& chord : played)
    {
        for (const auto pitch : chord)
            hits.push_back ({ beat, held, pitch });

        beat += every;
    }

    return hits;
}

[[nodiscard]] std::vector<Hit> line (std::span<const double> pitches, double every, double held)
{
    std::vector<Hit> hits;
    double beat = 0.0;

    for (const auto pitch : pitches)
    {
        hits.push_back ({ beat, held, pitch });
        beat += every;
    }

    return hits;
}

// Am7, Fmaj7, C, G, around middle C.
constexpr std::array<std::array<double, 4>, 4> progression { {
    { 57.0, 60.0, 64.0, 67.0 },
    { 53.0, 57.0, 60.0, 64.0 },
    { 55.0, 60.0, 64.0, 67.0 },
    { 55.0, 59.0, 62.0, 67.0 },
} };
constexpr std::array bassLine { 33.0, 33.0, 45.0, 33.0, 29.0, 29.0, 41.0, 29.0,
                                36.0, 36.0, 48.0, 36.0, 31.0, 31.0, 43.0, 31.0 };
constexpr std::array melody { 69.0, 72.0, 76.0, 74.0, 72.0, 69.0, 67.0, 69.0 };
constexpr std::array arpeggio { 57.0, 64.0, 69.0, 72.0, 53.0, 60.0, 65.0, 69.0,
                                60.0, 67.0, 72.0, 76.0, 55.0, 62.0, 67.0, 71.0 };
constexpr std::array bellNotes { 72.0, 76.0, 79.0, 84.0 };

[[nodiscard]] const std::vector<Category>& categories()
{
    static const std::vector<Category> all {
        { "Bass", line (bassLine, 0.5, 0.45) },
        { "Keys", chords (progression, 2.0, 1.75) },
        { "Pads", chords (progression, 2.0, 2.0) },
        { "Leads", line (melody, 1.0, 0.9) },
        { "Brass", chords (progression, 2.0, 1.0) },
        { "Winds", line (melody, 1.0, 0.9) },
        { "Plucks", line (arpeggio, 0.5, 0.45) },
        { "Bells", line (bellNotes, 2.0, 1.0) },
        { "Start here", chords (progression, 2.0, 1.75) },
    };
    return all;
}

constexpr double phraseBeats = 8.0;

[[nodiscard]] const Category* categoryNamed (const juce::String& name)
{
    const auto it =
        std::ranges::find_if (categories(), [&name] (const Category& category) { return name == category.name; });
    return it != categories().end() ? &*it : nullptr;
}

struct Sound
{
    juce::String name;
    juce::File file;
    juce::var json;
};

[[nodiscard]] const std::vector<Sound>& sounds()
{
    static const auto all = []
    {
        std::vector<Sound> found;
        auto files = juce::File (DAWG_SOUNDS_DIR)
                         .findChildFiles (juce::File::findFiles, true, juce::String ("*") + soundExtension);
        files.sort();

        for (const auto& file : files)
            found.push_back ({ file.getFileNameWithoutExtension(), file, juce::JSON::parse (file) });

        return found;
    }();
    return all;
}

[[nodiscard]] juce::int64 samplesOf (double beats)
{
    constexpr double beatsPerSecond = 2.0;
    return std::llround (beats / beatsPerSecond * sampleRate);
}

// A controller held at one value while a clip plays: a clip controller key, and 0 to 1.
struct Held
{
    int controller = 0;
    double value = 0.0;
};

// One track with a device on it that plays some notes.
class Player final
{
public:
    Player (const juce::var& device, const std::vector<Hit>& hits, const std::vector<Held>& controllers = {})
    {
        m_project = applyCommand ({}, "addTrack", makeObject ({ { "device", device } }));
        const auto trackId = m_project.tracks[0]->id;
        m_project =
            apply (m_project, "addClip", { { "trackId", trackId }, { "start", 0 }, { "length", 64 * ticksPerBeat } });
        juce::Array<juce::var> notes;

        for (const auto& hit : hits)
        {
            const auto ticks = [] (double beats) { return static_cast<Ticks> (std::llround (beats * ticksPerBeat)); };
            auto note = noteArgs (ticks (hit.beat), ticks (hit.beats), hit.pitch);
            note.getDynamicObject()->setProperty ("velocity", hit.velocity);
            notes.add (note);
        }

        const auto clipId = m_project.tracks[0]->clips[0]->id;
        m_project = apply (m_project, "addNotes", { { "clipId", clipId }, { "notes", juce::var (notes) } });

        for (const auto& [controller, value] : controllers)
        {
            const juce::Array<juce::var> point { 0, value };
            const juce::Array<juce::var> points { juce::var (point) };
            m_project =
                apply (m_project, "setClipController",
                       { { "clipId", clipId }, { "controller", controller }, { "points", juce::var (points) } });
        }

        m_engine.setEngine (m_compiler.compile (m_project, spec));
        wavetable::Builder::shared().waitIdle();
        waitForGrainBuilds();
        m_engine.play();
    }

    // Stops the song and plays a key.
    void playStopped (double pitch, float velocity)
    {
        m_engine.stop();
        REQUIRE (m_engine.auditionNoteOn (m_project.tracks[0]->id, pitch, velocity) != 0);
    }

    // Turns one of the sound's controls all the way.
    void turn (size_t control, bool up)
    {
        const auto& track = *m_project.tracks[0];
        const auto box =
            std::ranges::find_if (track.graph.nodes, [] (const GraphNode& node) { return node.component != nullptr; });
        REQUIRE (box != track.graph.nodes.end());
        const auto& exposed = box->component->exposed.at (control);
        const auto* node = track.findNode (exposed.nodeId);
        REQUIRE (node != nullptr);
        const auto* type = NodeRegistry::builtin().find (node->type);
        REQUIRE (type != nullptr);
        const auto& range = type->params[static_cast<size_t> (type->indexOfParam (exposed.param))];
        m_project = apply (m_project, "setNodeParam",
                           { { "trackId", track.id },
                             { "nodeId", exposed.nodeId },
                             { "param", exposed.param },
                             { "value", up ? range.maxValue : range.minValue } });
        m_engine.setEngine (m_compiler.compile (m_project, spec));
    }

    [[nodiscard]] StereoBuffer next (double seconds)
    {
        return render (m_engine, static_cast<int> (std::llround (seconds * sampleRate)));
    }

private:
    Project m_project;
    GraphCompiler m_compiler;
    AudioEngine m_engine;
};

[[nodiscard]] juce::var deviceOf (const Sound& sound)
{
    return makeObject (
        { { "type", nodetype::component }, { "component", projectfile::migrateSavedComponent (sound.json) } });
}

[[nodiscard]] bool finite (const StereoBuffer& audio)
{
    const auto isFinite = [] (float sample) { return std::isfinite (sample); };
    return std::ranges::all_of (audio.left(), isFinite) && std::ranges::all_of (audio.right(), isFinite);
}

[[nodiscard]] float peakOf (const StereoBuffer& audio)
{
    float peak = 0.0f;

    for (const auto* channel : { &audio.left(), &audio.right() })
        for (const auto sample : *channel)
            peak = std::max (peak, std::abs (sample));

    return peak;
}

// How far one sound is from another, against how loud the other is: 0 for the same.
[[nodiscard]] double difference (const StereoBuffer& a, const StereoBuffer& b)
{
    double apart = 0.0;
    double level = 0.0;

    for (size_t i = 0; i < b.left().size(); ++i)
    {
        const auto distance = static_cast<double> (a.left()[i]) - static_cast<double> (b.left()[i]);
        apart += distance * distance;
        level += static_cast<double> (b.left()[i]) * static_cast<double> (b.left()[i]);
    }

    return std::sqrt (apart / std::max (level, 1.0e-12));
}

[[nodiscard]] double loudnessOf (const StereoBuffer& audio)
{
    LoudnessMeter meter;
    meter.prepare (sampleRate);
    meter.process ({ audio.left().data(), audio.right().data() }, audio.size());
    return meter.integratedLufs();
}

[[nodiscard]] StereoBuffer phraseOf (const juce::var& device, const Category& category)
{
    return Player (device, category.phrase).next (static_cast<double> (samplesOf (phraseBeats)) / sampleRate);
}

// Four notes at once, as hard as they go.
[[nodiscard]] StereoBuffer loudChord (const juce::var& device)
{
    std::vector<Hit> hits;

    for (const auto pitch : progression[2])
        hits.push_back ({ 0.0, 2.0, pitch, 1.0 });

    return Player (device, hits).next (1.0);
}

[[nodiscard]] double decibels (double gain)
{
    return 20.0 * std::log10 (std::max (gain, 1.0e-9));
}

// Whether a sound has a string in it: a loop as long as the note's period.
[[nodiscard]] bool hasString (const juce::var& value)
{
    constexpr int noteMode = 2;

    if (value["type"].toString() == nodetype::feedback)
        return static_cast<int> (value["params"]["mode"]) == noteMode;

    if (const auto* object = value.getDynamicObject())
        return std::ranges::any_of (object->getProperties(),
                                    [] (const auto& property) { return hasString (property.value); });

    if (const auto* list = value.getArray())
        return std::ranges::any_of (*list, [] (const juce::var& item) { return hasString (item); });

    return false;
}

// Whether a sound has an LFO that follows the tempo.
[[nodiscard]] bool hasSyncedLfo (const juce::var& value)
{
    if (value["type"].toString() == nodetype::lfo)
        return static_cast<double> (value["params"]["sync"]) > 0.5;

    if (const auto* object = value.getDynamicObject())
        return std::ranges::any_of (object->getProperties(),
                                    [] (const auto& property) { return hasSyncedLfo (property.value); });

    if (const auto* list = value.getArray())
        return std::ranges::any_of (*list, [] (const juce::var& item) { return hasSyncedLfo (item); });

    return false;
}

// How far from a key's pitch a sound is at a moment, in cents: from where 25 ms of it best repeat, within half an octave.
[[nodiscard]] double centsFrom (double key, const StereoBuffer& audio, double seconds)
{
    constexpr size_t window = 1200;
    const auto& samples = audio.left();
    const auto from = static_cast<size_t> (samplesOf (2.0 * seconds));
    const auto period = sampleRate / (440.0 * std::exp2 ((key - 69.0) / 12.0));

    const auto alike = [&] (size_t lag)
    {
        double product = 0.0;
        double here = 0.0;
        double there = 0.0;

        for (size_t i = from; i < from + window; ++i)
        {
            const auto a = static_cast<double> (samples[i]);
            const auto b = static_cast<double> (samples[i + lag]);
            product += a * b;
            here += a * a;
            there += b * b;
        }

        return product / std::sqrt (here * there + 1.0e-12);
    };

    auto best = static_cast<size_t> (period * 0.7);

    for (auto lag = best; lag < static_cast<size_t> (period * 1.4); ++lag)
        if (alike (lag) > alike (best))
            best = lag;

    const auto before = alike (best - 1);
    const auto after = alike (best + 1);
    const auto exact = static_cast<double> (best) + 0.5 * (before - after) / (before - 2.0 * alike (best) + after);
    return 1200.0 * std::log2 (period / exact);
}

constexpr double targetLufs = -18.0;
constexpr double lufsTolerance = 1.0;
constexpr double chordPeakDb = -1.0;
} // namespace

TEST_CASE ("stock sounds: what a file holds", "[sounds]")
{
    REQUIRE (! sounds().empty());

    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            REQUIRE (sound.json.isObject());
            CHECK (static_cast<int> (sound.json["version"]) >= 19);
            CHECK (static_cast<int> (sound.json["version"]) <= projectfile::version);

            // Its file and folder are its name and category, which is how it's found.
            const auto& about = sound.json["sound"];
            CHECK (sound.json["name"].toString() == sound.name);
            CHECK (about["category"].toString() == sound.file.getParentDirectory().getFileName());
            CHECK (categoryNamed (about["category"].toString()) != nullptr);
            CHECK (about["description"].toString().isNotEmpty());
            CHECK (about["effects"].isBool());

            const auto component = projectfile::componentFromVar (projectfile::migrateSavedComponent (sound.json));
            REQUIRE (component->inputs.size() == 1);
            REQUIRE (component->outputs.size() == 1);
            CHECK (isInstrument (*component));
            CHECK (component->name == sound.name);

            // Three or four controls, Tone first (SL7).
            REQUIRE (component->exposed.size() >= 3);
            CHECK (component->exposed.size() <= 4);
            CHECK (component->exposed.front().name == "Tone");

            // Only DAWg's own nodes, and nothing that belongs to a project or a track (SL1).
            int instruments = 0;
            forEachNode (
                component->graph,
                [&instruments] (const GraphNode& node, bool inVoice)
                {
                    INFO (node.type);
                    CHECK (NodeRegistry::builtin().find (node.type) != nullptr);
                    CHECK (! nodetype::isPlugin (node.type));
                    CHECK (node.type != nodetype::faust);
                    CHECK (node.type != nodetype::macros);
                    CHECK (node.fileId == 0);
                    CHECK (node.sampleZones.empty());

                    if (! inVoice && node.type == nodetype::voiceInstrument)
                        ++instruments;

                    if (node.voiceGraph == nullptr)
                        return;

                    // Nothing is left assigned to a slot without a cable.
                    for (const auto& inner : node.voiceGraph->nodes)
                        for (const auto& slot : inner.modulations)
                            CHECK (std::ranges::any_of (node.voiceGraph->connections, [&] (const Connection& c)
                                                        { return c.toNode == inner.id && c.toPort == slot.first; }));
                });
            CHECK (instruments == 1);
        }
    }
}

TEST_CASE ("stock sounds: every key plays, and harder is louder", "[sounds]")
{
    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            for (const auto pitch : { 36.0, 60.0, 84.0 })
            {
                INFO (pitch);
                const auto played = [&] (double velocity)
                { return Player (deviceOf (sound), { { 0.0, 0.5, pitch, velocity } }).next (0.5); };
                const auto soft = played (0.3);
                const auto hard = played (1.0);
                CHECK (finite (soft));
                CHECK (finite (hard));
                CHECK (decibels (peakOf (soft)) > -60.0);
                CHECK (loudnessOf (hard) > loudnessOf (soft) + 1.0);
            }
        }
    }
}

TEST_CASE ("stock sounds: a key wobbles the same while the song is stopped", "[sounds][stopped]")
{
    for (const auto& sound : sounds())
    {
        if (! hasSyncedLfo (sound.json))
            continue;

        DYNAMIC_SECTION (sound.name)
        {
            constexpr double velocity = 0.8;
            constexpr Hit hit { 0.0, 4.0, 48.0, velocity };
            const auto withSong = Player (deviceOf (sound), { hit }).next (1.0);

            // The same key as another note, by adding one far behind it: a sound with random parts differs from itself.
            const auto otherNote = Player (deviceOf (sound), { { 60.0, 1.0, 48.0 }, hit }).next (1.0);

            Player player (deviceOf (sound), {});
            player.playStopped (hit.pitch, static_cast<float> (velocity));
            const auto stopped = player.next (1.0);
            CHECK (finite (stopped));

            if (difference (otherNote, withSong) < 0.001)
                CHECK (difference (stopped, withSong) < 0.001);
        }
    }
}

TEST_CASE ("stock sounds: they answer pitch bend and the mod wheel", "[sounds]")
{
    constexpr int modWheel = 1;
    constexpr double seconds = 0.5;

    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            // The note starts after the controllers, which slide to their values when they change.
            const auto played = [&] (double pitch, const std::vector<Held>& controllers)
            { return Player (deviceOf (sound), { { 0.25, 1.0, pitch } }, controllers).next (seconds); };
            const auto plain = played (60.0, {});

            // Bent all the way it is the note two semitones away, but for a filter that follows the key.
            const auto up = played (60.0, { { controllerKeyPitchBend, 1.0 } });
            const auto down = played (60.0, { { controllerKeyPitchBend, 0.0 } });
            CHECK (difference (up, played (62.0, {})) < 0.3);
            CHECK (difference (down, played (58.0, {})) < 0.3);
            CHECK (difference (up, plain) > 0.5);

            CHECK (difference (played (60.0, { { modWheel, 1.0 } }), plain) > 0.05);
        }
    }
}

TEST_CASE ("stock sounds: a string starts at its own pitch", "[sounds]")
{
    // Not sliding there from another, whichever way that would be: C4 is in the middle.
    for (const auto& sound : sounds())
    {
        if (! hasString (sound.json))
            continue;

        DYNAMIC_SECTION (sound.name)
        {
            for (const auto key : { 45.0, 60.0, 72.0 })
            {
                const auto audio = Player (deviceOf (sound), { { 0.0, 1.0, key, 1.0 } }).next (0.5);
                INFO ("key " << key);
                CHECK (std::abs (centsFrom (key, audio, 0.01)) < 12.0);
                CHECK (std::abs (centsFrom (key, audio, 0.05)) < 12.0);
            }
        }
    }
}

TEST_CASE ("stock sounds: every control does something", "[sounds]")
{
    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            const auto component = projectfile::componentFromVar (projectfile::migrateSavedComponent (sound.json));
            const std::vector<Hit> hits { { 0.0, 1.0, 60.0 } };

            for (size_t i = 0; i < component->exposed.size(); ++i)
            {
                INFO (component->exposed[i].name);
                const auto turned = [&] (bool up)
                {
                    Player player (deviceOf (sound), hits);
                    player.turn (i, up);
                    return player.next (1.0);
                };
                const auto low = turned (false);
                const auto high = turned (true);
                CHECK (finite (low));
                CHECK (finite (high));
                CHECK (low.left() != high.left());
            }
        }
    }
}

TEST_CASE ("stock sounds: a note ends", "[sounds]")
{
    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            // Low notes ring the longest.
            Player player (deviceOf (sound), { { 0.0, 1.0, 36.0, 1.0 } });
            CHECK (finite (player.next (0.5 + 10.0)));
            CHECK (decibels (peakOf (player.next (0.25))) < -80.0);
        }
    }
}

TEST_CASE ("stock sounds: as loud as each other", "[sounds]")
{
    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            const auto* category = categoryNamed (sound.json["sound"]["category"].toString());
            REQUIRE (category != nullptr);
            const auto loudness = loudnessOf (phraseOf (deviceOf (sound), *category));
            INFO (loudness);
            CHECK (std::abs (loudness - targetLufs) <= lufsTolerance);
            CHECK (decibels (peakOf (loudChord (deviceOf (sound)))) < chordPeakDb);
        }
    }
}

TEST_CASE ("stock sounds: the same every time, without allocating", "[sounds][realtime]")
{
    for (const auto& sound : sounds())
    {
        DYNAMIC_SECTION (sound.name)
        {
            const std::vector<Hit> hits { { 0.0, 0.5, 48.0, 0.9 }, { 0.25, 0.5, 64.0, 0.6 } };
            Player first (deviceOf (sound), hits);
            Player second (deviceOf (sound), hits);
            const auto before = allocationViolationCount();
            const auto a = first.next (0.5);
            CHECK (allocationViolationCount() == before);
            const auto b = second.next (0.5);
            CHECK (a.left() == b.left());
            CHECK (a.right() == b.right());
        }
    }
}

// Not checks: how loud the instruments DAWg starts with are, to judge the target by, and what each sound costs with 16
// voices (SL9, SL10). Hidden: run with [.sound-bench], in a Release build.
TEST_CASE ("Stock sounds: loudness and cost", "[.sound-bench]")
{
    const auto report = [] (const juce::String& name, const juce::var& device, const Category& category)
    {
        std::vector<Hit> held;
        held.reserve (16);

        for (int i = 0; i < 16; ++i)
            held.push_back ({ 0.0, 16.0, 40.0 + 2.0 * i });

        Player player (device, held);
        std::ignore = player.next (0.25);
        constexpr double seconds = 4.0;
        const auto started = std::chrono::steady_clock::now();
        std::ignore = player.next (seconds);
        const auto took = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
        std::printf ("  %-22s %-11s %6.1f LUFS   chord peak %6.1f dBFS   %5.1f %% of a core\n", name.toRawUTF8(),
                     category.name, loudnessOf (phraseOf (device, category)), decibels (peakOf (loudChord (device))),
                     100.0 * took / seconds);
    };

    for (const auto* category : { "Keys", "Bass", "Leads" })
        for (const auto* type : { nodetype::voiceInstrument, nodetype::mpeSynth })
            report (type, makeObject ({ { "type", type } }), *categoryNamed (category));

    // The default kit: kick and snare with closed hats in eighths.
    Category beat { "Drums", {} };

    for (int i = 0; i < 16; ++i)
    {
        beat.phrase.push_back ({ 0.5 * i, 0.25, 42.0, 0.6 });

        if (i % 2 == 0)
            beat.phrase.push_back ({ 0.5 * i, 0.25, i % 4 == 0 ? 36.0 : 38.0, 0.8 });
    }

    report (nodetype::drumSynth, makeObject ({ { "type", nodetype::drumSynth } }), beat);

    for (const auto& sound : sounds())
        if (const auto* category = categoryNamed (sound.json["sound"]["category"].toString()))
            report (sound.name, deviceOf (sound), *category);
}
