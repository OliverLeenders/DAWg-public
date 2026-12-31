#include "dawg/BuiltinNodes.h"
#include "dawg/EnvelopeHandle.h"
#include "dawg/FastMath.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Realtime.h"
#include "dawg/VoiceAllocator.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <span>
#include <vector>

// Modulation sources (docs/design/modulation.md): a MIDI/audio-triggered ADSR and Stages, a free or tempo-synced LFO with an
// editable one-cycle shape, and Note Expression (docs/design/phase12-voice-scope.md, V2). All are monophonic per
// track; the voice scope runs them per note.

namespace dawg
{

namespace
{
constexpr double triggerThreshold = 0.01;
constexpr float minRateMs = 1.0f;
constexpr double msPerSecond = 1000.0;
constexpr float toggleThreshold = 0.5f;
constexpr size_t maxHeldNotes = 128;

constexpr std::array<const char*, 3> lfoZeroChoices { "0%", "50%", "100%" };

constexpr float quarterNoteCycle = 13.0f; // "1/4", the default

// The synced cycle, whose note lengths go from short to long, so modulation can move it in whole steps: three of them
// double or halve a length (docs/design/modern-bass.md, MB8).
[[nodiscard]] constexpr ParamInfo lfoCycleInfo()
{
    ParamInfo info { "cycle",          "Cycle",           0.0f, static_cast<float> (lfoCycleChoices.size() - 1),
                     quarterNoteCycle, ParamKind::choice, "",   0.0f,
                     lfoCycleChoices };
    info.ordered = true;
    return info;
}

constexpr std::array<const char*, 2> lfoModeChoices { "Loop", "Envelope" };

// Envelope mode (docs/design/voice-instrument-roadmap.md, B6) plays the shape once from each trigger, taking the rate or
// synced cycle as its length, and holds at Sustain (a position in the shape) while the gate is held; let go, it plays
// on to the end and holds there. At 100 % it plays through and holds the end. Delay and Fade (B7) bring the output in
// after each note-on or trigger: silent (at its zero position) for the delay, then rising to full depth over the fade.
constexpr std::array<ParamInfo, 10> lfoParams { {
    { "sync", "Tempo sync", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "rateMs", "Rate", minRateMs, 10000.0f, 500.0f, ParamKind::continuous, "ms", 500.0f },
    lfoCycleInfo(),
    { "retrigger", "Retrigger", 0.0f, 1.0f, 1.0f, ParamKind::toggle },
    { "phase", "Phase", 0.0f, 1.0f, 0.0f, ParamKind::continuous, "cycles" },
    { "zero", "Zero", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, lfoZeroChoices },
    { "mode", "Mode", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, lfoModeChoices },
    { "sustain", "Sustain", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "delayMs", "Delay", 0.0f, 10000.0f, 0.0f, ParamKind::continuous, "ms", 500.0f },
    { "fadeMs", "Fade", 0.0f, 10000.0f, 0.0f, ParamKind::continuous, "ms", 500.0f },
} };

enum LfoParam : size_t
{
    syncParam,
    rateParam,
    cycleParam,
    retriggerParam,
    phaseParam,
    zeroParam,
    lfoModeParam,
    lfoSustainParam,
    lfoDelayParam,
    lfoFadeParam,
};

// Its modulation slots come after the notes and the trigger, so another source can move its Cycle or Rate.
constexpr auto lfoInputs = withModulationInputs (modulationSourceInputs);

const NodeDescriptor lfoDescriptor { nodetype::lfo,        "LFO", lfoInputs, modulationOutput, lfoParams, true,
                                     NodeCategory::utility };

// Attack, decay and release are each a free curve segment (CurveShape::free): a cubic Bezier whose handles point at
// its tension point, which sits anywhere in the rectangle between the segment's ends. The handle's time and level are
// percentages across that rectangle; 50 % and 50 % is a straight line. Delay waits before the attack, Hold stays at the
// top before the decay, and Loop goes back from the end of the decay to the attack while the gate is held
// (docs/design/voice-instrument-roadmap.md, B6).
//
// Decay and Release reach a minute, for strings and keys that ring on (docs/design/modulation.md, M9). Their middle keeps
// the knob's curve below 10 s what it was when they ended there, so version 18 projects convert exactly
// (migrateVersion18Times).
constexpr std::array<ParamInfo, 14> adsrParams { {
    { "attackMs", "Attack", 0.0f, 10000.0f, 5.0f, ParamKind::continuous, "ms", 100.0f },
    { "decayMs", "Decay", 0.0f, 60000.0f, 100.0f, ParamKind::continuous, "ms", 1263.5f },
    { "sustain", "Sustain", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },
    { "releaseMs", "Release", 0.0f, 60000.0f, 200.0f, ParamKind::continuous, "ms", 1263.5f },
    { "attackHandleTime", "Attack handle time", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "attackHandleLevel", "Attack handle level", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "decayHandleTime", "Decay handle time", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "decayHandleLevel", "Decay handle level", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "releaseHandleTime", "Release handle time", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "releaseHandleLevel", "Release handle level", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "delayMs", "Delay", 0.0f, 10000.0f, 0.0f, ParamKind::continuous, "ms", 500.0f },
    { "holdMs", "Hold", 0.0f, 10000.0f, 0.0f, ParamKind::continuous, "ms", 500.0f },
    { "loop", "Loop", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "constantRate", "Constant-rate release", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum AdsrParam : size_t
{
    attackParam,
    decayParam,
    sustainParam,
    releaseParam,
    attackHandleTimeParam,
    attackHandleLevelParam,
    decayHandleTimeParam,
    decayHandleLevelParam,
    releaseHandleTimeParam,
    releaseHandleLevelParam,
    delayParam,
    holdParam,
    loopParam,
    constantRateParam,
};

// An ADSR segment's handle (dawg/EnvelopeHandle.h).
using AdsrHandle = EnvelopeHandle;

[[nodiscard]] AdsrHandle adsrHandle (const ParamBlock& params, size_t timeParam, size_t levelParam) noexcept
{
    return { std::clamp (params.get (timeParam) / 100.0f, 0.0f, 1.0f),
             std::clamp (params.get (levelParam) / 100.0f, 0.0f, 1.0f) };
}

// The ADSR's own parameters can be modulated (docs/design/modulation.md, M8): after its two inputs comes the pool every
// effect has.
constexpr auto adsrInputs = withModulationInputs (modulationSourceInputs);

const NodeDescriptor adsrDescriptor { nodetype::adsr, "ADSR", adsrInputs,           modulationOutput,
                                      adsrParams,     true,   NodeCategory::utility };

// Stages (docs/design/sound-nodes.md, ND1, ND2): four levels and four times, as an FM synth's operator has. A note starts
// at Level 4, goes to Levels 1, 2 and 3, holds the third while the gate is held, and goes back to Level 4 in the fourth
// time. Speed makes them all faster or slower; its modulation span lets a full depth of Note Expression's Pitch double the
// speed with every octave, as the oscillator's Pitch follows it.
constexpr std::array<const char*, 2> stagesCurveChoices { "Linear", "Decibels" };

constexpr float stagesSpeedSpan = 20.0f; // octaves for a full-scale signal: 12 of the pitch's 240 semitones give one

constexpr std::array<ParamInfo, 12> stagesParams { {
    { "level1", "Level 1", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "level2", "Level 2", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },
    { "level3", "Level 3", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "level4", "Level 4", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "time1Ms", "Time 1", 0.0f, 60000.0f, 5.0f, ParamKind::continuous, "ms", 1263.5f },
    { "time2Ms", "Time 2", 0.0f, 60000.0f, 300.0f, ParamKind::continuous, "ms", 1263.5f },
    { "time3Ms", "Time 3", 0.0f, 60000.0f, 1000.0f, ParamKind::continuous, "ms", 1263.5f },
    { "time4Ms", "Time 4", 0.0f, 60000.0f, 300.0f, ParamKind::continuous, "ms", 1263.5f },
    { "speed",
      "Speed",
      -4.0f,
      4.0f,
      0.0f,
      ParamKind::continuous,
      "oct",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      true,
      false,
      stagesSpeedSpan },
    { "curve", "Curve", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, stagesCurveChoices },
    { "constantRate", "Constant rate", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "loop", "Loop", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

constexpr size_t numStages = 4;

enum StagesParam : size_t
{
    stagesLevelParam = 0,
    stagesTimeParam = numStages,
    stagesSpeedParam = 2 * numStages,
    stagesCurveParam = stagesSpeedParam + 1,
    stagesConstantRateParam = stagesSpeedParam + 2,
    stagesLoopParam = stagesSpeedParam + 3,
};

const NodeDescriptor stagesDescriptor { nodetype::stages, "Stages", adsrInputs,           modulationOutput,
                                        stagesParams,     true,     NodeCategory::utility };

constexpr std::array<PortInfo, 1> noteExpressionInputs { { { PortType::events, "Notes" } } };

constexpr std::array<PortInfo, 6> noteExpressionOutputs { {
    { PortType::modulation, "Pitch" },
    { PortType::modulation, "Pressure" },
    { PortType::modulation, "Timbre" },
    { PortType::modulation, "Velocity" },
    { PortType::modulation, "Gate" },
    { PortType::modulation, "Release velocity" }, // docs/design/voice-instrument-roadmap.md, A4
} };

const NodeDescriptor noteExpressionDescriptor {
    nodetype::noteExpression, "Note Expression", noteExpressionInputs, noteExpressionOutputs, {}, true,
    NodeCategory::utility
};

[[nodiscard]] float triggerLevel (const AudioInput& input, int sample) noexcept
{
    const auto left = input[0] != nullptr ? std::abs (input[0][sample]) : 0.0f;
    const auto right = input[1] != nullptr ? std::abs (input[1][sample]) : 0.0f;
    return std::max (left, right);
}

// Whether a trigger stays below its threshold for a whole block, as an unconnected one does.
[[nodiscard]] bool neverTriggers (const AudioInput& input, int numSamples) noexcept
{
    return std::ranges::all_of (input,
                                [numSamples] (const float* channel)
                                {
                                    if (channel == nullptr)
                                        return true;

                                    const auto range = juce::FloatVectorOperations::findMinAndMax (channel, numSamples);
                                    return range.getStart() >= -triggerThreshold && range.getEnd() <= triggerThreshold;
                                });
}

// The LFO's output for a position in its cycle: the shape (the Sine preset when it has none), mapped by the zero
// position.
// The zero position maps the shape's -1..1 travel onto the selected range:
//   0: 0 at the top, -1 at the bottom;
//   1: -1..+1 around the middle (the usual bipolar LFO);
//   2: 0 at the bottom, +1 at the top.
[[nodiscard]] float lfoValue (const Curve* shape, double cycle, int zero) noexcept
{
    const auto time = cycle * static_cast<double> (modulationShapeTicks);
    const auto raw = shape != nullptr && ! shape->empty() ? evaluateCurve (*shape, time, 0.0)
                                                          : evaluateCurve (lfoSineShape, time, 0.0);
    const auto value = std::clamp (raw, -1.0, 1.0);

    if (zero == 0)
        return static_cast<float> ((value - 1.0) * 0.5);

    if (zero == 2)
        return static_cast<float> ((value + 1.0) * 0.5);

    return static_cast<float> (value);
}

// The level change per sample that covers `distance` in `ms` (a whole step at once for no time).
[[nodiscard]] float stepPerSample (float distance, float ms, double sampleRate) noexcept
{
    constexpr float secondsPerMs = 0.001f;
    return ms > 0.0f ? distance / (ms * secondsPerMs * static_cast<float> (sampleRate)) : 1.0f;
}

// A source's note gate, counting held notes so overlapping notes release only when the last one ends. The pedal keeps it open for notes
// it catches, but doesn't open it: pressing it over a note already let go would start that note's envelope again.
class NoteGate
{
public:
    void handle (const NoteEvent& event) noexcept
    {
        switch (event.type)
        {
            case NoteEventType::noteOn:
                if (m_count < m_notes.size())
                    m_notes[m_count++] = event.noteId;
                m_open = true;
                break;

            case NoteEventType::legato:
                // The note goes on as another: nothing retriggers.
                for (size_t i = 0; i < m_count; ++i)
                    if (m_notes[i] == event.fromNoteId)
                        m_notes[i] = event.noteId;
                break;

            case NoteEventType::noteOff:
            case NoteEventType::choke:
                for (size_t i = 0; i < m_count; ++i)
                    if (m_notes[i] == event.noteId)
                    {
                        m_notes[i] = m_notes[--m_count];
                        break;
                    }
                closeIfDone();
                break;

            case NoteEventType::releaseAll:
            case NoteEventType::chokeAll:
            case NoteEventType::sourceChanged:
                m_count = 0;
                if (event.type == NoteEventType::sourceChanged)
                    m_sustain = false;
                closeIfDone();
                break;

            case NoteEventType::sustain:
                m_sustain = event.value >= toggleThreshold;
                closeIfDone();
                break;

            case NoteEventType::expression:
            case NoteEventType::controller:
                break;
        }
    }

    [[nodiscard]] bool held() const noexcept { return m_open; }

    [[nodiscard]] bool sustain() const noexcept { return m_sustain; }

    void reset() noexcept
    {
        m_count = 0;
        m_sustain = false;
        m_open = false;
    }

private:
    void closeIfDone() noexcept
    {
        if (m_count == 0 && ! m_sustain)
            m_open = false;
    }

    std::array<ObjectId, maxHeldNotes> m_notes {};
    size_t m_count = 0;
    bool m_sustain = false;
    bool m_open = false;
};

class LfoNode final : public Node
{
public:
    LfoNode()
        : Node (lfoDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_jumpSamples = std::max (1, static_cast<int> (std::lround (jumpSeconds * spec.sampleRate)));
        reset();
    }

    void reset() noexcept override
    {
        m_started = false;
        m_triggered = false;
        m_startPhase = 0.0;
        m_beats = 0.0;
        m_cycle = noCycle;
        m_jumpLeft = 0;
        m_envelopePhase = 0.0;
        m_envelopeStarted = false;
        m_sinceTrigger = fadedIn;
        m_gate.reset();
    }

    // The loop's phase may wait; Envelope mode follows its note, so it runs on.
    [[nodiscard]] bool canPause() const noexcept override { return params().get (lfoModeParam) < toggleThreshold; }

    void configure (const GraphNode& node) override
    {
        m_bypassed.store (node.bypassed);

        // An empty shape is published too: it means the default sine. The exchange keeps every curve alive on this
        // thread, so the audio thread never releases one.
        m_shape.publish (std::make_shared<const Curve> (node.modulationShape));
    }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load() || context.transport == nullptr)
        {
            for (size_t ch = 0; ch < 2; ++ch)
                std::fill_n (out[ch], context.numSamples, 0.0f);

            return;
        }

        const auto& transport = *context.transport;
        const auto* shape = m_shape.acquire();
        const auto sync = params().get (syncParam) >= toggleThreshold;
        const auto retrigger = params().get (retriggerParam) >= toggleThreshold;
        const auto phases = follow (context, phaseParam);
        const auto zero = static_cast<int> (std::lround (params().get (zeroParam)));

        const auto* triggerInput = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t nextEvent = 0;
        const auto beatsPerSample = beatsPerSampleIn (transport, context.numSamples);
        const auto startBeat = transport.startTick / static_cast<double> (ticksPerBeat);
        const Speed speed { follow (context, cycleParam), follow (context, rateParam), sync, beatsPerSample,
                            m_sampleRate };
        const auto samplesOf = [this] (size_t param)
        {
            return static_cast<juce::int64> (
                std::llround (std::max (0.0f, params().get (param)) * m_sampleRate / msPerSecond));
        };
        m_delaySamples = samplesOf (lfoDelayParam);
        m_fadeSamples = samplesOf (lfoFadeParam);

        if (params().get (lfoModeParam) >= toggleThreshold)
        {
            const auto sustain = std::clamp (static_cast<double> (params().get (lfoSustainParam)) / 100.0, 0.0, 1.0);
            playEnvelope (context, shape, events, speed, sustain, zero);
            return;
        }

        // The compiler applies the parameters after prepare(), so the start phase is read on the first block.
        if (! m_started)
        {
            m_phase = std::fmod (static_cast<double> (phases.at (0)), 1.0);
            m_startPhase = m_phase;
            m_started = true;
        }

        auto phase = m_phase;

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto phaseOffset = static_cast<double> (phases.at (s));
            phase = takeEvents (events, nextEvent, s, retrigger ? phaseOffset : phase, phase);

            const auto trigger = triggerInput != nullptr ? triggerLevel (*triggerInput, s) : 0.0f;
            const auto audioTrigger = trigger > triggerThreshold;

            if (audioTrigger && ! m_triggered)
            {
                phase = phaseOffset;
                m_sinceTrigger = 0;
            }

            m_triggered = audioTrigger;

            if (retrigger && m_sinceTrigger == 0)
            {
                m_startPhase = phase;
                m_beats = 0.0;
            }

            // A tempo-synced LFO without retriggering follows the timeline. MIDI or audio retriggering, and free
            // running, advance from the phase instead. While the song is stopped it goes on from where the song stood.
            const auto timeline = sync && ! retrigger && ! audioTrigger;

            if (timeline && transport.playing)
                m_beats = startBeat + beatsPerSample * s;

            const auto level = timeline ? levelAt (shape, zero, speed.cycleAt (s), phaseOffset, m_beats, true, phase)
                                        : levelAt (shape, zero, sync ? speed.cycleAt (s) : noCycle, m_startPhase,
                                                   m_beats, false, phase);
            const auto value = level * fadeGain();

            out[0][s] = value;
            out[1][s] = value;

            if (! timeline)
                phase = std::fmod (phase + speed.incrementAt (s), 1.0);

            m_beats += beatsPerSample;
        }

        m_phase = phase;
    }

private:
    // The synced cycle's index in lfoCycleBeats for a parameter value.
    [[nodiscard]] static size_t cycleStep (float value) noexcept
    {
        return std::min (static_cast<size_t> (std::max (0L, std::lround (value))), lfoCycleBeats.size() - 1);
    }

    // A parameter's value at each sample of a block: as modulation moves it, or still.
    struct Followed
    {
        const float* values = nullptr;
        float still = 0.0f;

        [[nodiscard]] float at (int s) const noexcept { return values != nullptr ? values[s] : still; }
    };

    [[nodiscard]] Followed follow (const ProcessContext& context, size_t param) const noexcept
    {
        for (const auto& modulated : context.modulatedParams)
            if (modulated.param == param)
                return { modulated.values, 0.0f };

        return { nullptr, params().get (param) };
    }

    // How fast the shape plays at each sample of a block. Without modulation that is worked out once.
    class Speed
    {
    public:
        Speed (Followed cycles, Followed rates, bool sync, double beatsPerSample, double sampleRate) noexcept
            : m_cycles (cycles),
              m_rates (rates),
              m_sync (sync),
              m_beatsPerSample (beatsPerSample),
              m_sampleRate (sampleRate),
              m_cycle (cycleStep (cycles.at (0))),
              m_increment (increment (m_cycle, rates.at (0)))
        {
        }

        [[nodiscard]] size_t cycleAt (int s) const noexcept
        {
            return m_cycles.values != nullptr ? cycleStep (m_cycles.values[s]) : m_cycle;
        }

        [[nodiscard]] double incrementAt (int s) const noexcept
        {
            return (m_sync ? m_cycles : m_rates).values != nullptr ? increment (cycleAt (s), m_rates.at (s))
                                                                   : m_increment;
        }

    private:
        [[nodiscard]] double increment (size_t cycle, float rateMs) const noexcept
        {
            if (m_sync)
                return m_beatsPerSample / lfoCycleBeats[cycle];

            return m_sampleRate > 0.0 ? 1.0 / (m_sampleRate * std::max (minRateMs, rateMs) / msPerSecond) : 0.0;
        }

        Followed m_cycles;
        Followed m_rates;
        bool m_sync = false;
        double m_beatsPerSample = 0.0;
        double m_sampleRate = 0.0;
        size_t m_cycle = 0;
        double m_increment = 0.0;
    };

    // What is left of the step a new cycle length made: it fades out, so a change between two beats doesn't click. On a
    // beat both lengths begin a cycle, and there is no step.
    [[nodiscard]] float jump() const noexcept
    {
        return m_jumpLeft > 0 ? m_jump * static_cast<float> (m_jumpLeft) / static_cast<float> (m_jumpSamples) : 0.0f;
    }

    // The shape's level with the synced cycle `cycle` (noCycle when it runs free). `phase` is where the shape is; on the
    // timeline that is worked out from `start`, the phase at beat 0, and `beats`. A new cycle length takes the place it would
    // have had if it had run since `start`, the last trigger or the beginning of the timeline, so its cycles stay on the
    // beat (docs/design/modern-bass.md, MB8).
    [[nodiscard]] float levelAt (const Curve* shape, int zero, size_t cycle, double start, double beats, bool timeline,
                                 double& phase) noexcept
    {
        const auto place = [start, beats] (size_t length)
        { return std::fmod (start + beats / lfoCycleBeats[length], 1.0); };

        const auto changed = cycle != noCycle && m_cycle != noCycle && cycle != m_cycle;
        const auto before = changed ? lfoValue (shape, timeline ? place (m_cycle) : phase, zero) + jump() : 0.0f;
        m_cycle = cycle;

        if (timeline || changed)
            phase = place (cycle);

        const auto level = lfoValue (shape, phase, zero);

        if (changed)
        {
            m_jump = before - level;
            m_jumpLeft = m_jumpSamples;
        }

        if (m_jumpLeft == 0)
            return level;

        const auto faded = std::clamp (level + jump(), zero == 2 ? 0.0f : -1.0f, zero == 0 ? 0.0f : 1.0f);
        --m_jumpLeft;
        return faded;
    }

    // Envelope mode (B6): the shape once from each note-on or audio trigger, holding at the sustain point while the
    // gate is held. Before the first trigger it rests at the start.
    void playEnvelope (const ProcessContext& context, const Curve* shape, std::span<const NoteEvent> events,
                       const Speed& speed, double sustain, int zero) noexcept
    {
        const auto& out = context.audioOutputs[0];
        const auto* triggerInput = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        size_t nextEvent = 0;
        auto phase = m_envelopePhase;

        for (int s = 0; s < context.numSamples; ++s)
        {
            phase = takeEvents (events, nextEvent, s, 0.0, phase);
            m_envelopeStarted = m_envelopeStarted || m_gate.held();

            const auto audioTrigger = triggerInput != nullptr && triggerLevel (*triggerInput, s) > triggerThreshold;

            if (audioTrigger && ! m_triggered)
            {
                phase = 0.0;
                m_envelopeStarted = true;
                m_sinceTrigger = 0;
            }

            m_triggered = audioTrigger;

            const auto value = lfoValue (shape, phase, zero) * fadeGain();
            out[0][s] = value;
            out[1][s] = value;

            // Held, it stops at the sustain point; let go, it plays on to the end.
            const auto held = m_gate.held() || audioTrigger;
            const auto stop = held && phase <= sustain ? sustain : 1.0;

            if (m_envelopeStarted)
                phase = std::min (phase + speed.incrementAt (s), std::max (stop, phase));
        }

        m_envelopePhase = phase;
    }

    // Delay and Fade (B7): the share of the output that plays at this sample, counting on to the next.
    [[nodiscard]] float fadeGain() noexcept
    {
        const auto since = m_sinceTrigger;
        m_sinceTrigger = std::min (m_sinceTrigger + 1, fadedIn);

        if (since < m_delaySamples)
            return 0.0f;

        if (since - m_delaySamples >= m_fadeSamples)
            return 1.0f;

        return static_cast<float> (since - m_delaySamples) / static_cast<float> (m_fadeSamples);
    }

    // Hands the events at sample `s` to the gate. A note-on moves the phase to `onNote` (the start phase when
    // retriggering, else the phase as it is).
    [[nodiscard]] double takeEvents (std::span<const NoteEvent> events, size_t& next, int s, double onNote,
                                     double phase) noexcept
    {
        for (; next < events.size() && events[next].sampleOffset <= s; ++next)
        {
            // A tied note (Legato, docs/design/voice-instrument-roadmap.md, A6) goes on with the phase as it is.
            if (events[next].type == NoteEventType::noteOn && events[next].onset != NoteOnset::tied)
            {
                phase = onNote;
                m_sinceTrigger = 0;
            }

            m_gate.handle (events[next]);
        }

        return phase;
    }

    double m_sampleRate = 48000.0;
    double m_phase = 0.0;
    double m_startPhase = 0.0; // where the last trigger put m_phase
    double m_beats = 0.0;      // since that trigger, or on the timeline
    static constexpr size_t noCycle = std::numeric_limits<size_t>::max();
    size_t m_cycle = noCycle; // the synced cycle playing, an index into lfoCycleBeats
    static constexpr double jumpSeconds = 0.005;
    float m_jump = 0.0f; // see jump()
    int m_jumpSamples = 1;
    int m_jumpLeft = 0;
    double m_envelopePhase = 0.0;   // Envelope mode's place in the shape, 0..1
    bool m_envelopeStarted = false; // whether it has been triggered since reset()
    bool m_started = false;         // whether m_phase has been set from the phase parameter
    // Samples since the last note-on or trigger; until the first, as if long faded in.
    static constexpr juce::int64 fadedIn = std::numeric_limits<juce::int64>::max() / 2;
    juce::int64 m_sinceTrigger = fadedIn;
    juce::int64 m_delaySamples = 0;
    juce::int64 m_fadeSamples = 0;
    bool m_triggered = false;
    NoteGate m_gate;
    std::atomic<bool> m_bypassed { false };
    SnapshotExchange<Curve> m_shape;
};

class AdsrNode final : public Node
{
public:
    AdsrNode()
        : Node (adsrDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_stage = Stage::idle;
        m_level = 0.0f;
        m_progress = 0.0f;
        m_shapeHint = 0.0;
        m_releaseFrom = 0.0f;
        m_gate.reset();
        m_gateOn = false;
        m_triggered = false;
    }

    // Between notes only: an envelope that stopped halfway would go on from there long after its note.
    [[nodiscard]] bool canPause() const noexcept override { return m_stage == Stage::idle && ! m_gateOn; }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load() || context.transport == nullptr)
        {
            for (size_t ch = 0; ch < 2; ++ch)
                std::fill_n (out[ch], context.numSamples, 0.0f);

            return;
        }

        const auto attackMs = std::max (0.0f, params().get (attackParam));
        const auto decayMs = std::max (0.0f, params().get (decayParam));
        const auto sustain = std::clamp (params().get (sustainParam) / 100.0f, 0.0f, 1.0f); // a percentage
        const auto releaseMs = std::max (0.0f, params().get (releaseParam));
        Steps steps { stepPerSample (1.0f, std::max (0.0f, params().get (delayParam)), m_sampleRate),
                      stepPerSample (1.0f, attackMs, m_sampleRate),
                      stepPerSample (1.0f, std::max (0.0f, params().get (holdParam)), m_sampleRate),
                      stepPerSample (1.0f, decayMs, m_sampleRate),
                      stepPerSample (1.0f, releaseMs, m_sampleRate),
                      sustain,
                      params().get (loopParam) >= toggleThreshold,
                      params().get (constantRateParam) >= toggleThreshold,
                      adsrHandle (params(), attackHandleTimeParam, attackHandleLevelParam),
                      adsrHandle (params(), decayHandleTimeParam, decayHandleLevelParam),
                      adsrHandle (params(), releaseHandleTimeParam, releaseHandleLevelParam) };

        const auto* triggerInput = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t nextEvent = 0;

        // Modulated times and the sustain follow their modulation at every sample (M8), so a velocity that arrives with
        // a note sets that note's attack from its first sample.
        const std::array<ModulatedTime, 5> times { { { context.modulatedValues (delayParam), &steps.delay },
                                                     { context.modulatedValues (attackParam), &steps.attack },
                                                     { context.modulatedValues (holdParam), &steps.hold },
                                                     { context.modulatedValues (decayParam), &steps.decay },
                                                     { context.modulatedValues (releaseParam), &steps.release } } };
        const auto* sustainValues = context.modulatedValues (sustainParam);

        for (int s = 0; s < context.numSamples; ++s)
        {
            for (const auto& time : times)
                if (time.values != nullptr)
                    *time.step = stepPerSample (1.0f, std::max (0.0f, time.values[s]), m_sampleRate);

            if (sustainValues != nullptr)
                steps.sustain = std::clamp (sustainValues[s] / 100.0f, 0.0f, 1.0f);

            while (nextEvent < events.size() && events[nextEvent].sampleOffset <= s)
            {
                const auto& event = events[nextEvent++];
                m_gate.handle (event);

                // Mono (A6): a note played while one is held starts the attack again, from where the level is.
                if (event.type == NoteEventType::noteOn && event.onset == NoteOnset::retrigger && m_gateOn)
                    start (steps);
            }

            const auto trigger = triggerInput != nullptr ? triggerLevel (*triggerInput, s) : 0.0f;
            const auto audioGate = trigger > triggerThreshold;

            // An audio trigger starts the envelope, and holds it while the trigger stays above the threshold.
            if (audioGate && ! m_triggered && m_stage == Stage::idle)
                start (steps);

            m_triggered = audioGate;
            setGate (m_gate.held() || audioGate, steps);
            advance (steps);

            out[0][s] = m_level;
            out[1][s] = m_level;
        }
    }

private:
    // Per-sample progress through each segment for the current parameters, the sustain level, and each segment's
    // handle.
    struct Steps
    {
        float delay = 1.0f;
        float attack = 1.0f;
        float hold = 1.0f;
        float decay = 1.0f;
        float release = 1.0f;
        float sustain = 1.0f;
        bool loop = false;
        bool constantRate = false;
        AdsrHandle attackHandle;
        AdsrHandle decayHandle;
        AdsrHandle releaseHandle;
    };

    // A stage's time in ms at every sample, or nullptr when nothing modulates it, and the step it sets.
    struct ModulatedTime
    {
        const float* values = nullptr;
        float* step = nullptr;
    };

    // The envelope starts with its delay, if it has one, holding the level where it is.
    void start (const Steps& steps) noexcept
    {
        if (steps.delay < 1.0f)
        {
            m_stage = Stage::delay;
            m_progress = 0.0f;
        }
        else
        {
            startAttack (steps);
        }
    }

    // The attack starts where its curve passes the current level, so a retrigger rises from there without a jump.
    void startAttack (const Steps& steps) noexcept
    {
        m_stage = Stage::attack;
        m_progress = steps.attackHandle.progressFor (std::clamp (m_level, 0.0f, 1.0f));
    }

    // After the attack: the hold, if there is one, then the decay.
    void reachTop (const Steps& steps) noexcept
    {
        m_level = 1.0f;
        m_progress = 0.0f;
        m_stage = steps.hold < 1.0f ? Stage::hold : Stage::decay;
    }

    void setGate (bool gate, const Steps& steps) noexcept
    {
        if (gate && ! m_gateOn)
        {
            start (steps);
        }
        else if (! gate && m_gateOn)
        {
            m_releaseFrom = m_level;
            m_progress = 0.0f;
            m_stage = Stage::release;
        }

        m_gateOn = gate;
    }

    void advance (const Steps& steps) noexcept
    {
        switch (m_stage)
        {
            case Stage::idle:
                m_level = 0.0f;
                break;

            case Stage::delay:
                m_progress += steps.delay;

                if (m_progress >= 1.0f)
                    startAttack (steps);
                break;

            case Stage::attack:
                m_progress += steps.attack;

                if (m_progress >= 1.0f)
                    reachTop (steps);
                else
                    m_level = steps.attackHandle.shape (m_progress, m_shapeHint);
                break;

            case Stage::hold:
                m_progress += steps.hold;

                if (m_progress >= 1.0f)
                {
                    m_progress = 0.0f;
                    m_stage = Stage::decay;
                }
                break;

            case Stage::decay:
                m_progress += steps.decay;

                if (m_progress >= 1.0f)
                {
                    m_level = steps.sustain;

                    // Looping, the attack starts again from the sustain level, as a retrigger would.
                    if (steps.loop)
                        startAttack (steps);
                    else
                        m_stage = Stage::sustain;
                }
                else
                {
                    m_level = 1.0f - (1.0f - steps.sustain) * steps.decayHandle.shape (m_progress, m_shapeHint);
                }
                break;

            case Stage::sustain:
                m_level = steps.sustain;
                break;

            case Stage::release:
                // At a constant rate (M9), Release is the time of a fall from the top, so one from a lower level is
                // shorter in proportion.
                m_progress +=
                    steps.constantRate && m_releaseFrom > 0.0f ? steps.release / m_releaseFrom : steps.release;

                if (m_progress >= 1.0f)
                {
                    m_level = 0.0f;
                    m_stage = Stage::idle;
                }
                else
                {
                    m_level = m_releaseFrom * (1.0f - steps.releaseHandle.shape (m_progress, m_shapeHint));
                }
                break;
        }
    }

    enum class Stage
    {
        idle,
        delay,
        attack,
        hold,
        decay,
        sustain,
        release,
    };

    double m_sampleRate = 48000.0;
    Stage m_stage = Stage::idle;
    float m_level = 0.0f;
    float m_progress = 0.0f;  // through the current segment, 0..1
    double m_shapeHint = 0.0; // the curved segment's last Bezier solution (EnvelopeHandle::shape())
    float m_releaseFrom = 0.0f;
    bool m_gateOn = false;
    bool m_triggered = false;
    NoteGate m_gate;
    std::atomic<bool> m_bypassed { false };
};
// A level on a scale of 96 dB as an amplitude, 0 being silence.
[[nodiscard]] float stagesAmplitude (float level) noexcept
{
    constexpr float octaves = 96.0f / 6.0205999f; // 96 dB, at 6.02 dB for a factor of 2
    return level > 0.0f ? fastExp2 ((level - 1.0f) * octaves) : 0.0f;
}

// Four stages (docs/design/sound-nodes.md, ND1, ND2). In Decibels the level it works with is on a scale of 96 dB: it falls in a
// straight line there and rises as a DX7's operator does. A rise starts at 50 dB below the top or above, and closes in on a
// point 12 dB over the top, so it is quick at first and slows down.
class StagesNode final : public Node
{
public:
    StagesNode()
        : Node (stagesDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_stage = Stage::idle;
        m_fresh = true;
        m_level = 0.0;
        m_from = 0.0;
        m_progress = 0.0;
        m_times = {};
        m_rise = {};
        m_gate.reset();
        m_gateOn = false;
        m_triggered = false;
    }

    // Between notes only, as the ADSR.
    [[nodiscard]] bool canPause() const noexcept override { return m_stage == Stage::idle && ! m_gateOn; }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load() || context.transport == nullptr)
        {
            for (size_t ch = 0; ch < 2; ++ch)
                std::fill_n (out[ch], context.numSamples, 0.0f);

            return;
        }

        Settings now;
        now.decibels = params().get (stagesCurveParam) >= toggleThreshold;
        now.constantRate = params().get (stagesConstantRateParam) >= toggleThreshold;
        now.loop = params().get (stagesLoopParam) >= toggleThreshold;

        now.speed = params().get (stagesSpeedParam);

        Modulated modulated;
        modulated.speeds = context.modulatedValues (stagesSpeedParam);

        for (size_t i = 0; i < numStages; ++i)
        {
            modulated.levels[i] = context.modulatedValues (stagesLevelParam + i);
            modulated.times[i] = context.modulatedValues (stagesTimeParam + i);
            now.levels[i] = levelFrom (params().get (stagesLevelParam + i));
            now.times[i] = params().get (stagesTimeParam + i);
        }

        const auto* triggerInput = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t nextEvent = 0;

        // Without modulation or a trigger only a note can change anything, so it runs from one to the next.
        const auto steady =
            modulated.isNothing() && (triggerInput == nullptr || neverTriggers (*triggerInput, context.numSamples));

        for (int s = 0; s < context.numSamples;)
        {
            // Modulated settings apply from the sample they change at, so a velocity that arrives with a note sets that
            // note's first stage (M8).
            modulated.applyTo (now, s);

            if (m_fresh)
                m_level = now.levels[releaseIndex];

            m_fresh = false;

            while (nextEvent < events.size() && events[nextEvent].sampleOffset <= s)
            {
                const auto& event = events[nextEvent++];
                m_gate.handle (event);

                // Mono (A6): a note played while one is held starts again, from where the level is.
                if (event.type == NoteEventType::noteOn && event.onset == NoteOnset::retrigger && m_gateOn)
                    begin (Stage::first);
            }

            const auto trigger = triggerInput != nullptr ? triggerLevel (*triggerInput, s) : 0.0f;
            const auto audioGate = trigger > triggerThreshold;

            if (audioGate && ! m_triggered && m_stage == Stage::idle)
                begin (Stage::first);

            m_triggered = audioGate;
            const auto gate = m_gate.held() || audioGate;

            if (gate != m_gateOn)
                begin (gate ? Stage::first : Stage::release);

            m_gateOn = gate;
            auto end = s + 1;

            if (steady)
                end = nextEvent < events.size() ? std::min (events[nextEvent].sampleOffset, context.numSamples)
                                                : context.numSamples;

            while (s < end)
                s = run (out[0], s, end, now);
        }

        std::copy_n (out[0], context.numSamples, out[1]);
    }

private:
    static constexpr size_t releaseIndex = numStages - 1;

