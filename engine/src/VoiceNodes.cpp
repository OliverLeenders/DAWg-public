#include "dawg/BuiltinNodes.h"
#include "dawg/CompiledEngine.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Unison.h"
#include "dawg/VoiceAllocator.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

// The voice scope's node types (docs/design/phase12-voice-scope.md): the Voice Instrument, which owns a voice graph and
// plays it once per note (V8, V9), and the voice graph's fixed Voice Input and Voice Output, which the compiler
// handles itself (V1).

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> notesPort { { { PortType::events, "Notes" } } };
constexpr std::array<PortInfo, 1> audioPort { { { PortType::audio, "Audio" } } };
constexpr auto voiceInstrumentInputs = withModulationInputs (notesPort);

const NodeDescriptor voiceInputDescriptor { nodetype::voiceInput, "Voice Input", {}, notesPort, {}, false,
                                            NodeCategory::io };

const NodeDescriptor voiceOutputDescriptor { nodetype::voiceOutput, "Voice Output", audioPort, {}, {}, false,
                                             NodeCategory::io };

// A component's ports are its own (ComponentGraph), and it and its two fixed nodes are gone before the compiler plans.
const NodeDescriptor componentDescriptor { nodetype::component, "Component", {}, {}, {}, true, NodeCategory::effect };

const NodeDescriptor componentInputDescriptor {
    nodetype::componentInput, "Input", {}, {}, {}, false, NodeCategory::io
};

const NodeDescriptor componentOutputDescriptor { nodetype::componentOutput, "Output", {}, {}, {}, false,
                                                 NodeCategory::io };

// The Voice Input and Output never run: the compiler makes no step for them. Should one run anyway, it is silent.
class SilentVoiceNode final : public Node
{
public:
    explicit SilentVoiceNode (const NodeDescriptor& descriptor)
        : Node (descriptor)
    {
    }

    void prepare (const ProcessSpec& /*spec*/) override {}

    void process (const ProcessContext& context) noexcept override
    {
        for (const auto& out : context.audioOutputs)
            for (auto* channel : out)
                juce::FloatVectorOperations::clear (channel, context.numSamples);
    }
};

constexpr double fadeSeconds = 0.005;        // a stolen or choked voice fades out over 5 ms (V9)
constexpr double silenceSeconds = 0.05;      // a released voice ends after 50 ms of silence
constexpr double safetyTailSeconds = 10.0;   // or 10 s after its release, whatever it plays
constexpr float silenceThreshold = 3.16e-5f; // -90 dB

// A one-shot voice has no release to wait for (docs/design/drum-synth.md, DR20): it ends after a quarter of a second of
// silence, longer than the gaps between a clap's bursts, or a second if it was never heard, or half a minute after it
// started, whatever it plays.
constexpr double oneShotSilenceSeconds = 0.25;
constexpr double oneShotUnheardSeconds = 1.0;
constexpr double oneShotTailSeconds = 30.0;
constexpr size_t maxUnison = 8;
constexpr size_t controllerHeadroom = 16; // queue entries a controller event leaves free for note events

// How the instrument allocates (docs/design/voice-instrument-roadmap.md, A6).
constexpr std::array<const char*, 3> modeChoices { "Poly", "Mono", "Legato" };
constexpr std::array<const char*, 3> stealChoices { "Oldest", "Quietest", "Same note first" };
constexpr std::array<const char*, 2> glideModeChoices { "Always", "Legato only" };

