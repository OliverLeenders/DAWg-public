#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Sequence.h"
#include "dawg/VarUtils.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>

// Low-pass Gate (docs/design/sound-nodes.md, ND14): a lamp shines on two light-sensitive resistors, and through them the sound
// charges two capacitors. In the dark the resistors let nothing through; the more light there is, the more of the highs come with
// the lows. The resistors answer light within a few milliseconds and forget it slowly, the slower the darker it gets, so a flash
// of the lamp closes the way a struck thing dies away: highs first, and sooner the softer it was struck.
//
// The circuit and its values are those Parker and D'Angelo published for the Buchla 292 (A digital model of the Buchla
// lowpass-gate, DAFx-13). Each capacitor is worked out by the trapezoidal rule with a state of its own, so the resistors can move
// at every sample. The light is worked out every 8 samples, and the resistors' conductance moves evenly in between.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 2> gatePorts { { { PortType::audio, "Audio", adaptiveChannels },
                                                { PortType::events, "Notes" } } };
constexpr std::array<PortInfo, 1> output { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr auto inputs = withModulationInputs (gatePorts);
constexpr int updateInterval = 8;

constexpr std::array<const char*, 3> gateModes { "Both", "Low-pass", "Gate" };

constexpr std::array<ParamInfo, 7> gateParams { {
    { "mode", "Mode", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, gateModes },
    { "strike", "Strike", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },     // the flash a note sets off
    { "velocity", "Velocity", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" }, // how much weaker a soft note's is
    { "open", "Open", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },          // light that stays, for a cable
    { "decay", "Decay", 20.0f, 10000.0f, 600.0f, ParamKind::continuous, "ms", 600.0f },
    { "colour", "Colour", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "resonance", "Resonance", 0.0f, 100.0f, 60.0f, ParamKind::continuous, "%" }, // Low-pass only
} };

enum GateParam : size_t
{
    modeParam,
    strikeParam,
    velocityParam,
    openParam,
    decayParam,
    colourParam,
    resonanceParam
};

enum class GateMode
{
    both,
    lowPass,
    gate
};

const NodeDescriptor gateDescriptor { nodetype::lowPassGate, "Low-pass Gate", inputs, output, gateParams, true,
                                      NodeCategory::effect };

// The circuit in kilohms, millisiemens and nanofarads.
constexpr double firstCapacitor = 0.22;      // where the two resistors meet
constexpr double secondCapacitor = 1.0;      // after them, at the output
constexpr double feedbackCapacitor = 4.7;    // from the output back to the first, in Low-pass
constexpr double loadResistor = 5000.0;      // at the output: what the closed resistors lose the sound against
constexpr double gateLoadResistor = 5.0;     // the same in Gate, where they lose all of it before the highs go
constexpr double nanofaradsToMilli = 1.0e-6; // nF at 1 Hz in millisiemens

// The resistors for the lamp's current, fitted to the part's data sheet: 3.464 / I^1.4 + 1136 ohms, at most 40 mA.
constexpr double brightestAmps = 0.04;
constexpr double lightExponent = 1.4;
constexpr double lightScale = 0.003464;
constexpr double leastResistance = 1.136212;

// How the light is seen: up within about two milliseconds, for a flash of ten.
constexpr double riseSeconds = 0.002;
constexpr double flashSeconds = 0.01;

// It is forgotten at a rate that falls with the root of what is left of it, down to this share of the fastest: without a last
// share the tail would never end. Decay is the time from full light to a hundredth of it, which this many time constants take.
constexpr double slowestShare = 0.08;
constexpr double constantsPerDecay = 13.56;
constexpr double dark = 1.0e-7;

// Near the most feedback the circuit holds without whistling by itself.
constexpr double mostResonance = 0.97;

// The light for a control's position: the ear hears the resistance, which moves with a power of the light.
[[nodiscard]] double lightFor (double position) noexcept
{
    const auto x = std::clamp (position, 0.0, 1.0);
    return x * x * x * x;
}

[[nodiscard]] double conductanceFor (double light) noexcept
{
    if (light <= 0.0)
        return 0.0;

    const auto current = std::pow (light * brightestAmps, lightExponent);
    return current / (lightScale + leastResistance * current);
}

// What tanh leaves of a value, as a share of it. The error stays below 3 %.
[[nodiscard]] double limitedShare (double x) noexcept
{
    const auto square = std::min (x * x, 9.0);
    const auto share = (27.0 + square) / (27.0 + 9.0 * square);
    return std::abs (x) <= 3.0 ? share : 1.0 / std::abs (x);
}

/**
    What the light-sensitive resistors make of the lamp: a level from 0 to 1.
*/
class Light
{
public:
    void prepare (double sampleRate) noexcept
    {
        m_step = updateInterval / sampleRate;
        m_rise = 1.0 - std::exp (-m_step / riseSeconds);
        m_flashSteps = std::max (1, static_cast<int> (std::lround (flashSeconds / m_step)));
        reset();
    }

    void reset() noexcept
    {
        m_level = 0.0;
        m_flash = 0.0;
        m_flashLeft = 0;
    }

    void strike (double light) noexcept
    {
        m_flash = light;
        m_flashLeft = m_flashSteps;
    }

    [[nodiscard]] bool isDark() const noexcept { return m_level <= 0.0 && m_flashLeft == 0; }

    // Moves on by one update, with the lamp at `lamp` apart from the flash.
    [[nodiscard]] double advance (double lamp, double decaySeconds) noexcept
    {
        auto target = lamp;

        if (m_flashLeft > 0)
        {
            --m_flashLeft;
            target = std::max (target, m_flash);
        }

        if (target >= m_level)
        {
            m_level += (target - m_level) * m_rise;
        }
        else
        {
            const auto rate = slowestShare + (1.0 - slowestShare) * std::sqrt (m_level);
            const auto x = rate * m_step * constantsPerDecay / decaySeconds;
            m_level += (target - m_level) * x / (1.0 + 0.5 * x);
        }

        if (target <= 0.0 && m_level < dark)
            m_level = 0.0;

        return m_level;
    }

private:
    double m_step = 0.0;
    double m_rise = 1.0;
    double m_level = 0.0;
    double m_flash = 0.0;
    int m_flashSteps = 1;
    int m_flashLeft = 0;
};

// The capacitors of one side of the sound. Each one's state is the voltage it asks for next (trapezoidal rule).
struct Side
{
    double first = 0.0;
    double second = 0.0;
    double feedback = 0.0;
    double last = 0.0; // the output

    [[nodiscard]] bool isQuiet() const noexcept
    {
        constexpr double quiet = 1.0e-9;
        return std::abs (first) < quiet && std::abs (second) < quiet && std::abs (last) < quiet;
    }
};

class LowPassGateNode final : public Node
{
public:
    LowPassGateNode()
        : Node (gateDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_light.prepare (spec.sampleRate);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        m_light.reset();
        m_sides = {};

        for (auto& ramp : m_ramps)
            ramp.reset();

        m_untilUpdate = 0;
        m_conductance = 0.0;
        m_conductanceStep = 0.0;
        m_meter.store (0.0f, std::memory_order_relaxed);
    }

    // Not while the light still falls: it would go on from there long after its note.
    [[nodiscard]] bool canPause() const noexcept override { return m_light.isDark(); }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    [[nodiscard]] juce::var meters() const override
    {
        return makeObject ({ { "light", m_meter.load (std::memory_order_relaxed) } });
    }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const auto channels = static_cast<size_t> (std::clamp (context.channels, 1, 2));

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < channels; ++ch)
                if (in[ch] != out[ch])
                    juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);

            return;
        }

        for (size_t i = 0; i < m_ramps.size(); ++i)
            m_ramps[i].begin (params().get (i), context.modulatedValues (i));

        const auto mode =
            static_cast<GateMode> (std::clamp (static_cast<int> (std::lround (params().get (modeParam))), 0, 2));
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t next = 0;

        for (int s = 0; s < context.numSamples;)
        {
            auto velocity = -1.0f;

            for (; next < events.size() && events[next].sampleOffset <= s; ++next)
                if (events[next].type == NoteEventType::noteOn && events[next].onset != NoteOnset::tied)
                    velocity = events[next].note != nullptr ? events[next].note->velocity : 1.0f;

            // A note is struck on its own sample, so the light is worked out from there.
            if (velocity >= 0.0f)
                m_untilUpdate = 0;

            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = updateInterval;

            auto count = std::min (m_untilUpdate, context.numSamples - s);

            if (next < events.size())
                count = std::min (count, std::max (1, events[next].sampleOffset - s));

            m_untilUpdate -= count;
            Values now {};

            for (size_t i = 0; i < now.size(); ++i)
                now[i] = m_ramps[i].advance (s, count);

            if (starts)
                update (now, mode, velocity);

            render (in, out, channels, s, count);
            s += count;
        }
    }