    enum class Stage
    {
        first,
        second,
        third,
        release,
        hold,
        idle,
    };

    struct Settings
    {
        std::array<double, numStages> levels {};
        std::array<float, numStages> times {};
        float speed = 0.0f;
        bool decibels = false;
        bool constantRate = false;
        bool loop = false;
    };

    // The settings that are modulated in this block, with a value for every sample; null where one isn't.
    struct Modulated
    {
        std::array<const float*, numStages> levels {};
        std::array<const float*, numStages> times {};
        const float* speeds = nullptr;

        [[nodiscard]] bool isNothing() const noexcept
        {
            const auto isNull = [] (const float* values) { return values == nullptr; };
            return std::ranges::all_of (levels, isNull) && std::ranges::all_of (times, isNull) && speeds == nullptr;
        }

        void applyTo (Settings& settings, int sample) const noexcept
        {
            for (size_t i = 0; i < numStages; ++i)
            {
                if (levels[i] != nullptr)
                    settings.levels[i] = levelFrom (levels[i][sample]);

                if (times[i] != nullptr)
                    settings.times[i] = times[i][sample];
            }

            if (speeds != nullptr)
                settings.speed = speeds[sample];
        }
    };

    // A stage's share per sample of its time, for the time and speed it was worked out for.
    struct Pace
    {
        float time = -1.0f; // none yet
        float speed = 0.0f;
        double step = 1.0;
    };

