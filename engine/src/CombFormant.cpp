#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Svf.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

// Comb and Formant (docs/design/voice-instrument-roadmap.md, E2, E3), two filters for voice graphs and track chains.
//
// Comb delays its input by one period of a pitch and adds it back, once (feed-forward: notches at the pitch's odd
// half-harmonics) or around a loop (feedback: peaks at the pitch and its harmonics). Its pitch is set as the
// oscillator's is, in semitones from C4, so Note Expression's pitch tunes it to the note. The feedback loop has a
// one-pole low-pass in it, Damping, which makes the high harmonics die away first, as in a plucked string.
//
// Formant sends its input through five band-passes at a voice's formants, morphing across the vowels A, E, I, O and U
// with Vowel; Shift moves all five up or down. The formants are the bass voice's from the Csound manual's formant table.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> adaptivePort { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr auto adaptiveModPorts = withModulationInputs (adaptivePort);
constexpr int coefficientInterval = 16;

// Exact comparison, to the bit, for change detection (a NaN, the "not yet" value, never matches).
[[nodiscard]] bool same (float a, float b) noexcept
{
    return std::bit_cast<std::uint32_t> (a) == std::bit_cast<std::uint32_t> (b) && ! std::isnan (a);
}

[[nodiscard]] size_t channelsOf (const ProcessContext& context) noexcept
{
    return static_cast<size_t> (std::clamp (context.channels, 1, 2));
}

// Copies the input to the output, as a bypassed effect does.
void passThrough (const ProcessContext& context) noexcept
{
    const auto& in = context.audioInputs[0];
    const auto& out = context.audioOutputs[0];

    for (size_t ch = 0; ch < channelsOf (context); ++ch)
        if (in[ch] != out[ch])
            juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);
}

// Starts a parameter's ramp on a block.
void begin (ParamRamp& ramp, const ProcessContext& context, const Node& node, size_t index) noexcept
{
    ramp.begin (node.params().get (index), context.modulatedValues (index));
}

// ---------------------------------------------------------------------------------------------------------
// Comb (E2).

constexpr std::array<const char*, 2> combModes { "Feed-forward", "Feedback" };

