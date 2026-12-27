#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Random.h"
#include "dawg/Realtime.h"
#include "dawg/Scales.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <span>

// The Random source, the modulation utilities and Voice Info (docs/design/voice-instrument-roadmap.md, B1 to B3, B5).
// Random is a source like the LFO, with a note input and an audio trigger; Math, Curve, Quantise and Slew read
// modulation signals on their signal inputs (A1) and give one out; Voice Info tells a voice where it is among the
// others; the Envelope Follower (B8) turns audio into modulation. In a voice graph each voice runs its own.

namespace dawg
{

namespace
{
constexpr double triggerThreshold = 0.01;
constexpr float toggleThreshold = 0.5f;
constexpr double msPerSecond = 1000.0;
constexpr float minRateMs = 1.0f;
constexpr float quarterNoteCycle = 13.0f; // "1/4" in lfoCycleChoices

[[nodiscard]] bool on (const ParamBlock& params, size_t index) noexcept
{
    return params.get (index) >= toggleThreshold;
}

[[nodiscard]] int choiceOf (const ParamBlock& params, size_t index, int count) noexcept
{
    return std::clamp (static_cast<int> (std::lround (params.get (index))), 0, count - 1);
}

// Writes one modulation value to both channels of an output.
void write (const AudioOutput& out, int s, float value) noexcept
{
    out[0][s] = value;
    out[1][s] = value;
}

// The zero position, as the LFO's (docs/design/modulation.md, M4): 0 puts -1..1 onto -1..0, 2 onto 0..1.
[[nodiscard]] float mapZero (float value, int zero) noexcept
{
    if (zero == 0)
        return (value - 1.0f) * 0.5f;

    if (zero == 2)
        return (value + 1.0f) * 0.5f;

    return value;
}

[[nodiscard]] float triggerLevel (const AudioInput& input, int sample) noexcept
{
    const auto left = input[0] != nullptr ? std::abs (input[0][sample]) : 0.0f;
    const auto right = input[1] != nullptr ? std::abs (input[1][sample]) : 0.0f;
    return std::max (left, right);
}

// A signal input's value at a sample (A1): the sum of its sources, silence when nothing feeds it.
[[nodiscard]] float signalAt (const ProcessContext& context, size_t port, int s) noexcept
{
    return port < context.audioInputs.size() && context.audioInputs[port][0] != nullptr
               ? context.audioInputs[port][0][s]
               : 0.0f;
}

// Gives a utility's first input out as it is, as a bypassed effect does.
void passThrough (const ProcessContext& context) noexcept
{
    for (int s = 0; s < context.numSamples; ++s)
        write (context.audioOutputs[0], s, signalAt (context, 0, s));
}

// ---------------------------------------------------------------------------------------------------------
// Random (B1, B2)

constexpr std::array<const char*, 3> randomModeChoices { "On trigger", "Stepped", "Smooth" };
constexpr std::array<const char*, 3> zeroChoices { "0%", "50%", "100%" };

// Off, then 2 to 24 levels.
constexpr std::array<const char*, 24> randomStepChoices { "Off", "2",  "3",  "4",  "5",  "6",  "7",  "8",
                                                          "9",   "10", "11", "12", "13", "14", "15", "16",
                                                          "17",  "18", "19", "20", "21", "22", "23", "24" };

constexpr std::array<ParamInfo, 9> randomParams { {
    { "mode", "Mode", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, randomModeChoices },
    { "sync", "Tempo sync", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "rateMs", "Rate", minRateMs, 10000.0f, 250.0f, ParamKind::continuous, "ms", 500.0f },
    { "cycle", "Cycle", 0.0f, static_cast<float> (lfoCycleChoices.size() - 1), quarterNoteCycle, ParamKind::choice, "",
      0.0f, lfoCycleChoices },
    { "steps", "Steps", 0.0f, static_cast<float> (randomStepChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      randomStepChoices },
    { "smoothMs", "Smoothing", 0.0f, 2000.0f, 0.0f, ParamKind::continuous, "ms", 100.0f },
    { "zero", "Zero", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, zeroChoices },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum RandomParam : size_t
{
    modeParam,
    syncParam,
    rateParam,
    cycleParam,
    stepsParam,
    smoothParam,
    zeroParam,
    seedParam,
    newPerPlayParam,
};

enum class RandomMode
{
    onTrigger,
    stepped,
    smooth,
};

const NodeDescriptor randomDescriptor { nodetype::random, "Random", modulationSourceInputs, modulationOutput,
                                        randomParams,     true,     NodeCategory::utility };

// A value quantised to `levels` evenly spaced levels from -1 to 1; fewer than 2 leaves it as it is.
[[nodiscard]] float quantiseLevels (float value, int levels) noexcept
{
    if (levels < 2)
        return value;

    const auto spacing = 2.0f / static_cast<float> (levels - 1);
    return std::clamp (std::round ((value + 1.0f) / spacing) * spacing - 1.0f, -1.0f, 1.0f);
}

// A Catmull-Rom spline through four values, between the middle two, at t from 0 to 1.
[[nodiscard]] float catmullRom (const std::array<float, 4>& p, float t) noexcept
{
    const auto t2 = t * t;
    const auto t3 = t2 * t;
    return 0.5f
           * (2.0f * p[1] + (p[2] - p[0]) * t + (2.0f * p[0] - 5.0f * p[1] + 4.0f * p[2] - p[3]) * t2
              + (3.0f * p[1] - p[0] - 3.0f * p[2] + p[3]) * t3);
}

class RandomNode final : public Node
{
public:
    RandomNode()
        : Node (randomDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_started = false;
        m_triggered = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            for (int s = 0; s < context.numSamples; ++s)
                write (out, s, 0.0f);

            return;
        }

        // The parameters are applied after prepare(), so the seed is read on the first block.
        if (! m_started)
        {
            start();
            m_started = true;
        }

        const auto mode = static_cast<RandomMode> (choiceOf (params(), modeParam, 3));
        const auto levels = choiceOf (params(), stepsParam, static_cast<int> (randomStepChoices.size())) + 1;
        const auto zero = choiceOf (params(), zeroParam, 3);
        const auto smoothMs = std::max (0.0f, params().get (smoothParam));
        const auto smoothing =
            mode != RandomMode::smooth && smoothMs > 0.0f
                ? static_cast<float> (std::exp (-msPerSecond / (static_cast<double> (smoothMs) * m_sampleRate)))
                : 0.0f;
        const auto increment = phaseIncrement (context);

        const auto* trigger = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t next = 0;

        // The state, kept local for the block: members could be overwritten by the stores to the output, as far as the
        // compiler knows, so it would load and store them every sample.
        auto points = m_points;
        auto phase = m_phase;
        auto value = m_value;
        auto snap = m_snap;
        auto triggered = m_triggered;
        // The next value: the stepped modes hold points[1]; Smooth runs between points[1] and points[2].
        const auto advance = [this, &points] { points = { points[1], points[2], points[3], m_random.bipolar() }; };

        for (int s = 0; s < context.numSamples; ++s)
        {
            // A note start (not a tied one, A6) or a rising edge on the trigger input: a new value, and the stepped
            // modes start their period again.
            auto fire = false;

            for (; next < events.size() && events[next].sampleOffset <= s; ++next)
                fire = fire || (events[next].type == NoteEventType::noteOn && events[next].onset != NoteOnset::tied);

            const auto level = trigger != nullptr ? triggerLevel (*trigger, s) : 0.0f;
            const auto high = level > triggerThreshold;
            fire = fire || (high && ! triggered);
            triggered = high;

            if (fire)
            {
                advance();
                phase = 0.0;
            }

            const auto raw = mode == RandomMode::smooth
                                 ? std::clamp (catmullRom (points, static_cast<float> (phase)), -1.0f, 1.0f)
                                 : points[1];
            const auto target = quantiseLevels (raw, levels);

            value = snap ? target : target + (value - target) * smoothing;
            snap = false;
            write (out, s, mapZero (value, zero));

            if (mode != RandomMode::onTrigger)
            {
                phase += increment;

                if (phase >= 1.0)
                {
                    phase -= std::floor (phase);
                    advance();
                }
            }
        }

        m_points = points;
        m_phase = phase;
        m_value = value;
        m_snap = snap;
        m_triggered = triggered;
    }

private:
    // Seeds the generator (A3): the node's seed for this note, or a new one on every play.
    void start() noexcept
    {
        const auto own =
            on (params(), newPerPlayParam) ? freshSeed() : static_cast<juce::uint64> (params().get (seedParam));
        m_random.seed (randomSeed (own));

        for (auto& point : m_points)
            point = m_random.bipolar();

        m_phase = 0.0;
        m_snap = true;
    }

    // How far a sample moves through a period: free at the rate, or synced to a note length while the transport runs.
    [[nodiscard]] double phaseIncrement (const ProcessContext& context) const noexcept
    {
        if (on (params(), syncParam) && context.transport != nullptr && context.numSamples > 0)
        {
            const auto& transport = *context.transport;
            const auto ticksPerSample = (transport.endTick - transport.startTick) / context.numSamples;
            const auto beats = lfoCycleBeats[static_cast<size_t> (
                choiceOf (params(), cycleParam, static_cast<int> (lfoCycleBeats.size())))];
            return ticksPerSample / static_cast<double> (ticksPerBeat) / beats;
        }

        const auto rateMs = static_cast<double> (std::max (minRateMs, params().get (rateParam)));
        return m_sampleRate > 0.0 ? msPerSecond / (rateMs * m_sampleRate) : 0.0;
    }

    double m_sampleRate = 48000.0;
    Random m_random;
    std::array<float, 4> m_points {}; // the last value, the one held, and the next two
    double m_phase = 0.0;
    float m_value = 0.0f;
    bool m_started = false;
    bool m_snap = true;
    bool m_triggered = false;
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Math (B3)

constexpr std::array<PortInfo, 2> mathInputs { {
    { PortType::modulation, "In", 1, true },
    { PortType::modulation, "B", 1, true },
} };

constexpr std::array<const char*, 5> combineChoices { "Off", "Add", "Multiply", "Minimum", "Maximum" };

constexpr std::array<ParamInfo, 4> mathParams { {
    { "invert", "Invert", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "scale", "Scale", -200.0f, 200.0f, 100.0f, ParamKind::continuous, "%" },
    { "offset", "Offset", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "combine", "With B", 0.0f, 4.0f, 0.0f, ParamKind::choice, "", 0.0f, combineChoices },
} };

enum MathParam : size_t
{
    invertParam,
    scaleParam,
    offsetParam,
    combineParam,
};

const NodeDescriptor mathDescriptor { nodetype::math, "Math", mathInputs,           modulationOutput,
                                      mathParams,     true,   NodeCategory::utility };

class MathNode final : public Node
{
public:
    MathNode()
        : Node (mathDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_scale.prepare (spec.sampleRate);
        m_offset.prepare (spec.sampleRate);
    }

    void reset() noexcept override
    {
        m_scale.reset();
        m_offset.reset();
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        if (m_bypassed.load())
        {
            passThrough (context);
            return;
        }

        const auto& out = context.audioOutputs[0];
        const auto sign = on (params(), invertParam) ? -1.0f : 1.0f;
        m_scale.begin (params().get (scaleParam) / 100.0f * sign);
        m_offset.begin (params().get (offsetParam) / 100.0f);
        const auto combine = choiceOf (params(), combineParam, static_cast<int> (combineChoices.size()));

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto a = signalAt (context, 0, s) * m_scale.next (s) + m_offset.next (s);
            const auto b = signalAt (context, 1, s);
            auto value = a;

            switch (combine)
            {
                case 1:
                    value = a + b;
                    break;
                case 2:
                    value = a * b;
                    break;
                case 3:
                    value = std::min (a, b);
                    break;
                case 4:
                    value = std::max (a, b);
                    break;
                default:
                    break;
            }

            write (out, s, std::clamp (value, -1.0f, 1.0f));
        }
    }

private:
    ParamRamp m_scale; // negative while inverted
    ParamRamp m_offset;
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Curve (B3)

constexpr std::array<PortInfo, 1> oneSignalInput { { { PortType::modulation, "In", 1, true } } };

const NodeDescriptor curveDescriptor { nodetype::modCurve,   "Curve", oneSignalInput, modulationOutput, {}, true,
                                       NodeCategory::utility };

class CurveNode final : public Node
{
public:
    CurveNode()
        : Node (curveDescriptor)
    {
    }

    void prepare (const ProcessSpec& /*spec*/) override {}

    void configure (const GraphNode& node) override
    {
        m_bypassed.store (node.bypassed);

        // An empty curve is published too: it means the identity.
        m_shape.publish (std::make_shared<const Curve> (node.modulationShape));
    }

    void process (const ProcessContext& context) noexcept override
    {
        if (m_bypassed.load())
        {
            passThrough (context);
            return;
        }

        const auto& out = context.audioOutputs[0];
        const auto* shape = m_shape.acquire();

        // No curve is the identity.
        if (shape == nullptr || shape->empty())
        {
            for (int s = 0; s < context.numSamples; ++s)
                write (out, s, std::clamp (signalAt (context, 0, s), -1.0f, 1.0f));

            return;
        }

        // An input that holds still (a note's velocity) is looked up once, and one that moves along a straight segment
        // (an envelope) finds the segment once.
        std::span<const CurvePoint> segment;
        std::optional<float> last;
        auto value = 0.0f;

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto in = std::clamp (signalAt (context, 0, s), -1.0f, 1.0f);

            if (! last.has_value() || ! juce::exactlyEqual (in, *last))
            {
                last = in;
                value = remap (*shape, in, segment);
            }

            write (out, s, value);
        }
    }

private:
    // The input from -1 to 1 across the curve's times, its value the output. `segment` is the straight segment the
    // last input lay in, if it did; an input still inside it needs no search.
    [[nodiscard]] static float remap (const Curve& shape, float in, std::span<const CurvePoint>& segment) noexcept
    {
        const auto time = (static_cast<double> (in) + 1.0) * 0.5 * static_cast<double> (modulationShapeTicks);

        if (segment.empty() || time <= static_cast<double> (segment.front().time)
            || time >= static_cast<double> (segment.back().time))
            segment = straightSegmentAt (shape, time);

        const auto value = segment.empty() ? evaluateCurve (shape, time, 0.0) : alongSegment (segment, time);
        return static_cast<float> (std::clamp (value, -1.0, 1.0));
    }

    // The two points of the straight segment a time lies in, or nothing where the curve is bent or level.
    [[nodiscard]] static std::span<const CurvePoint> straightSegmentAt (const Curve& shape, double time) noexcept
    {
        if (time <= static_cast<double> (shape.front().time))
            return {};

        const auto next = std::upper_bound (shape.begin(), shape.end(), time, [] (double t, const CurvePoint& p)
                                            { return t < static_cast<double> (p.time); });

        if (next == shape.end() || std::prev (next)->shape != CurveShape::linear)
            return {};

        return std::span (shape).subspan (static_cast<size_t> (next - shape.begin()) - 1, 2);
    }

    // As evaluateCurve() works a straight segment out, to the bit.
    [[nodiscard]] static double alongSegment (std::span<const CurvePoint> segment, double time) noexcept
    {
        const auto& from = segment.front();
        const auto& to = segment.back();
        const auto x = (time - static_cast<double> (from.time)) / static_cast<double> (to.time - from.time);
        return from.value + (to.value - from.value) * x;
    }

    SnapshotExchange<Curve> m_shape;
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Quantise (B3)

constexpr std::array<const char*, 2> quantiseModeChoices { "Steps", "Scale" };
constexpr std::array<const char*, 12> rootChoices { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

constexpr auto scaleChoices = []
{
    std::array<const char*, scales.size()> names {};

    for (size_t i = 0; i < names.size(); ++i)
        names[i] = scales[i].name;

    return names;
}();

constexpr std::array<ParamInfo, 4> quantiseParams { {
    { "mode", "Mode", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, quantiseModeChoices },
    { "steps", "Steps", 1.0f, 48.0f, 4.0f, ParamKind::integer },
    { "scale", "Scale", 0.0f, static_cast<float> (scales.size() - 1), 0.0f, ParamKind::choice, "", 0.0f, scaleChoices },
    { "root", "Root", 0.0f, 11.0f, 0.0f, ParamKind::choice, "", 0.0f, rootChoices },
} };

enum QuantiseParam : size_t
{
    quantiseModeParam,
    quantiseStepsParam,
    quantiseScaleParam,
    quantiseRootParam,
};

const NodeDescriptor quantiseDescriptor { nodetype::quantise, "Quantise", oneSignalInput,       modulationOutput,
                                          quantiseParams,     true,       NodeCategory::utility };

class QuantiseNode final : public Node
{
public:
    QuantiseNode()
        : Node (quantiseDescriptor)
    {
    }

    void prepare (const ProcessSpec& /*spec*/) override {}

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        if (m_bypassed.load())
        {
            passThrough (context);
            return;
        }

        const auto& out = context.audioOutputs[0];
        const auto toScale = choiceOf (params(), quantiseModeParam, 2) == 1;
        const auto steps = static_cast<float> (std::max (1L, std::lround (params().get (quantiseStepsParam))));
        const auto mask =
            scales[static_cast<size_t> (choiceOf (params(), quantiseScaleParam, static_cast<int> (scales.size())))]
                .mask;
        const auto root = choiceOf (params(), quantiseRootParam, 12);

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto in = signalAt (context, 0, s);
            write (out, s, toScale ? toScaleKey (in, root, mask) : std::round (in * steps) / steps);
        }
    }

private:
    // A pitch signal (Note Expression's) moved to the nearest key of the scale.
    [[nodiscard]] static float toScaleKey (float in, int root, std::uint16_t mask) noexcept
    {
        const auto pitch = pitchSignalCentre + static_cast<double> (in) * pitchSignalRange;
        const auto key = static_cast<int> (std::lround (std::clamp (pitch, -1000.0, 1000.0)));
        return static_cast<float> (pitchSignal (lockToScale (key, root, mask, ScaleDirection::nearest)));
    }

    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Slew (B3)

constexpr std::array<ParamInfo, 2> slewParams { {
    { "riseMs", "Rise", 0.0f, 10000.0f, 100.0f, ParamKind::continuous, "ms", 500.0f },
    { "fallMs", "Fall", 0.0f, 10000.0f, 100.0f, ParamKind::continuous, "ms", 500.0f },
} };

const NodeDescriptor slewDescriptor { nodetype::slew, "Slew", oneSignalInput,       modulationOutput,
                                      slewParams,     true,   NodeCategory::utility };

class SlewNode final : public Node
{
public:
    SlewNode()
        : Node (slewDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override { m_started = false; }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        // Bypassed, it stays with its input, so that it goes on from there.
        if (m_bypassed.load())
        {
            passThrough (context);
            m_started = false;
            return;
        }

        const auto& out = context.audioOutputs[0];

        // The most a sample moves: a whole swing from -1 to 1 takes the rise or fall time.
        const auto limit = [this] (float ms)
        {
            return ms > 0.0f ? static_cast<float> (2.0 * msPerSecond / (static_cast<double> (ms) * m_sampleRate))
                             : 2.0f;
        };
        const auto rise = limit (params().get (0));
        const auto fall = limit (params().get (1));

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto in = signalAt (context, 0, s);

            if (! m_started)
            {
                m_value = in;
                m_started = true;
            }

            m_value += std::clamp (in - m_value, -fall, rise);
            write (out, s, m_value);
        }
    }

private:
    double m_sampleRate = 48000.0;
    float m_value = 0.0f;
    bool m_started = false; // the first sample starts where the input is
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Voice Info (B5)

constexpr std::array<PortInfo, 1> voiceInfoInputs { { { PortType::events, "Notes" } } };

constexpr std::array<PortInfo, 3> voiceInfoOutputs { {
    { PortType::modulation, "Voice" },
    { PortType::modulation, "Round robin" },
    { PortType::modulation, "Unison" },
} };

constexpr std::array<const char*, 2> voiceInfoRangeChoices { "0 to 1", "-1 to 1" };

constexpr std::array<ParamInfo, 2> voiceInfoParams { {
    { "range", "Range", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, voiceInfoRangeChoices },
    { "cycle", "Round robin", 2.0f, 16.0f, 2.0f, ParamKind::integer },
} };

enum VoiceInfoParam : size_t
{
    rangeParam,
    robinCycleParam,
};

const NodeDescriptor voiceInfoDescriptor { nodetype::voiceInfo, "Voice Info", voiceInfoInputs,      voiceInfoOutputs,
                                           voiceInfoParams,     true,         NodeCategory::utility };

class VoiceInfoNode final : public Node
{
public:
    VoiceInfoNode()
        : Node (voiceInfoDescriptor)
    {
    }

    void prepare (const ProcessSpec& /*spec*/) override { reset(); }

    void reset() noexcept override
    {
        m_notes = 0;
        m_voice = 0;
        m_robin = 0;
        m_unison = 0;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto bypassed = m_bypassed.load(); // gives 0, but goes on counting notes
        const auto bipolar = choiceOf (params(), rangeParam, 2) == 1;
        const auto cycle = std::clamp (static_cast<int> (std::lround (params().get (robinCycleParam))), 2, 16);
        const auto* info = context.voiceInfo;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t next = 0;

        // Index i of n, scaled to 0..1 or -1..1; a lone index is 0 either way.
        const auto scaled = [bipolar, bypassed] (int index, int count)
        {
            if (bypassed || count < 2)
                return 0.0f;

            const auto position = static_cast<float> (index) / static_cast<float> (count - 1);
            return bipolar ? 2.0f * position - 1.0f : position;
        };

        for (int s = 0; s < context.numSamples; ++s)
        {
            for (; next < events.size() && events[next].sampleOffset <= s; ++next)
            {
                if (events[next].type != NoteEventType::noteOn)
                    continue;

                // In a Voice Instrument's slot, the instrument counts the notes; elsewhere this node does.
                const auto number = info != nullptr ? info->noteNumber : m_notes;
                ++m_notes;
                m_voice = info != nullptr ? info->slotIndex : 0;
                m_robin = static_cast<int> (number % static_cast<juce::uint32> (cycle));
                m_unison = info != nullptr ? info->unisonIndex : 0;
                m_voices = info != nullptr ? info->slotCount : 1;
                m_unisons = info != nullptr ? info->unisonCount : 1;
            }

            write (context.audioOutputs[0], s, scaled (m_voice, m_voices));
            write (context.audioOutputs[1], s, scaled (m_robin, cycle));
            write (context.audioOutputs[2], s, scaled (m_unison, m_unisons));
        }
    }

private:
    juce::uint32 m_notes = 0; // the note-ons seen, outside a Voice Instrument
    int m_voice = 0;
    int m_voices = 1;
    int m_robin = 0;
    int m_unison = 0;
    int m_unisons = 1;
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Envelope Follower (B8)

// In is wired inside the graph; Key is the key input that another track's key send feeds (docs/design/sidechain.md,
// K4). The follower follows the louder of the two.
constexpr std::array<PortInfo, 2> followerInputs { {
    { PortType::audio, "In" },
    { PortType::audio, "Key" },
} };

constexpr std::array<ParamInfo, 3> followerParams { {
    { "attackMs", "Attack", 0.0f, 1000.0f, 10.0f, ParamKind::continuous, "ms", 100.0f },
    { "releaseMs", "Release", 0.0f, 5000.0f, 150.0f, ParamKind::continuous, "ms", 500.0f },
    { "gainDb", "Gain", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
} };

enum FollowerParam : size_t
{
    followerAttackParam,
    followerReleaseParam,
    followerGainParam,
};

const NodeDescriptor followerDescriptor { nodetype::envelopeFollower, "Envelope Follower", followerInputs,
                                          modulationOutput,           followerParams,      true,
                                          NodeCategory::utility };

class EnvelopeFollowerNode final : public Node
{
public:
    EnvelopeFollowerNode()
        : Node (followerDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_gain.prepare (spec.sampleRate);
        reset();
    }

    void reset() noexcept override
    {
        m_level = 0.0f;
        m_gain.reset();
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        // A one-pole step per sample that covers about 63 % of the way in the given time; all of it for none.
        const auto coefficient = [this] (float ms)
        {
            return ms > 0.0f
                       ? static_cast<float> (1.0 - std::exp (-msPerSecond / (static_cast<double> (ms) * m_sampleRate)))
                       : 1.0f;
        };
        const auto attack = coefficient (params().get (followerAttackParam));
        const auto release = coefficient (params().get (followerReleaseParam));
        const auto bypassed = m_bypassed.load(); // gives 0, but goes on following
        m_gain.begin (std::pow (10.0f, params().get (followerGainParam) / 20.0f));

        const auto levelOf = [&context] (size_t port, int s)
        {
            if (port >= context.audioInputs.size())
                return 0.0f;

            const auto& input = context.audioInputs[port];
            const auto left = input[0] != nullptr ? std::abs (input[0][s]) : 0.0f;
            const auto right = input[1] != nullptr ? std::abs (input[1][s]) : 0.0f;
            return std::max (left, right);
        };

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto in = std::max (levelOf (0, s), levelOf (1, s));
            m_level += (in - m_level) * (in > m_level ? attack : release);
            const auto value = std::clamp (m_level * m_gain.next (s), 0.0f, 1.0f);
            write (context.audioOutputs[0], s, bypassed ? 0.0f : value);
        }
    }

private:
    double m_sampleRate = 48000.0;
    float m_level = 0.0f;
    ParamRamp m_gain;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerModulationUtilities (NodeRegistry& registry)
{
    registry.add (randomDescriptor, [] { return std::make_unique<RandomNode>(); });
    registry.add (mathDescriptor, [] { return std::make_unique<MathNode>(); });
    registry.add (curveDescriptor, [] { return std::make_unique<CurveNode>(); });
    registry.add (quantiseDescriptor, [] { return std::make_unique<QuantiseNode>(); });
    registry.add (slewDescriptor, [] { return std::make_unique<SlewNode>(); });
    registry.add (voiceInfoDescriptor, [] { return std::make_unique<VoiceInfoNode>(); });
    registry.add (followerDescriptor, [] { return std::make_unique<EnvelopeFollowerNode>(); });
}

} // namespace dawg