    // A rise in Decibels: its ends, its length (riseBetween()), and how it goes at the current pace.
    struct Rise
    {
        double from = -1.0; // none yet
        double to = -1.0;
        double length = 0.0;
        double step = 0.0;
        double factor = 1.0;
        double left = 1.0;
    };

    [[nodiscard]] static double levelFrom (float percent) noexcept
    {
        return std::clamp (static_cast<double> (percent) / 100.0, 0.0, 1.0);
    }

    void begin (Stage stage) noexcept
    {
        m_stage = stage;
        m_from = m_level;
        m_progress = 0.0;
        m_rise = {};
    }

    // Both change seldom, and a power of two for each at every sample would cost more than all the rest.
    [[nodiscard]] double stepOf (size_t index, const Settings& now) noexcept
    {
        auto& pace = m_times[index];

        if (! juce::exactlyEqual (pace.time, now.times[index]) || ! juce::exactlyEqual (pace.speed, now.speed))
        {
            pace.time = now.times[index];
            pace.speed = now.speed;
            const auto samples = std::max (0.0, static_cast<double> (pace.time)) / msPerSecond * m_sampleRate;
            pace.step = samples > 0.0 ? std::exp2 (static_cast<double> (pace.speed)) / samples : 1.0;
        }

        return pace.step;
    }