constexpr std::array<ParamInfo, 6> combParams { {
    { "mode", "Mode", 0.0f, 1.0f, 1.0f, ParamKind::choice, "", 0.0f, combModes },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "amount", "Amount", -100.0f, 100.0f, 80.0f, ParamKind::continuous, "%" },
    { "damping", "Damping", 0.0f, 100.0f, 20.0f, ParamKind::continuous, "%" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum CombParam : size_t
{
    combModeParam,
    combPitchParam,
    combFineParam,
    combAmountParam,
    combDampingParam,
    combMixParam,
};

const NodeDescriptor combDescriptor { nodetype::comb, "Comb", adaptiveModPorts,    adaptivePort,
                                      combParams,     true,   NodeCategory::effect };

// The lowest pitch the delay line holds a period of, and the most feedback, short of a loop that never decays.
constexpr double lowestFrequency = 20.0;
constexpr double mostFeedback = 0.99;

// Damping at 100 % sets the loop's low-pass pole here: the high harmonics then die away within a few periods.
constexpr double mostDamping = 0.9;

class CombNode final : public Node
{
public:
    CombNode()
        : Node (combDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        const auto longest = static_cast<size_t> (std::ceil (spec.sampleRate / lowestFrequency)) + 4;
        m_size = std::bit_ceil (longest);

        for (auto& line : m_lines)
            line.assign (m_size, 0.0f);

        for (auto* ramp : { &m_pitch, &m_fine, &m_amount, &m_damping, &m_mix })
            ramp->prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto& line : m_lines)
            std::fill (line.begin(), line.end(), 0.0f);

        for (auto* ramp : { &m_pitch, &m_fine, &m_amount, &m_damping, &m_mix })
            ramp->reset();

        m_lowPass = {};
        m_write = 0;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;

        if (m_bypassed.load() || m_size == 0)
        {
            passThrough (context);
            return;
        }

        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const auto channels = channelsOf (context);
        const auto feedback = std::lround (params().get (combModeParam)) == 1;
        const auto mask = m_size - 1;
        float lastPitch = std::nanf ("");
        float lastFine = std::nanf ("");
        double delay = 2.0;

        begin (m_pitch, context, *this, combPitchParam);
        begin (m_fine, context, *this, combFineParam);
        begin (m_amount, context, *this, combAmountParam);
        begin (m_damping, context, *this, combDampingParam);
        begin (m_mix, context, *this, combMixParam);

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto pitch = m_pitch.next (s);
            const auto fine = m_fine.next (s);

            // The period is worked out again only when the pitch moves.
            if (! (same (pitch, lastPitch) && same (fine, lastFine)))
            {
                delay = delayFor (pitch, fine);
                lastPitch = pitch;
                lastFine = fine;
            }

            const auto amount = std::clamp (static_cast<double> (m_amount.next (s)) / 100.0, -1.0, 1.0);
            const auto gain = feedback ? std::clamp (amount, -mostFeedback, mostFeedback) : amount;
            const auto damping = mostDamping * std::clamp (static_cast<double> (m_damping.next (s)) / 100.0, 0.0, 1.0);
            const auto mix = std::clamp (static_cast<double> (m_mix.next (s)) / 100.0, 0.0, 1.0);

            // The peaks (feedback) or the sum (feed-forward) come out at about the input's level.
            const auto normalise = feedback ? 1.0 - std::abs (gain) : 1.0 / (1.0 + std::abs (gain));

            for (size_t ch = 0; ch < channels; ++ch)
            {
                auto& line = m_lines[ch];
                const auto x = static_cast<double> (in[ch][s]);
                const auto delayed = read (line, delay, mask);
                double wet = 0.0;

                if (feedback)
                {
                    // The loop: the delayed output, low-passed, back into the line with the input.
                    m_lowPass[ch] = (1.0 - damping) * delayed + damping * m_lowPass[ch];
                    const auto y = x + gain * m_lowPass[ch];
                    line[m_write] = static_cast<float> (y);
                    wet = y * normalise;
                }
                else
                {
                    line[m_write] = static_cast<float> (x);
                    wet = (x + gain * delayed) * normalise;
                }

                out[ch][s] = static_cast<float> (x + (wet - x) * mix);
            }

            m_write = (m_write + 1) & mask;
        }
    }

private:
    // One period of the pitch, in samples, from 2 up to what the line holds.
    [[nodiscard]] double delayFor (float pitch, float fine) const noexcept
    {
        const auto semitones = pitchSignalCentre + static_cast<double> (pitch) + static_cast<double> (fine) / 100.0;
        const auto frequency = 440.0 * std::exp2 ((semitones - 69.0) / 12.0);
        return std::clamp (m_sampleRate / frequency, 2.0, static_cast<double> (m_size - 4));
    }

    // The line `delay` samples before the write position, by 4-point Hermite interpolation.
    [[nodiscard]] double read (const std::vector<float>& line, double delay, size_t mask) const noexcept
    {
        const auto whole = static_cast<size_t> (delay);
        const auto fraction = delay - static_cast<double> (whole);
        const auto at = [&] (size_t back) { return static_cast<double> (line[(m_write + m_size - back) & mask]); };
        const auto y0 = at (whole - 1);
        const auto y1 = at (whole);
        const auto y2 = at (whole + 1);
        const auto y3 = at (whole + 2);
        const auto c1 = 0.5 * (y2 - y0);
        const auto c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
        const auto c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        return ((c3 * fraction + c2) * fraction + c1) * fraction + y1;
    }

    double m_sampleRate = 48000.0;
    size_t m_size = 0; // the delay lines' length, a power of two
    std::array<std::vector<float>, 2> m_lines;
    std::array<double, 2> m_lowPass {}; // the loop's damping filter, per channel
    size_t m_write = 0;

    // The pitch glides to a new setting, and follows a note's exactly.
    ParamRamp m_pitch { ParamRamp::Follow::exact };
    ParamRamp m_fine { ParamRamp::Follow::exact };
    ParamRamp m_amount;
    ParamRamp m_damping;
    ParamRamp m_mix;
    std::atomic<bool> m_bypassed { false };
};

// ---------------------------------------------------------------------------------------------------------
// Formant (E3).