constexpr std::array<ParamInfo, 9> voiceInstrumentParams { {
    { "voices", "Voices", 1.0f, static_cast<float> (VoiceAllocator::maxVoices),
      static_cast<float> (VoiceAllocator::numVoices), ParamKind::integer },
    { "mode", "Mode", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, modeChoices },
    { "steal", "Steal", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, stealChoices },
    { "glideMs", "Glide", 0.0f, 2000.0f, 0.0f, ParamKind::continuous, "ms", 200.0f },
    { "glideMode", "Glide mode", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, glideModeChoices },
    { "unison", "Unison", 1.0f, static_cast<float> (maxUnison), 1.0f, ParamKind::integer },
    { "unisonDetune", "Detune", 0.0f, 100.0f, 20.0f, ParamKind::continuous, "ct" },
    { "unisonSpread", "Spread", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "oneShot", "One-shot", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum VoiceInstrumentParam : size_t
{
    voicesParam,
    modeParam,
    stealParam,
    glideParam,
    glideModeParam,
    unisonParam,
    detuneParam,
    spreadParam,
    oneShotParam,
};

enum class VoiceMode
{
    poly,
    mono,
    legato,
};

const NodeDescriptor voiceInstrumentDescriptor { nodetype::voiceInstrument, "Voice Instrument",
                                                 voiceInstrumentInputs,     audioPort,
                                                 voiceInstrumentParams,     true,
                                                 NodeCategory::instrument };

// Plays a voice graph once per note (docs/design/phase12-voice-scope.md, V9). The VoiceAllocator decides which slot a
// note plays in; this node keeps each slot's sound: whether its program runs, its fade-out, a note waiting for that
// fade to end, and the events the slot has not played yet. Events arrive at block offsets; each slot renders its block
// in pieces split where its program starts, and where its fade ends.
//
// On the engine's track threads (ProcessContext::parallel), the slots with something to play render at the same time,
// each into its own buffer; their buffers are then added up in slot order, as the slots add up one after another,
// so the sum comes out the same to the bit. A voice graph with a node whose instances depend on each other's order
// (Node::runsVoicesInOrder()) always runs its slots one after another.
class VoiceInstrumentNode final : public Node
{
public:
    VoiceInstrumentNode()
        : Node (voiceInstrumentDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_maxBlockSize = spec.maxBlockSize;
        m_fadeSamples = std::max (1, static_cast<int> (std::lround (fadeSeconds * spec.sampleRate)));
        m_silenceSamples = static_cast<juce::int64> (std::llround (silenceSeconds * spec.sampleRate));
        m_safetySamples = static_cast<juce::int64> (std::llround (safetyTailSeconds * spec.sampleRate));
        m_oneShotSilence = static_cast<juce::int64> (std::llround (oneShotSilenceSeconds * spec.sampleRate));
        m_oneShotUnheard = static_cast<juce::int64> (std::llround (oneShotUnheardSeconds * spec.sampleRate));
        m_oneShotTail = static_cast<juce::int64> (std::llround (oneShotTailSeconds * spec.sampleRate));
        m_slotAudio.assign (m_slots.size() * 2 * static_cast<size_t> (std::max (m_maxBlockSize, 1)), 0.0f);
        reset();
    }

    void reset() noexcept override
    {
        m_voices.clear();

        for (auto& slot : m_slots)
            slot = Slot {};
        m_active.store (0);
        m_shownSlots.store (0);

        for (auto& state : m_states)
            state.store (0);
        m_controllers = {};
        m_lastPitch.reset();
        m_notesStarted = 0;
        m_monoCount = 0;
        m_heldCount = 0;
    }

    void process (const ProcessContext& context) noexcept override
    {
        for (const auto& out : context.audioOutputs)
            for (auto* channel : out)
                juce::FloatVectorOperations::clear (channel, context.numSamples);

        if (context.voice == nullptr || context.transport == nullptr || context.audioOutputs.empty())
            return;

        useVoiceCount (std::min (context.voice->count, VoiceAllocator::maxVoices));

        if (context.sequence != nullptr)
        {
            m_voices.adoptSequence (*context.sequence);
            endChokedVoices (0);
        }

        const auto wasOneShot = std::exchange (m_oneShot, params().get (oneShotParam) >= 0.5f);

        // The note-offs of the notes that sound were passed over, so no other will end them.
        if (wasOneShot && ! m_oneShot)
        {
            NoteEvent release;
            release.type = NoteEventType::releaseAll;
            handle (release);
        }

        if (context.eventsIn != nullptr)
            for (const auto& event : context.eventsIn->events())
                handle (event);

        const auto& out = context.audioOutputs[0];
        std::array<size_t, VoiceAllocator::maxVoices> playing {};
        size_t numPlaying = 0;

        for (size_t i = 0; i < m_count; ++i)
            if (m_slots[i].running || m_slots[i].starting)
                playing[numPlaying++] = i;
            else
                m_peaks[i] = render (i, context, { out[0], out[1] }); // plays nothing; skips its events

        if (context.parallel != nullptr && numPlaying > 1 && ! m_slotAudio.empty()
            && ! runsInOrder (context.voice->slots[0]))
        {
            renderAtOnce (context, std::span (playing).first (numPlaying));
        }
        else
        {
            for (const auto i : std::span (playing).first (numPlaying))
                m_peaks[i] = render (i, context, { out[0], out[1] });
        }

        int active = 0;

        for (size_t i = 0; i < m_count; ++i)
        {
            if (m_slots[i].freeing)
            {
                m_slots[i].freeing = false;
                m_voices.free (i);
            }

            finishBlock (i, context.numSamples, m_peaks[i]);
            m_voices.setLevel (i, m_peaks[i]);
            const auto state = m_voices.voices()[i].state;
            active += state != VoiceState::free ? 1 : 0;
            m_states[i].store (static_cast<std::uint8_t> (state), std::memory_order_relaxed);
        }

        m_active.store (active);
        m_shownSlots.store (static_cast<int> (m_count), std::memory_order_relaxed);

        // Bypassed, it's muted like any instrument; its notes go on, so unbypassing joins them where they are.
        if (m_bypassed.load())
            for (const auto& port : context.audioOutputs)
                for (auto* channel : port)
                    juce::FloatVectorOperations::clear (channel, context.numSamples);
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    [[nodiscard]] juce::var meters() const override
    {
        juce::var result (new juce::DynamicObject());
        result.getDynamicObject()->setProperty ("voices", m_active.load());

        // Each voice's state, for the panel's voice lights (docs/ui-review-2026-12-14.md, 1.3): 0 free, 1 held,
        // 2 releasing, 3 choking (its note was choked or its voice stolen).
        juce::Array<juce::var> states;
        const auto shown = std::min (static_cast<size_t> (std::max (m_shownSlots.load (std::memory_order_relaxed), 0)),
                                     m_states.size());

        for (size_t i = 0; i < shown; ++i)
            states.add (static_cast<int> (m_states[i].load (std::memory_order_relaxed)));

        result.getDynamicObject()->setProperty ("states", states);
        return result;
    }

private:
    static constexpr size_t queueCapacity = 64;

    struct Slot
    {
        bool running = false;            // the slot's program plays
        bool fading = false;             // its output fades out, ending at fadeEnd
        int fadeEnd = 0;                 // block offset (may lie beyond the block)
        bool starting = false;           // a note waits to start at startAt, after the fade if there is one
        ObjectId noteId = 0;             // the note that starts or plays, which seeds the nodes' random sources
        int startAt = 0;                 // block offset (may lie beyond the block)
        juce::int64 releasedSamples = 0; // since its note was released, or started if it is a one-shot
        juce::int64 silentSamples = 0;   // since its output last rose above the threshold
        bool heard = false;              // it has been above the threshold
        std::array<NoteEvent, queueCapacity> queue {}; // events not played yet, by offset (may lie beyond the block)
        size_t queued = 0;
        size_t played = 0;     // queue entries already handed to the program
        bool freeing = false;  // its voice is freed when the block's slots are done (they may render at once)
        float gainLeft = 1.0f; // its place in the unison: its pan and share of the level (A6)
        float gainRight = 1.0f;

        // The same, and its VoiceSlotInfo, for the note that waits to start: the note fading out keeps its own.
        float nextGainLeft = 1.0f;
        float nextGainRight = 1.0f;
        VoiceSlotInfo nextInfo;
    };

    // Inserts an event after those at the same offset or earlier. A full queue drops it.
    static void enqueue (Slot& slot, NoteEvent event, int offset) noexcept
    {
        if (slot.queued == slot.queue.size())
            return;

        event.sampleOffset = offset;
        auto at = slot.queued;

        while (at > slot.played && slot.queue[at - 1].sampleOffset > offset)
        {
            slot.queue[at] = slot.queue[at - 1];
            --at;
        }

        slot.queue[at] = event;
        ++slot.queued;
    }

    // An event for a slot's note plays at its time, or when the note starts if that is later.
    static void route (Slot& slot, const NoteEvent& event) noexcept
    {
        enqueue (slot, event, slot.starting ? std::max (event.sampleOffset, slot.startAt) : event.sampleOffset);
    }

    // Drops a note that waits to start, with its events.
    static void cancelStart (Slot& slot) noexcept
    {
        if (! slot.starting)
            return;

        auto kept = slot.played;

        for (auto i = slot.played; i < slot.queued; ++i)
            if (slot.queue[i].sampleOffset < slot.startAt)
                slot.queue[kept++] = slot.queue[i];

        slot.queued = kept;
        slot.starting = false;
    }

    void startFade (Slot& slot, int offset) const noexcept
    {
        if (! slot.fading)
        {
            slot.fading = true;
            slot.fadeEnd = offset + m_fadeSamples;
        }
    }

    // Voices past a new count stop at once; their programs are gone with the recompile (A6).
    void useVoiceCount (size_t count) noexcept
    {
        if (count == m_count)
            return;

        m_voices.setVoiceCount (count);

        for (auto i = count; i < m_slots.size(); ++i)
            m_slots[i] = Slot {};

        m_count = count;
        m_monoCount = 0;
        m_heldCount = 0;
    }

    [[nodiscard]] VoiceMode mode() const noexcept
    {
        return static_cast<VoiceMode> (std::clamp (static_cast<int> (std::lround (params().get (modeParam))), 0, 2));
    }

    [[nodiscard]] StealPolicy stealPolicy() const noexcept
    {
        switch (std::lround (params().get (stealParam)))
        {
            case 1:
                return StealPolicy::quietest;
            case 2:
                return StealPolicy::sameNoteFirst;
            default:
                return StealPolicy::releasedFirst;
        }
    }

    // A note-on: it starts in as many slots as Unison says (A6), each now or after the slot's current sound has faded
    // (a stolen voice). Returns how many, with the slots in `started`.
    size_t startNote (const NoteEvent& event, std::span<size_t, maxUnison> started) noexcept
    {
        if (event.note == nullptr)
            return 0;

        const auto voices = m_voices.voices();
        const auto anyHeld =
            std::ranges::any_of (voices, [] (const Voice& voice) { return voice.state == VoiceState::held; });
        const auto unison = static_cast<size_t> (
            std::clamp (static_cast<int> (std::lround (params().get (unisonParam))), 1, static_cast<int> (maxUnison)));
        m_voices.setStealPolicy (stealPolicy());
        const auto count = m_voices.startMany (event, std::span (started).first (unison));

        // A glide starts from the last note played: always, or only when another note is still held (A6).
        const auto glideSeconds = static_cast<double> (std::max (0.0f, params().get (glideParam))) / 1000.0;
        const auto legatoOnly = params().get (glideModeParam) >= 0.5f;
        const auto glides = glideSeconds > 0.0 && m_lastPitch.has_value() && (! legatoOnly || anyHeld);
        const auto detune = static_cast<double> (params().get (detuneParam)) / 100.0; // semitones, outermost apart
        const auto spread = std::clamp (params().get (spreadParam) / 100.0f, 0.0f, 1.0f);
        const auto level = 1.0f / std::sqrt (static_cast<float> (count));
        // -1 for the first copy to 1 for the last, 0 alone.
        const auto position = [count] (size_t k)
        { return count > 1 ? 2.0 * static_cast<double> (k) / static_cast<double> (count - 1) - 1.0 : 0.0; };

        for (size_t k = 0; k < count; ++k)
        {
            const auto index = started[k];
            const auto pan = spread * static_cast<float> (position (unisonPlace (k, count)));

            auto& slot = m_slots[index];
            auto& info = slot.nextInfo;
            info.controllers = m_controllers;
            info.slotIndex = static_cast<int> (index);
            info.slotCount = static_cast<int> (m_count);
            info.noteNumber = m_notesStarted;
            info.unisonIndex = static_cast<int> (k);
            info.unisonCount = static_cast<int> (count);
            info.detune = detune * position (k) / 2.0;
            info.glideSeconds = glideSeconds;
            info.glideLegatoOnly = legatoOnly;
            info.glideFrom = glides ? m_lastPitch : std::nullopt;

            cancelStart (slot);

            if (slot.running)
                startFade (slot, event.sampleOffset);

            slot.starting = true;
            slot.noteId = event.noteId;
            slot.startAt = slot.fading ? std::max (event.sampleOffset, slot.fadeEnd) : event.sampleOffset;
            slot.nextGainLeft = level * std::min (1.0f, 1.0f - pan);
            slot.nextGainRight = level * std::min (1.0f, 1.0f + pan);

            // A note starting while the pedal is down is sustained from the start.
            if (m_voices.sustainDown())
            {
                NoteEvent pedal;
                pedal.type = NoteEventType::sustain;
                pedal.value = 1.0f;
                enqueue (slot, pedal, slot.startAt);
            }

            auto start = event;
            start.type = NoteEventType::noteOn;
            start.onset = NoteOnset::normal;
            enqueue (slot, start, slot.startAt);
        }

        m_lastPitch = event.note->pitch;
        ++m_notesStarted;
        return count;
    }

    void startNote (const NoteEvent& event) noexcept
    {
        std::array<size_t, maxUnison> started {};
        std::ignore = startNote (event, started);
    }

    // Mono and Legato (A6): every note plays in one voice (as many slots as Unison). A note while that voice sounds goes
    // on in it: in Mono its envelopes start again, in Legato they don't while another note is held. Note Expression in
    // the voice follows the newest held note, and goes back to an older one when the newest is released.
    void playMono (const NoteEvent& event, VoiceMode mode) noexcept
    {
        if (event.note == nullptr)
            return;

        if (! monoSounding())
        {
            std::array<size_t, maxUnison> started {};
            m_monoCount = startNote (event, started);
            std::ranges::copy (started, m_mono.begin());
            m_heldCount = 0;
            hold (event.noteId);
            return;
        }

        auto note = event;
        note.type = NoteEventType::noteOn;
        note.onset = mode == VoiceMode::legato && m_heldCount > 0 ? NoteOnset::tied : NoteOnset::retrigger;

        for (const auto index : monoSlots())
        {
            auto& slot = m_slots[index];
            (slot.starting ? slot.nextInfo : m_infos[index]).noteNumber = m_notesStarted;
            route (slot, note);
            m_voices.retake (index, event);
        }

        m_lastPitch = event.note->pitch;
        ++m_notesStarted;
        hold (event.noteId);
    }

    [[nodiscard]] std::span<const size_t> monoSlots() const noexcept { return std::span (m_mono).first (m_monoCount); }

    // Whether the mono voice still sounds, held or in its release, so that a new note goes on in it.
    [[nodiscard]] bool monoSounding() const noexcept
    {
        if (m_monoCount == 0)
            return false;

        const auto voices = m_voices.voices();
        const auto index = m_mono[0];

        return index < voices.size()
               && (voices[index].state == VoiceState::held || voices[index].state == VoiceState::releasing)
               && (m_slots[index].running || m_slots[index].starting);
    }

    void hold (ObjectId noteId) noexcept
    {
        if (m_heldCount < m_held.size())
            m_held[m_heldCount++] = noteId;
    }

    // Takes a note off the mono voice's held notes; returns whether it was one.
    bool unhold (ObjectId noteId) noexcept
    {
        const auto held = std::span (m_held).first (m_heldCount);
        const auto it = std::ranges::find (held, noteId);

        if (it == held.end())
            return false;

        std::copy (it + 1, held.end(), it);
        --m_heldCount;
        return true;
    }

    [[nodiscard]] bool monoHolds (ObjectId noteId) const noexcept
    {
        const auto held = std::span (m_held).first (m_heldCount);
        return std::ranges::find (held, noteId) != held.end();
    }

    // A note-off, choke or expression for a note the mono voice plays: the voice's program hears it; the voice ends only
    // when its last held note does.
    void handleMono (const NoteEvent& event) noexcept
    {
        for (const auto index : monoSlots())
            route (m_slots[index], event);

        if (event.type == NoteEventType::expression || ! unhold (event.noteId) || m_heldCount > 0)
            return;

        for (const auto index : monoSlots())
        {
            auto end = event;
            end.noteId = m_voices.voices()[index].noteId;
            std::ignore = m_voices.handle (end);
        }

        endChokedVoices (event.sampleOffset);
    }

    void routeToAll (const NoteEvent& event) noexcept
    {
        const auto voices = m_voices.voices();

        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i].state != VoiceState::free)
                route (m_slots[i], event);
    }

    // A linked note goes on in the voices of the note it continues (several with Unison). Returns whether the allocator has still to hear of it.
    [[nodiscard]] bool continueAs (const NoteEvent& event) noexcept
    {
        // A linked note in the mono voice takes the place of the note it continues.
        if (monoHolds (event.fromNoteId) && monoSounding())
        {
            for (const auto index : monoSlots())
            {
                route (m_slots[index], event);
                m_voices.retake (index, event);
            }

            std::ignore = unhold (event.fromNoteId);
            hold (event.noteId);
            return false;
        }

        // The voices' programs go on as the new note; with no voice to continue, the note starts as usual.
        const auto voices = m_voices.voices();
        auto continued = false;

        for (size_t i = 0; i < voices.size(); ++i)
        {
            if (voices[i].state != VoiceState::held || voices[i].noteId != event.fromNoteId)
                continue;

            route (m_slots[i], event);
            continued = true;
        }

        if (! continued)
        {
            auto start = event;
            start.type = NoteEventType::noteOn;
            startNote (start);
            return false;
        }

        return true;
    }

    void handle (const NoteEvent& event) noexcept
    {
        // DR20: how long a one-shot's note is held changes nothing.
        if (m_oneShot
            && (event.type == NoteEventType::noteOff || event.type == NoteEventType::releaseAll
                || event.type == NoteEventType::sustain))
            return;

        switch (event.type)
        {
            case NoteEventType::noteOn:
                if (const auto voiceMode = mode(); voiceMode != VoiceMode::poly)
                    playMono (event, voiceMode);
                else
                    startNote (event);
                return;

            case NoteEventType::legato:
                if (! continueAs (event))
                    return;

                break;

            case NoteEventType::noteOff:
            case NoteEventType::choke:
            case NoteEventType::expression:
            {
                if (monoHolds (event.noteId))
                {
                    handleMono (event);
                    return;
                }

                const auto voices = m_voices.voices();

                for (size_t i = 0; i < voices.size(); ++i)
                    if (voices[i].state != VoiceState::free && voices[i].noteId == event.noteId)
                        route (m_slots[i], event);

                break;
            }

            case NoteEventType::sustain:
            case NoteEventType::releaseAll:
            case NoteEventType::chokeAll:
            {
                if (event.type != NoteEventType::sustain)
                    m_heldCount = 0;

                routeToAll (event);

                break;
            }

            case NoteEventType::sourceChanged:
            {
                // The voices' programs see a choke; the allocator forgets the notes.
                auto choke = event;
                choke.type = NoteEventType::chokeAll;
                m_heldCount = 0;
                routeToAll (choke);

                break;
            }

            case NoteEventType::controller:
            {
                // Every voice hears it, and one that starts later starts from its last value (A4).
                if (event.lane >= 0 && event.lane < numControllers)
                    m_controllers[static_cast<size_t> (event.lane)] = event.value;

                const auto voices = m_voices.voices();

                for (size_t i = 0; i < voices.size(); ++i)
                    if (voices[i].state != VoiceState::free && m_slots[i].queued + controllerHeadroom < queueCapacity)
                        route (m_slots[i], event);

                return;
            }
        }

        std::ignore = m_voices.handle (event);
        endChokedVoices (event.sampleOffset);
    }

    // Choked voices fade out; one choked before it started never starts.
    void endChokedVoices (int offset) noexcept
    {
        const auto voices = m_voices.voices();

        for (size_t i = 0; i < voices.size(); ++i)
        {
            if (voices[i].state != VoiceState::choking)
                continue;

            auto& slot = m_slots[i];
            cancelStart (slot);

            if (slot.running)
                startFade (slot, offset);
            else
                m_voices.free (i);
        }
    }

    // Whether the slots have to run one after another. Every slot has the same nodes, so one tells.
    [[nodiscard]] static bool runsInOrder (const CompiledVoiceSlot& slot) noexcept
    {
        return std::ranges::any_of (slot.nodes, [] (const Node* node) { return node->runsVoicesInOrder(); });
    }

    // What each slot rendering at once needs: the context and the slots, by piece index.
    struct AtOnce
    {
        VoiceInstrumentNode* node = nullptr;
        const ProcessContext* context = nullptr;
        std::span<const size_t> slots;
    };

    [[nodiscard]] std::array<float*, 2> slotAudio (size_t index) noexcept
    {
        const auto length = static_cast<size_t> (m_maxBlockSize);
        auto* first = m_slotAudio.data() + index * 2 * length;
        return { first, first + length };
    }

    // Renders the playing slots at the same time, each into its own buffer, then adds the buffers to the output in
    // slot order. Touches nothing the slots share: freeing a voice waits until they are all done.
    void renderAtOnce (const ProcessContext& context, std::span<const size_t> slots) noexcept
    {
        AtOnce atOnce { this, &context, slots };

        context.parallel->forEach (
            slots.size(),
            [] (void* data, size_t piece) noexcept
            {
                const auto& work = *static_cast<const AtOnce*> (data);
                const auto index = work.slots[piece];
                const auto audio = work.node->slotAudio (index);

                for (auto* channel : audio)
                    juce::FloatVectorOperations::clear (channel, work.context->numSamples);

                work.node->m_peaks[index] = work.node->render (index, *work.context, audio);
            },
            &atOnce);

        const auto& out = context.audioOutputs[0];

        for (const auto index : slots)
        {
            const auto audio = slotAudio (index);

            for (size_t ch = 0; ch < out.size(); ++ch)
                if (out[ch] != nullptr && context.voice->slots[index].output[ch] != nullptr)
                    juce::FloatVectorOperations::add (out[ch], audio[ch], context.numSamples);
        }
    }

    // Renders one slot's block, adding it into `destination`. Returns its output's peak.
    float render (size_t index, const ProcessContext& context, std::array<float*, 2> destination) noexcept
    {
        auto& slot = m_slots[index];
        const auto numSamples = context.numSamples;
        float peak = 0.0f;
        int position = 0;

        while (true)
        {
            if (slot.fading && slot.fadeEnd <= position)
            {
                slot.fading = false;
                slot.running = false;

                if (! slot.starting)
                    slot.freeing = true;
            }

            if (slot.starting && ! slot.fading && slot.startAt <= position)
                begin (index, *context.voice);

            if (position >= numSamples)
                return peak;

            // The next piece ends where the fade ends or the waiting note starts, both later than here.
            auto end = numSamples;

            if (slot.fading)
                end = std::min (end, slot.fadeEnd);
            else if (slot.starting)
                end = std::min (end, slot.startAt);

            if (slot.running)
                peak = std::max (peak, run (index, context, destination, position, end));
            else
                skipEvents (slot, end);

            position = end;
        }
    }

    // A note starts in a slot: its nodes start from their prepared state (V9).
    void begin (size_t index, const CompiledVoice& voice) noexcept
    {
        auto& slot = m_slots[index];
        m_infos[index] = slot.nextInfo;
        slot.gainLeft = slot.nextGainLeft;
        slot.gainRight = slot.nextGainRight;

        for (auto* node : voice.slots[index].nodes)
        {
            node->seedForNote (slot.noteId);
            node->reset();
        }

        slot.starting = false;
        slot.running = true;
        slot.releasedSamples = 0;
        slot.silentSamples = 0;
        slot.heard = false;
    }

    static void skipEvents (Slot& slot, int end) noexcept
    {
        while (slot.played < slot.queued && slot.queue[slot.played].sampleOffset < end)
            ++slot.played;
    }

    // Runs a slot's program over [from, to) of the block and adds its output. Returns the output's peak.
    float run (size_t index, const ProcessContext& context, std::array<float*, 2> into, int from, int to) noexcept
    {
        auto& slot = m_slots[index];
        const auto& program = context.voice->slots[index];

        if (program.inputEvents >= 0)
        {
            auto& events = program.eventBuffers[static_cast<size_t> (program.inputEvents)];
            events.clear();

            for (; slot.played < slot.queued && slot.queue[slot.played].sampleOffset < to; ++slot.played)
            {
                auto event = slot.queue[slot.played];
                event.sampleOffset = std::max (0, event.sampleOffset - from);
                std::ignore = events.add (event);
            }
        }
        else
        {
            skipEvents (slot, to);
        }

        const auto numSamples = to - from;
        const auto& outer = *context.transport;
        const auto tickAt = [&] (int sample)
        {
            return outer.startTick
                   + (outer.endTick - outer.startTick) * static_cast<double> (sample) / context.numSamples;
        };

        auto transport = outer;
        transport.startTick = tickAt (from);
        transport.endTick = tickAt (to);
        transport.startSample += from;

        if (from > 0)
            transport.started = transport.stopped = transport.jumped = transport.looped = false;

        ProcessContext base;
        base.numSamples = numSamples;
        base.transport = &transport;
        base.sequence = context.sequence;
        base.voiceInfo = &m_infos[index];
        runSteps (program.steps, program.eventBuffers.get(), base, 0, m_maxBlockSize);

        float peak = 0.0f;
        for (size_t ch = 0; ch < into.size(); ++ch)
        {
            const auto* source = program.output[ch];

            if (source == nullptr || into[ch] == nullptr)
                continue;

            auto* destination = into[ch] + from;
            const auto pan = ch == 0 ? slot.gainLeft : slot.gainRight;

            for (int s = 0; s < numSamples; ++s)
            {
                const auto gain = pan
                                  * (slot.fading ? std::clamp (static_cast<float> (slot.fadeEnd - (from + s))
                                                                   / static_cast<float> (m_fadeSamples),
                                                               0.0f, 1.0f)
                                                 : 1.0f);
                const auto sample = source[s] * gain;
                destination[s] += sample;
                peak = std::max (peak, std::abs (sample));
            }
        }

        return peak;
    }

    // Carries a slot's state into the next block, and ends a released voice once it is silent (V9).
    void finishBlock (size_t index, int numSamples, float peak) noexcept
    {
        auto& slot = m_slots[index];
        auto kept = size_t { 0 };

        for (auto i = slot.played; i < slot.queued; ++i)
        {
            slot.queue[kept] = slot.queue[i];
            slot.queue[kept++].sampleOffset -= numSamples;
        }

        slot.queued = kept;
        slot.played = 0;
        slot.fadeEnd -= numSamples;
        slot.startAt -= numSamples;

        if (! slot.running || slot.fading || (! m_oneShot && m_voices.voices()[index].state != VoiceState::releasing))
            return;

        slot.releasedSamples += numSamples;
        slot.silentSamples = peak < silenceThreshold ? slot.silentSamples + numSamples : 0;
        slot.heard = slot.heard || peak >= silenceThreshold;
        const auto oneShotSilence = slot.heard ? m_oneShotSilence : m_oneShotUnheard;

        if (slot.silentSamples >= (m_oneShot ? oneShotSilence : m_silenceSamples))
        {
            slot.running = false;
            m_voices.free (index);
        }
        else if (slot.releasedSamples >= (m_oneShot ? m_oneShotTail : m_safetySamples))
        {
            startFade (slot, 0);
        }
    }

    VoiceAllocator m_voices { StealPolicy::releasedFirst };
    std::array<Slot, VoiceAllocator::maxVoices> m_slots {};
    std::array<float, VoiceAllocator::maxVoices> m_peaks {};
    std::array<VoiceSlotInfo, VoiceAllocator::maxVoices> m_infos {};
    size_t m_count = VoiceAllocator::numVoices;         // the compiled slots
    std::array<float, numControllers> m_controllers {}; // every controller's last value (A4)
    std::optional<double> m_lastPitch;                  // the last note started, which a glide starts from (A6)
    juce::uint32 m_notesStarted = 0;                    // notes started since reset, for a round robin (B5)
    std::array<size_t, maxUnison> m_mono {};            // Mono and Legato: the voice's slots
    size_t m_monoCount = 0;
    std::array<ObjectId, VoiceAllocator::maxVoices> m_held {}; // and the notes it holds, oldest first
    size_t m_heldCount = 0;
    std::vector<float> m_slotAudio; // each slot's two channels, for slots rendering at once
    int m_maxBlockSize = 0;
    int m_fadeSamples = 1;
    juce::int64 m_silenceSamples = 0;
    juce::int64 m_safetySamples = 0;
    juce::int64 m_oneShotSilence = 0;
    juce::int64 m_oneShotUnheard = 0;
    juce::int64 m_oneShotTail = 0;
    bool m_oneShot = false; // as of this block
    std::atomic<int> m_active { 0 };
    std::atomic<int> m_shownSlots { 0 };                                          // the slots m_states covers
    std::array<std::atomic<std::uint8_t>, VoiceAllocator::maxVoices> m_states {}; // each slot's VoiceState
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerVoiceNodes (NodeRegistry& registry)
{
    registry.add (voiceInstrumentDescriptor, [] { return std::make_unique<VoiceInstrumentNode>(); });

    for (const auto* descriptor : { &voiceInputDescriptor, &voiceOutputDescriptor, &componentDescriptor,
                                    &componentInputDescriptor, &componentOutputDescriptor })
        registry.add (*descriptor, [descriptor] { return std::make_unique<SilentVoiceNode> (*descriptor); });
}

} // namespace dawg