    // Where a rise in Decibels ends up if it isn't stopped, and where it starts from at the lowest: 12 dB over the top and 50 dB
    // under it, on a scale of 96.
    static constexpr double riseCeiling = 1.125;
    static constexpr double riseFloor = 0.48;
    static constexpr double wholeRise = 1.6409366; // riseBetween (riseFloor, 1)

    // How far along its rise a level is, in natural logarithms.
    [[nodiscard]] static double riseBetween (double from, double to) noexcept
    {
        return std::log ((riseCeiling - from) / (riseCeiling - to));
    }

    // riseBetween(), worked out again only when an end of the rise moves.
    [[nodiscard]] double riseFor (double from, double to) noexcept
    {
        if (! juce::exactlyEqual (from, m_rise.from) || ! juce::exactlyEqual (to, m_rise.to))
            m_rise = { from, to, riseBetween (from, to), 0.0, 1.0, 1.0 };

        return m_rise.length;
    }

    // What is left of the way to the ceiling at the current progress. It shrinks by the same factor at every sample as long as
    // the pace is the same.
    [[nodiscard]] double riseLeft (double from, double to, double step) noexcept
    {
        const auto length = riseFor (from, to);

        if (! juce::exactlyEqual (step, m_rise.step))
        {
            m_rise.step = step;
            m_rise.factor = std::exp (-length * step);
            m_rise.left = std::exp (-length * m_progress);
        }
        else
        {
            m_rise.left *= m_rise.factor;
        }

        return m_rise.left;
    }