constexpr std::array<ParamInfo, 3> formantParams { {
    { "vowel", "Vowel", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "shift", "Shift", -12.0f, 12.0f, 0.0f, ParamKind::continuous, "st" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum FormantParam : size_t
{
    vowelParam,
    shiftParam,
    formantMixParam,
};

const NodeDescriptor formantDescriptor { nodetype::formant, "Formant", adaptiveModPorts,    adaptivePort,
                                         formantParams,     true,      NodeCategory::effect };

constexpr size_t formantCount = 5;

// One vowel's formants: centre frequencies (Hz), levels (dB) and bandwidths (Hz).
struct Vowel
{
    std::array<double, formantCount> frequencies;
    std::array<double, formantCount> levels;
    std::array<double, formantCount> bandwidths;
};

// A, E, I, O and U, a bass voice's (the Csound manual's formant table).
constexpr std::array<Vowel, 5> vowels { {
    { { 600, 1040, 2250, 2450, 2750 }, { 0, -7, -9, -9, -20 }, { 60, 70, 110, 120, 130 } },
    { { 400, 1620, 2400, 2800, 3100 }, { 0, -12, -9, -12, -18 }, { 40, 80, 100, 120, 120 } },
    { { 250, 1750, 2600, 3050, 3340 }, { 0, -30, -16, -22, -28 }, { 60, 90, 100, 120, 120 } },
    { { 400, 750, 2400, 2600, 2900 }, { 0, -11, -21, -20, -40 }, { 40, 80, 100, 120, 120 } },
    { { 350, 600, 2400, 2675, 2950 }, { 0, -20, -32, -28, -36 }, { 40, 80, 100, 120, 120 } },
} };

// The narrow bands pass little of a broad input: this brings a saw through the vowel A back to about its own level.
constexpr double formantMakeupDb = 18.0;

class FormantNode final : public Node
{
public:
    FormantNode()
        : Node (formantDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_vowel = std::nanf (""); // the bands are worked out again for the new rate

        for (auto* ramp : { &m_vowelRamp, &m_shiftRamp, &m_mix })
            ramp->prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        m_states = {};

        for (auto* ramp : { &m_vowelRamp, &m_shiftRamp, &m_mix })
            ramp->reset();
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;

        if (m_bypassed.load())
        {
            passThrough (context);
            return;
        }

        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const auto channels = channelsOf (context);
        begin (m_vowelRamp, context, *this, vowelParam);
        begin (m_shiftRamp, context, *this, shiftParam);
        begin (m_mix, context, *this, formantMixParam);

        for (int s = 0; s < context.numSamples; ++s)
        {
            // The vowel and shift move the bands every 16 samples.
            const auto vowel = m_vowelRamp.next (s);
            const auto shift = m_shiftRamp.next (s);

            if (s % coefficientInterval == 0)
                bands (vowel, shift);

            const auto mix = std::clamp (m_mix.next (s) / 100.0f, 0.0f, 1.0f);

            for (size_t ch = 0; ch < channels; ++ch)
            {
                const auto x = in[ch][s];
                float wet = 0.0f;

                for (size_t b = 0; b < formantCount; ++b)
                    wet += m_states[ch][b].process (m_svfs[b], x) * m_gains[b];

                out[ch][s] = x + (wet - x) * mix;
            }
        }
    }

    /**
        The formants for a vowel position (0 to 100 % across A, E, I, O and U) and a shift in semitones: frequencies
        interpolated on a log scale, levels in dB and bandwidths linearly, then frequencies and bandwidths scaled by the
        shift.
    */
    [[nodiscard]] static Vowel formantsAt (double vowel, double shift) noexcept
    {
        const auto position = std::clamp (vowel, 0.0, 100.0) / 100.0 * static_cast<double> (vowels.size() - 1);
        const auto first = std::min (static_cast<size_t> (position), vowels.size() - 2);
        const auto fraction = position - static_cast<double> (first);
        const auto& a = vowels[first];
        const auto& b = vowels[first + 1];
        const auto scale = std::exp2 (std::clamp (shift, -12.0, 12.0) / 12.0);
        Vowel result {};

        for (size_t i = 0; i < formantCount; ++i)
        {
            result.frequencies[i] =
                scale
                * std::exp (std::log (a.frequencies[i]) * (1.0 - fraction) + std::log (b.frequencies[i]) * fraction);
            result.levels[i] = a.levels[i] + (b.levels[i] - a.levels[i]) * fraction;
            result.bandwidths[i] = scale * (a.bandwidths[i] + (b.bandwidths[i] - a.bandwidths[i]) * fraction);
        }

        return result;
    }

private:
    void bands (float vowel, float shift) noexcept
    {
        if (same (vowel, m_vowel) && same (shift, m_shift))
            return;

        m_vowel = vowel;
        m_shift = shift;
        const auto formants = formantsAt (static_cast<double> (vowel), static_cast<double> (shift));
        const auto makeup = std::pow (10.0, formantMakeupDb / 20.0);

        for (size_t b = 0; b < formantCount; ++b)
        {
            // The band-pass peaks at 1 / k, so k brings each peak to its formant's level.
            const auto k = formants.bandwidths[b] / formants.frequencies[b];
            m_svfs[b] = SvfCoefficients::bilinear (SvfMode::bandPass, formants.frequencies[b], k, m_sampleRate);
            m_gains[b] = static_cast<float> (k * std::pow (10.0, formants.levels[b] / 20.0) * makeup);
        }
    }

    double m_sampleRate = 48000.0;
    std::array<SvfCoefficients, formantCount> m_svfs {};
    std::array<float, formantCount> m_gains {};
    std::array<std::array<SvfState, formantCount>, 2> m_states {}; // per channel, then band
    float m_vowel = std::nanf ("");                                // what the bands were worked out for
    float m_shift = std::nanf ("");
    ParamRamp m_vowelRamp;
    ParamRamp m_shiftRamp;
    ParamRamp m_mix;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerCombAndFormant (NodeRegistry& registry)
{
    registry.add (combDescriptor, [] { return std::make_unique<CombNode>(); });
    registry.add (formantDescriptor, [] { return std::make_unique<FormantNode>(); });
}

} // namespace dawg