private:
    using Values = std::array<float, gateParams.size()>;

    void update (const Values& now, GateMode mode, float velocity) noexcept
    {
        const auto share = [&now] (size_t i) { return std::clamp (static_cast<double> (now[i]) / 100.0, -1.0, 1.0); };

        if (velocity >= 0.0f)
            m_light.strike (lightFor (share (strikeParam)
                                      * (1.0 - share (velocityParam) * (1.0 - static_cast<double> (velocity)))));

        const auto decay = std::max (0.02, static_cast<double> (now[decayParam]) / 1000.0);
        const auto light = m_light.advance (lightFor (share (openParam)), decay);
        const auto target = conductanceFor (light);
        m_conductanceStep = (target - m_conductance) / updateInterval;
        m_meter.store (static_cast<float> (std::sqrt (std::sqrt (light))), std::memory_order_relaxed);

        // Colour makes the capacitors up to four times smaller or larger: the same light then lets more or fewer highs through.
        const auto size = 2.0 * m_sampleRate * nanofaradsToMilli * std::exp2 (-2.0 * share (colourParam));
        const auto lowPass = mode == GateMode::lowPass;
        const auto loadOhms = mode == GateMode::gate ? gateLoadResistor : loadResistor;
        m_first = size * firstCapacitor;
        m_second = size * secondCapacitor;
        m_feedback = lowPass ? size * feedbackCapacitor : 0.0;
        m_load = 1.0 / loadOhms;

        // As loud fully open in each mode.
        m_gain = 1.0 + 2.0 * leastResistance / loadOhms;

        // The feedback that would just whistle grows as the gate closes, up to what an amplifier could still give.
        if (lowPass)
        {
            const auto closed = target > 0.0 ? std::min (m_load / target, 4.0) : 4.0;
            const auto whistles =
                (2.0 * secondCapacitor + (firstCapacitor + feedbackCapacitor) * (1.0 + closed)) / feedbackCapacitor;
            m_amount = mostResonance * std::max (0.0, share (resonanceParam)) * whistles;
        }
        else
        {
            m_amount = 0.0;
        }
    }

    // Up to 8 samples, until the next update.
    void render (const AudioInput& in, const AudioOutput& out, size_t channels, int start, int count) noexcept
    {
        if (m_light.isDark() && m_conductance <= 0.0
            && std::ranges::all_of (m_sides, [] (const Side& side) { return side.isQuiet(); }))
        {
            m_sides = {};

            for (size_t ch = 0; ch < channels; ++ch)
                std::fill_n (out[ch] + start, count, 0.0f);

            return;
        }

        for (int i = start; i < start + count; ++i)
        {
            m_conductance = std::max (0.0, m_conductance + m_conductanceStep);
            const auto g = m_conductance;
            const auto meeting = 2.0 * g + m_first + m_feedback;
            const auto after = g + m_load + m_second;

            for (size_t ch = 0; ch < channels; ++ch)
            {
                auto& side = m_sides[ch];
                const auto amount = m_amount > 0.0 ? m_amount * limitedShare (side.last) : 0.0;

                // The currents at the two capacitors' ends, both unknowns at once.
                const auto into =
                    g * static_cast<double> (in[ch][i]) + m_first * side.first + m_feedback * side.feedback;
                const auto y =
                    (g * into + m_second * side.second * meeting) / (after * meeting - g * (g + m_feedback * amount));
                const auto x = (into + (g + m_feedback * amount) * y) / meeting;

                side.first = 2.0 * x - side.first;
                side.second = 2.0 * y - side.second;
                side.feedback = m_feedback > 0.0 ? 2.0 * (x - amount * y) - side.feedback : x - amount * y;
                side.last = y;
                out[ch][i] = static_cast<float> (m_gain * y);
            }
        }
    }

    double m_sampleRate = 48000.0;
    Light m_light;
    std::array<Side, 2> m_sides;
    std::array<ParamRamp, gateParams.size()> m_ramps;
    int m_untilUpdate = 0;
    double m_conductance = 0.0; // of each resistor, in millisiemens
    double m_conductanceStep = 0.0;
    double m_first = 0.0; // the capacitors, as conductances at this sample rate
    double m_second = 0.0;
    double m_feedback = 0.0;
    double m_load = 0.0;
    double m_amount = 0.0; // of the output that goes back
    double m_gain = 1.0;
    std::atomic<float> m_meter { 0.0f }; // the light, on the scale of Strike and Open
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerLowPassGate (NodeRegistry& registry)
{
    registry.add (gateDescriptor, [] { return std::make_unique<LowPassGateNode>(); });
}

} // namespace dawg