    // One stage under the current settings: from where to where, and its share per sample.
    struct Travel
    {
        double from = 0.0;
        double target = 0.0;
        double step = 1.0;
        bool rises = false; // in Decibels, where a rise bends
    };

    [[nodiscard]] Travel travelTo (size_t index, const Settings& now) noexcept
    {
        const auto target = now.levels[index];
        const auto rises = now.decibels && target > m_from;
        const auto from = rises ? std::min (std::max (m_from, riseFloor), target) : m_from;
        auto step = stepOf (index, now);

        // At a constant rate the time is that of the whole way from 0 to 100 %, so a shorter one takes its share.
        if (now.constantRate)
        {
            const auto share = rises ? riseFor (from, target) / wholeRise : std::abs (target - from);
            step = share > step ? step / share : 1.0;
        }

        return { from, target, step, rises };
    }

    // One sample along it. Returns true when it has arrived.
    [[nodiscard]] bool move (const Travel& travel) noexcept
    {
        m_progress += travel.step;

        if (m_progress >= 1.0)
        {
            m_level = travel.target;
            return true;
        }

        if (travel.rises)
            m_level = riseCeiling - (riseCeiling - travel.from) * riseLeft (travel.from, travel.target, travel.step);
        else
            m_level = travel.from + (travel.target - travel.from) * m_progress;

        return false;
    }

