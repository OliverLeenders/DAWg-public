#include "ShiftLoop.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <memory>
#include <numbers>

// Frequency Shifter (docs/design/modern-bass.md, MB7): moves every overtone by the same number of hertz, where a pitch shifter
// multiplies them all by the same number.
//
// Two chains of all-passes give the sound twice, a quarter of a cycle apart at every frequency. Together they are a vector that
// turns with the sound, and turning it further, by a sine and a cosine at the shift, adds the shift to each of its frequencies.
// No latency, but like all such chains they delay low notes more than high ones.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> input { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr std::array<PortInfo, 1> output { { { PortType::audio, "Audio" } } };
constexpr auto inputs = withModulationInputs (input);
constexpr int updateInterval = 16;

// Left and right side by side: the all-passes take most of the time, and both sides' go at once.
using Lanes = juce::dsp::SIMDRegister<double>;
static_assert (Lanes::SIMDNumElements >= 2);

struct alignas (Lanes::SIMDRegisterSize) Sides
{
    std::array<double, Lanes::SIMDNumElements> values {};

    [[nodiscard]] Lanes load() const noexcept { return Lanes::fromRawArray (values.data()); }
    void store (Lanes lanes) noexcept { lanes.copyToRawArray (values.data()); }
};

constexpr std::array<ParamInfo, 5> shifterParams { {
    { "shift", "Shift", -2000.0f, 2000.0f, 100.0f, ParamKind::continuous, "Hz" },
    { "fine", "Fine", -10.0f, 10.0f, 0.0f, ParamKind::continuous, "Hz" },
    { "spread", "Spread", 0.0f, 2000.0f, 0.0f, ParamKind::continuous, "Hz",
      20.0f }, // up on the left, down on the right
    { "feedback", "Feedback", 0.0f, 90.0f, 0.0f, ParamKind::continuous, "%" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum ShifterParam : size_t
{
    shiftParam,
    fineParam,
    spreadParam,
    feedbackParam,
    mixParam
};

const NodeDescriptor shifterDescriptor {
    nodetype::frequencyShifter, "Frequency Shifter", inputs, output, shifterParams, true, NodeCategory::effect
};

// All-passes in both chains together. With twelve the two stay a quarter of a cycle apart from 20 Hz up so closely that what is
// left of the shift in the wrong direction is 67 dB down at 48 kHz.
constexpr size_t sectionCount = 12;
constexpr double lowestHz =
    20.0; // below, the chains aren't a quarter of a cycle apart, and a sound that came back would grow

/**
    The all-passes' coefficients, those of the two chains in turn: an elliptic half-band filter's, whose two branches are a
    quarter of a cycle apart once every other sign is turned round (Valenzuela and Constantinides, 1983).

    @param edge  The lowest frequency that has to be right, as a share of the sample rate.
    @return      The coefficients.
*/
[[nodiscard]] std::array<double, sectionCount> quadratureCoefficients (double edge) noexcept
{
    constexpr double pi = std::numbers::pi;
    const auto tangent = std::tan (pi / 4.0 * (1.0 - 4.0 * edge));
    const auto k = tangent * tangent;
    const auto root = std::pow (1.0 - k * k, 0.25);
    const auto e = 0.5 * (1.0 - root) / (1.0 + root);
    const auto nome = e + 2.0 * std::pow (e, 5.0) + 15.0 * std::pow (e, 9.0) + 150.0 * std::pow (e, 13.0);
    std::array<double, sectionCount> result {};

    for (size_t i = 0; i < sectionCount; ++i)
    {
        const auto angle = static_cast<double> (i + 1) * pi / static_cast<double> (2 * sectionCount + 1);
        auto top = std::sin (angle);
        auto bottom = 0.5;
        auto sign = -1.0;

        // The terms shrink with the square of their number.
        for (int j = 1; j < 40; ++j)
        {
            top += sign * std::pow (nome, j * (j + 1)) * std::sin ((2 * j + 1) * angle);
            bottom += sign * std::pow (nome, j * j) * std::cos (2 * j * angle);
            sign = -sign;
        }

        const auto w = std::pow (nome, 0.25) * top / bottom;
        const auto x = std::sqrt ((1.0 - w * w * k) * (1.0 - w * w / k)) / (1.0 + w * w);
        result[i] = (1.0 - x) / (1.0 + x);
    }

    return result;
}

/**
    Gives two sounds, the sides, and the same sounds a quarter of a cycle later, at every frequency from lowestHz up.
*/
class Quadrature
{
public:
    struct Pair
    {
        Lanes ahead;
        Lanes behind;
    };

    void prepare (double sampleRate) noexcept
    {
        const auto all = quadratureCoefficients (lowestHz / sampleRate);

        for (size_t i = 0; i < all.size(); ++i)
            m_chains[i % 2].coefficients[i / 2] = Lanes::expand (all[i]);

        reset();
    }

    void reset() noexcept
    {
        for (auto& chain : m_chains)
            for (auto& two : chain.past)
                two.fill (Lanes::expand (0.0));

        m_last = Lanes::expand (0.0);
    }

    [[nodiscard]] Pair process (Lanes x) noexcept
    {
        const auto ahead = m_chains[0].process (x);
        const auto behind = m_chains[1].process (m_last);
        m_last = x;
        return { ahead, behind };
    }

private:
    // y[n] = a (x[n] + y[n - 2]) - x[n - 2], one after another; what goes into one is what came out of the last.
    struct Chain
    {
        std::array<Lanes, sectionCount / 2> coefficients;
        std::array<std::array<Lanes, 2>, sectionCount / 2 + 1> past; // before the first, and after each

        [[nodiscard]] Lanes process (Lanes x) noexcept
        {
            for (size_t i = 0; i < coefficients.size(); ++i)
            {
                const auto y = coefficients[i] * (x + past[i + 1][1]) - past[i][1];
                past[i][1] = past[i][0];
                past[i][0] = x;
                x = y;
            }

            past.back()[1] = past.back()[0];
            past.back()[0] = x;
            return x;
        }
    };

    std::array<Chain, 2> m_chains;
    Lanes m_last; // the second chain is one sample behind
};

class FrequencyShifterNode final : public Node
{
public:
    FrequencyShifterNode()
        : Node (shifterDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;

        m_quadrature.prepare (spec.sampleRate);

        for (auto& loop : m_loops)
            loop.prepare (spec.sampleRate, lowestHz);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        m_quadrature.reset();
        m_phases = {};

        for (auto& loop : m_loops)
            loop.reset();

        for (auto& ramp : m_ramps)
            ramp.reset();

        m_untilUpdate = 0;
        m_started = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < 2; ++ch)
                if (in[ch] != out[ch])
                    juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);

            return;
        }

        for (size_t i = 0; i < m_ramps.size(); ++i)
            m_ramps[i].begin (params().get (i), context.modulatedValues (i));

        for (int s = 0; s < context.numSamples;)
        {
            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = updateInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            m_untilUpdate -= count;
            Values now {};

            for (size_t i = 0; i < now.size(); ++i)
                now[i] = m_ramps[i].advance (s, count);

            // On every 16 samples, wherever a block ends.
            if (starts)
                update (now);

            render (in, out, s, count);
            s += count;
        }
    }

private:
    using Values = std::array<float, shifterParams.size()>;

    // A value that moves evenly between two updates.
    struct Glide
    {
        double value = 0.0;
        double step = 0.0;
    };

    void update (const Values& now) noexcept
    {
        const auto shift = static_cast<double> (now[shiftParam]) + static_cast<double> (now[fineParam]);
        const auto spread = static_cast<double> (now[spreadParam]);
        std::array steps { (shift + spread) / m_sampleRate, (shift - spread) / m_sampleRate };

        // Without Spread the right side comes back in step with the left, wherever Spread left it.
        if (spread <= 0.0)
        {
            const auto apart = m_phases[0] - m_phases[1];
            steps[1] += 0.02 * (apart - std::round (apart)) / updateInterval;
        }

        for (size_t ch = 0; ch < m_phases.size(); ++ch)
        {
            const auto turn = std::polar (1.0, 2.0 * std::numbers::pi * m_phases[ch]);
            const auto turnBy = std::polar (1.0, 2.0 * std::numbers::pi * steps[ch]);
            m_cosine.values[ch] = turn.real();
            m_sine.values[ch] = turn.imag();
            m_cosineStep.values[ch] = turnBy.real();
            m_sineStep.values[ch] = turnBy.imag();
            m_phases[ch] += steps[ch] * updateInterval;
            m_phases[ch] -= std::floor (m_phases[ch]);
        }

        glideTo (m_feedback, static_cast<double> (now[feedbackParam]) / 100.0);
        glideTo (m_mix, static_cast<double> (now[mixParam]) / 100.0);
        m_started = true;
    }

    void glideTo (Glide& glide, double target) const noexcept
    {
        if (! m_started)
            glide.value = target;

        glide.step = (target - glide.value) / updateInterval;
    }

    // Up to 16 samples, until the next update.
    void render (const AudioInput& in, const AudioOutput& out, int start, int count) noexcept
    {
        auto cosine = m_cosine.load();
        auto sine = m_sine.load();
        const auto cosineStep = m_cosineStep.load();
        const auto sineStep = m_sineStep.load();
        const auto feedsBack = m_feedback.value > 0.0 || m_feedback.step > 0.0;

        for (int i = start; i < start + count; ++i)
        {
            Sides going;

            for (size_t ch = 0; ch < 2; ++ch)
                going.values[ch] =
                    static_cast<double> (in[ch][i]) + (feedsBack ? m_feedback.value * m_loops[ch].last() : 0.0);

            const auto pair = m_quadrature.process (going.load());
            Sides wet;
            wet.store (pair.ahead * cosine - pair.behind * sine);
            const auto turned = cosine * cosineStep - sine * sineStep;
            sine = cosine * sineStep + sine * cosineStep;
            cosine = turned;

            for (size_t ch = 0; ch < 2; ++ch)
            {
                if (feedsBack)
                    m_loops[ch].process (wet.values[ch]);

                const auto dry = static_cast<double> (in[ch][i]);
                out[ch][i] = static_cast<float> (dry + m_mix.value * (wet.values[ch] - dry));
            }

            m_feedback.value += m_feedback.step;
            m_mix.value += m_mix.step;
        }

        m_cosine.store (cosine);
        m_sine.store (sine);
    }

    double m_sampleRate = 48000.0;

    // Audio thread.
    std::array<ParamRamp, shifterParams.size()> m_ramps;
    Quadrature m_quadrature;
    std::array<ShiftLoop, 2> m_loops;
    std::array<double, 2> m_phases {}; // where each side's shift has turned to at the next update, in cycles
    Sides m_cosine;                    // and where it is now
    Sides m_sine;
    Sides m_cosineStep; // per sample
    Sides m_sineStep;
    Glide m_feedback;
    Glide m_mix;
    int m_untilUpdate = 0;
    bool m_started = false;

    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerFrequencyShifter (NodeRegistry& registry)
{
    registry.add (shifterDescriptor, [] { return std::make_unique<FrequencyShifterNode>(); });
}

} // namespace dawg