    // What follows a stage that has arrived.
    [[nodiscard]] Stage after (Stage stage, const Settings& now) const noexcept
    {
        switch (stage)
        {
            case Stage::first:
                return Stage::second;
            case Stage::second:
                return Stage::third;
            case Stage::third:
                return now.loop ? Stage::first : Stage::hold;
            case Stage::release:
            case Stage::hold:
            case Stage::idle:
                break;
        }

        return stage == Stage::hold ? Stage::hold : Stage::idle;
    }

    // Writes samples from `s` up to `end` under the same settings, or up to the end of the stage. Returns where it stopped.
    [[nodiscard]] int run (float* out, int s, int end, const Settings& now) noexcept
    {
        const auto shown = [&now] (double level)
        { return now.decibels ? stagesAmplitude (static_cast<float> (level)) : static_cast<float> (level); };

        if (m_stage == Stage::hold || m_stage == Stage::idle)
        {
            m_level = now.levels[m_stage == Stage::hold ? static_cast<size_t> (Stage::third) : releaseIndex];
            std::fill (out + s, out + end, shown (m_level));
            return end;
        }

        const auto travel = travelTo (static_cast<size_t> (m_stage), now);

        while (s < end)
        {
            const auto arrived = move (travel);
            out[s++] = shown (m_level);

            if (arrived)
            {
                begin (after (m_stage, now));
                break;
            }
        }

        return s;
    }

    double m_sampleRate = 48000.0;
    Stage m_stage = Stage::idle;
    bool m_fresh = true;     // the first sample starts at Level 4, which isn't known before
    double m_level = 0.0;    // in Decibels, on the scale of 96 dB
    double m_from = 0.0;     // where the current stage started
    double m_progress = 0.0; // through it, 0..1
    std::array<Pace, numStages> m_times {};
    Rise m_rise;
    bool m_gateOn = false;
    bool m_triggered = false;
    NoteGate m_gate;
    std::atomic<bool> m_bypassed { false };
};

// The expression of the most recent held note as modulation signals (docs/design/phase12-voice-scope.md, V2). Notes
// are tracked by a VoiceAllocator, so sustain, live expression and edits work as in the synth; when the newest note
// ends, an older held one takes over, and when none is held the values stay where they were with the gate at 0.
//
// In a Voice Instrument's slot (docs/design/voice-instrument-roadmap.md, A6) the pitch also carries the slot's share of
// the unison detune, and glides: into the slot's first note from the instrument's last one, and, in the one voice Mono
// and Legato play, from one note to the next. Release velocity is the last released note's (A4), 0 before any.
class NoteExpressionNode final : public Node
{
public:
    NoteExpressionNode()
        : Node (noteExpressionDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_notes.clear();
        m_current.reset();
        m_expression = {};
        m_velocity = 0.0f;
        m_releaseVelocity = 0.0f;
        m_glide = 0.0;
        m_glideStep = 0.0;
        m_started = false;
    }

    // It follows its note's curves in time.
    [[nodiscard]] bool canPause() const noexcept override { return false; }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        if (m_bypassed.load() || context.transport == nullptr)
        {
            for (const auto& out : context.audioOutputs)
                for (auto* channel : out)
                    std::fill_n (channel, context.numSamples, 0.0f);

            return;
        }

        if (context.sequence != nullptr)
            m_notes.adoptSequence (*context.sequence);

        int position = 0;

        if (context.eventsIn != nullptr)
        {
            for (const auto& event : context.eventsIn->events())
            {
                render (context, position, event.sampleOffset);
                handle (context, event);
                position = std::max (position, event.sampleOffset);
            }
        }

        render (context, position, context.numSamples);
    }

private:
    static constexpr int controlInterval = 32; // samples between expression evaluations, as in the synth

    [[nodiscard]] static double tickAt (const ProcessContext& context, int sample) noexcept
    {
        const auto& transport = *context.transport;
        return transport.startTick
               + (transport.endTick - transport.startTick) * static_cast<double> (sample) / context.numSamples;
    }

    void handle (const ProcessContext& context, const NoteEvent& event) noexcept
    {
        const auto voices = m_notes.voices();

        if (event.type == NoteEventType::noteOff)
            for (const auto& voice : voices)
                if (voice.state == VoiceState::held && voice.noteId == event.noteId && voice.note != nullptr)
                    m_releaseVelocity = voice.note->releaseVelocity;

        const auto previous = m_current.has_value() ? std::optional (voices[*m_current].noteId) : std::nullopt;
        const auto previousPitch = m_expression.pitch + m_glide;
        std::ignore = m_notes.handle (event);

        // Only held notes count: released and choked ones end at once.

        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i].state == VoiceState::releasing || voices[i].state == VoiceState::choking)
                m_notes.free (i);

        std::optional<size_t> newest;

        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i].state == VoiceState::held && (! newest.has_value() || voices[i].age > voices[*newest].age))
                newest = i;

        // A different note (or live expression on this one) jumps to its values at once, but for the glide.
        if (newest.has_value())
        {
            m_expression = m_notes.updateExpression (*newest, tickAt (context, event.sampleOffset), *context.transport);
            m_velocity = voices[*newest].velocity;

            if (const auto* info = context.voiceInfo; info != nullptr && voices[*newest].noteId != previous)
            {
                if (! m_started)
                {
                    if (info->glideFrom.has_value())
                        startGlide (*info->glideFrom - m_expression.pitch, info->glideSeconds);
                }
                else if (previous.has_value() || ! info->glideLegatoOnly)
                {
                    startGlide (previousPitch - m_expression.pitch, info->glideSeconds);
                }
                else
                {
                    m_glide = 0.0; // a separate note doesn't take over what was left of the last one's glide
                }
            }

            m_started = true;
        }

        m_current = newest;
    }

    // The pitch starts `offset` semitones away and reaches the note's own over `seconds`, in a straight line.
    void startGlide (double offset, double seconds) noexcept
    {
        const auto samples = seconds * m_sampleRate;

        if (samples < 1.0)
        {
            m_glide = 0.0;
            return;
        }

        m_glide = offset;
        m_glideStep = std::abs (offset) / samples;
    }

    // The glide's offset after `samples` more.
    [[nodiscard]] double glideAfter (int samples) const noexcept
    {
        const auto left = std::max (0.0, std::abs (m_glide) - m_glideStep * static_cast<double> (samples));
        return m_glide < 0.0 ? -left : left;
    }

    // Writes [from, to): the expression interpolated linearly in steps of controlInterval, velocity and gate held.
    void render (const ProcessContext& context, int from, int to) noexcept
    {
        const auto& outputs = context.audioOutputs;
        const auto velocity = m_velocity;
        const auto gate = m_current.has_value() ? 1.0f : 0.0f;
        const auto detune = context.voiceInfo != nullptr ? context.voiceInfo->detune : 0.0;

        for (int start = from; start < to; start += controlInterval)
        {
            const auto end = std::min (to, start + controlInterval);
            const auto first = m_expression;
            const auto firstGlide = m_glide;

            if (m_current.has_value())
                m_expression = m_notes.updateExpression (*m_current, tickAt (context, end), *context.transport);

            m_glide = glideAfter (end - start);
            const auto length = static_cast<double> (end - start);
            const auto firstPitch = first.pitch + firstGlide + detune;
            const auto lastPitch = m_expression.pitch + m_glide + detune;

            for (int s = start; s < end; ++s)
            {
                const auto x = static_cast<double> (s - start + 1) / length;
                const std::array values {
                    static_cast<float> (pitchSignal (firstPitch + (lastPitch - firstPitch) * x)),
                    static_cast<float> (first.pressure + (m_expression.pressure - first.pressure) * x),
                    static_cast<float> (first.timbre + (m_expression.timbre - first.timbre) * x),
                    velocity,
                    gate,
                    m_releaseVelocity,
                };

                for (size_t output = 0; output < values.size() && output < outputs.size(); ++output)
                {
                    outputs[output][0][s] = values[output];
                    outputs[output][1][s] = values[output];
                }
            }
        }
    }

    VoiceAllocator m_notes;
    std::optional<size_t> m_current; // the newest held note's voice
    VoiceExpression m_expression;
    float m_velocity = 0.0f;
    float m_releaseVelocity = 0.0f;
    double m_sampleRate = 48000.0;
    double m_glide = 0.0;     // semitones the pitch is still away from the note's, on its way there (A6)
    double m_glideStep = 0.0; // how far it gets each sample
    bool m_started = false;   // whether a note played since reset()
    std::atomic<bool> m_bypassed { false };
};

// A controller as a modulation signal (docs/design/voice-instrument-roadmap.md, A4): a CC (0..1), pitch bend (-1..1)
// or channel pressure (0..1), from the controller events on its note input, smoothed so that the steps of a 7-bit CC
// don't zipper. CC 64 is the sustain pedal, 0 or 1. In a Voice Instrument's slot it starts each note from the controller's value when the note started.
constexpr std::array<const char*, 3> controllerKindChoices { "CC", "Pitch bend", "Channel pressure" };

constexpr std::array<ParamInfo, 3> controllerParams { {
    { "kind", "Controller", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, controllerKindChoices },
    { "cc", "CC", 0.0f, 127.0f, 1.0f, ParamKind::integer }, // the mod wheel
    { "smoothMs", "Smoothing", 0.0f, 500.0f, 10.0f, ParamKind::continuous, "ms", 50.0f },
} };

enum ControllerParam : size_t
{
    kindParam,
    ccParam,
    smoothParam,
};

constexpr std::array<PortInfo, 1> controllerInputs { { { PortType::events, "Notes" } } };

const NodeDescriptor controllerDescriptor { nodetype::controller, "Controller", controllerInputs,     modulationOutput,
                                            controllerParams,     true,         NodeCategory::utility };

class ControllerNode final : public Node
{
public:
    ControllerNode()
        : Node (controllerDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_target = 0.0f;
        m_value = 0.0f;
        m_starting = true;
    }

    // Once it has reached the controller's value; until then it would glide from an old one.
    [[nodiscard]] bool canPause() const noexcept override
    {
        constexpr auto settled = 1.0e-4f;
        return ! m_starting && std::abs (m_target - m_value) < settled;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            for (auto* channel : out)
                std::fill_n (channel, context.numSamples, 0.0f);

            return;
        }

        const auto lane = this->lane();

        // A voice's note starts from the controller's value when it started.
        if (m_starting)
        {
            if (context.voiceInfo != nullptr)
                m_target = context.voiceInfo->controllers[static_cast<size_t> (lane)];

            m_value = m_target;
            m_starting = false;
        }

        const auto smoothMs = std::max (0.0f, params().get (smoothParam));
        const auto coefficient =
            smoothMs > 0.0f ? 1.0f - std::exp (-1000.0f / (smoothMs * static_cast<float> (m_sampleRate))) : 1.0f;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t next = 0;

        for (int s = 0; s < context.numSamples; ++s)
        {
            for (; next < events.size() && events[next].sampleOffset <= s; ++next)
            {
                const auto& event = events[next];

                // The sustain pedal is CC 64, which travels as an event of its own.
                if ((event.type == NoteEventType::controller && event.lane == lane)
                    || (event.type == NoteEventType::sustain && lane == sustainController))
                    m_target = event.value;
            }

            m_value += (m_target - m_value) * coefficient;
            out[0][s] = m_value;
            out[1][s] = m_value;
        }
    }

private:
    static constexpr int sustainController = 64;

    [[nodiscard]] int lane() const noexcept
    {
        switch (std::lround (params().get (kindParam)))
        {
            case 1:
                return controllerPitchBend;
            case 2:
                return controllerPressure;
            default:
                return std::clamp (static_cast<int> (std::lround (params().get (ccParam))), 0, 127);
        }
    }

    double m_sampleRate = 48000.0;
    float m_target = 0.0f;
    float m_value = 0.0f;
    bool m_starting = true;
    std::atomic<bool> m_bypassed { false };
};

// The Macros device (docs/design/macros-and-modulation-column.md, MC5, MC6): eight knobs, each with a neutral position,
// each sending its own modulation output.
constexpr std::array<const char*, 3> macroNeutralChoices { "Bottom", "Centre", "Top" };

constexpr auto macroParams = []
{
    constexpr std::array<const char*, maxMacros> ids { "macro1", "macro2", "macro3", "macro4",
                                                       "macro5", "macro6", "macro7", "macro8" };
    constexpr std::array<const char*, maxMacros> names { "Macro 1", "Macro 2", "Macro 3", "Macro 4",
                                                         "Macro 5", "Macro 6", "Macro 7", "Macro 8" };
    constexpr std::array<const char*, maxMacros> neutralIds { "neutral1", "neutral2", "neutral3", "neutral4",
                                                              "neutral5", "neutral6", "neutral7", "neutral8" };
    constexpr std::array<const char*, maxMacros> neutralNames { "Macro 1 neutral", "Macro 2 neutral", "Macro 3 neutral",
                                                                "Macro 4 neutral", "Macro 5 neutral", "Macro 6 neutral",
                                                                "Macro 7 neutral", "Macro 8 neutral" };
    std::array<ParamInfo, static_cast<size_t> (maxMacros) * 2> params {};

    for (size_t i = 0; i < maxMacros; ++i)
    {
        // The knobs are what macros modulate with; they take no modulation themselves.
        params[i] = {
            ids[i], names[i], 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%", 0.0f, {}, ModulationPolarity::bipolar,
            false
        };
        params[maxMacros + i] = { neutralIds[i], neutralNames[i],    0.0f, 2.0f, 0.0f, ParamKind::choice, "",
                                  0.0f,          macroNeutralChoices };
    }

    return params;
}();

constexpr std::array<PortInfo, maxMacros> macroOutputs { {
    { PortType::modulation, "Macro 1" },
    { PortType::modulation, "Macro 2" },
    { PortType::modulation, "Macro 3" },
    { PortType::modulation, "Macro 4" },
    { PortType::modulation, "Macro 5" },
    { PortType::modulation, "Macro 6" },
    { PortType::modulation, "Macro 7" },
    { PortType::modulation, "Macro 8" },
} };

const NodeDescriptor macrosDescriptor { nodetype::macros,     "Macros", {}, macroOutputs, macroParams, true,
                                        NodeCategory::utility };

// What a knob sends for its value (0..1) and neutral position (MC6): 0 at the neutral position, ±1 turned all the way
// from it.
[[nodiscard]] float macroSignal (float value, int neutral) noexcept
{
    if (neutral == 1)
        return value * 2.0f - 1.0f;

    return neutral == 2 ? value - 1.0f : value;
}

class MacrosNode final : public Node
{
public:
    MacrosNode()
        : Node (macrosDescriptor)
    {
    }

    void prepare (const ProcessSpec& /*spec*/) override { reset(); }

    void reset() noexcept override { m_started = false; }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    // Follows another instance's knobs from now on (followMacros). The one being replaced is kept, as the audio thread
    // may still be reading it.
    void follow (std::shared_ptr<Node> leader)
    {
        if (leader.get() == m_leader.get())
            return;

        m_leaderParams.store (leader != nullptr ? &leader->params() : nullptr);

        if (m_leader != nullptr)
            m_retired.push_back (std::move (m_leader));

        m_leader = std::move (leader);
    }

    void process (const ProcessContext& context) noexcept override
    {
        const auto* leader = m_leaderParams.load();
        const auto& knobs = leader != nullptr ? *leader : params();
        const auto bypassed = m_bypassed.load();
        const auto length = static_cast<float> (std::max (1, context.numSamples));

        for (size_t k = 0; k < maxMacros && k < context.audioOutputs.size(); ++k)
        {
            const auto value = std::clamp (knobs.get (k) / 100.0f, 0.0f, 1.0f);
            const auto neutral = static_cast<int> (std::lround (knobs.get (maxMacros + k)));
            const auto target = bypassed ? 0.0f : macroSignal (value, neutral);
            // A knob moved since the last block ramps across this one; a new voice or a fresh start jumps.
            const auto from = m_started ? m_last[k] : target;

            for (auto* channel : context.audioOutputs[k])
                if (channel != nullptr)
                    for (int s = 0; s < context.numSamples; ++s)
                        channel[s] = from + (target - from) * static_cast<float> (s + 1) / length;

            m_last[k] = target;
        }

        m_started = true;
    }

private:
    std::array<float, maxMacros> m_last {};
    bool m_started = false;
    std::atomic<bool> m_bypassed { false };
    std::atomic<const ParamBlock*> m_leaderParams { nullptr };
    std::shared_ptr<Node> m_leader;
    std::vector<std::shared_ptr<Node>> m_retired;
};
} // namespace

void followMacros (Node& follower, std::shared_ptr<Node> leader)
{
    auto* macros = dynamic_cast<MacrosNode*> (&follower);

    if (macros != nullptr && dynamic_cast<MacrosNode*> (leader.get()) != nullptr && leader.get() != &follower)
        macros->follow (std::move (leader));
}

void registerModulationNodes (NodeRegistry& registry)
{
    registry.add (lfoDescriptor, [] { return std::make_unique<LfoNode>(); });
    registry.add (adsrDescriptor, [] { return std::make_unique<AdsrNode>(); });
    registry.add (stagesDescriptor, [] { return std::make_unique<StagesNode>(); });
    registry.add (noteExpressionDescriptor, [] { return std::make_unique<NoteExpressionNode>(); });
    registry.add (controllerDescriptor, [] { return std::make_unique<ControllerNode>(); });
    registry.add (macrosDescriptor, [] { return std::make_unique<MacrosNode>(); });
}

} // namespace dawg
