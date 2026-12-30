#pragma once

#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/Node.h"
#include "dawg/ParamRamp.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <complex>
#include <map>
#include <tuple>
#include <vector>

/**
    What the nodes that are blown share, Pipe, Reed and Lips (docs/design/sound-nodes.md, ND12, ND15 and ND16): the node around the
    loop, the delay lines in it, and the small sums that tune it. Each of them brings its own loop.
*/
namespace dawg::wind
{

/**
    A loop works its plan out every so many samples, and moves there over as many.
*/
inline constexpr int interval = 16;

/**
    A node's parameters in their order. The first four are the same in all, a choice, the pitch, the fine pitch and the breath, and so
    is the last, the noise of the air.
*/
using Values = std::array<float, 8>;

inline constexpr size_t choiceParam = 0;
inline constexpr size_t pitchParam = 1;
inline constexpr size_t fineParam = 2;
inline constexpr size_t breathParam = 3;
inline constexpr size_t airParam = 7;

inline constexpr double pi = juce::MathConstants<double>::pi;
inline constexpr double twoPi = juce::MathConstants<double>::twoPi;
inline constexpr double lowestFrequency = 20.0;
inline constexpr double highestFrequency = 1.0 / 8.0; ///< Of the sample rate.

/**
    The note's frequency, from the pitch and the fine pitch.
*/
[[nodiscard]] inline double frequencyOf (const Values& values, double sampleRate) noexcept
{
    const auto semitones =
        pitchSignalCentre + static_cast<double> (values[pitchParam]) + static_cast<double> (values[fineParam]) / 100.0;
    return std::clamp (440.0 * std::exp2 ((semitones - 69.0) / 12.0), lowestFrequency, highestFrequency * sampleRate);
}

/**
    A one-pole low-pass, as how much of the way it goes in a sample.
*/
[[nodiscard]] inline double onePole (double cutoff, double sampleRate) noexcept
{
    constexpr double highest = 0.4;
    return -std::expm1 (-twoPi * std::min (cutoff, highest * sampleRate) / sampleRate);
}

/**
    What a one-pole low-pass does to a sine of w radians a sample.
*/
[[nodiscard]] inline std::complex<double> responseOf (double coefficient, double w) noexcept
{
    return coefficient / (1.0 - (1.0 - coefficient) * std::polar (1.0, -w));
}

/**
    A parameter in per cent, from 0 to 1.
*/
[[nodiscard]] inline double shareOf (float percent) noexcept
{
    return std::clamp (static_cast<double> (percent) / 100.0, 0.0, 1.0);
}

/**
    The samples a one-pole low-pass holds a sine of w radians a sample back by.
*/
[[nodiscard]] inline double lagOf (double coefficient, double w) noexcept
{
    return -std::arg (responseOf (coefficient, w)) / w;
}

[[nodiscard]] inline double gainOf (double decibels) noexcept
{
    return std::exp2 (decibels / 6.020599913);
}

/**
    The pressure behind a slit that air is blown through: what the pipe alone would have there, and `half` of the air that comes in,
    which follows Bernoulli's law. The two are solved for the pressure at once.
*/
[[nodiscard]] inline float through (float slit, float blown, float alone, float half) noexcept
{
    constexpr float nothing = 1.0e-20f; // a shut slit without any difference
    const auto difference = blown - alone;
    const auto still = half * slit;
    const auto flow =
        2.0f * slit * difference / (std::sqrt (still * still + 4.0f * std::abs (difference)) + still + nothing);
    return alone + half * flow;
}

/**
    The filters that what is heard goes through: state-variable ones, whose four numbers can move while they run. The first three
    are how far its states go in a sample, the last how much of the band a bell adds, or a high-pass takes away.
*/
struct Stages
{
    static constexpr size_t perStage = 4;

    struct Split
    {
        float band;
        float low;
    };

    static void bell (double* c, double frequency, double q, double decibels, double sampleRate) noexcept
    {
        const auto a = std::exp2 (decibels / 12.041199827);
        const auto k = 1.0 / (q * a);
        set (c, frequency, k, sampleRate);
        c[3] = k * (a * a - 1.0);
    }

    /**
        A low-pass, or a high-pass, which is what came in less c[3] of the band and less the low.
    */
    static void pass (double* c, double frequency, double q, double sampleRate) noexcept
    {
        set (c, frequency, 1.0 / q, sampleRate);
        c[3] = 1.0 / q;
    }

    [[nodiscard]] static Split run (const float* c, float* z, float x) noexcept
    {
        const auto v3 = x - z[1];
        const auto v1 = c[0] * z[0] + c[1] * v3;
        const auto v2 = z[1] + c[1] * z[0] + c[2] * v3;
        z[0] = 2.0f * v1 - z[0];
        z[1] = 2.0f * v2 - z[1];
        return { v1, v2 };
    }

private:
    static void set (double* c, double frequency, double k, double sampleRate) noexcept
    {
        const auto g = std::tan (pi * std::min (frequency / sampleRate, 0.42));
        const auto a1 = 1.0 / (1.0 + g * (g + k));
        c[0] = a1;
        c[1] = g * a1;
        c[2] = g * g * a1;
    }
};

/**
    Glides to a new note within a few milliseconds if the last one still sounds: a pipe that is an octave longer all at once clicks.
    Asked every `interval` samples.
*/
class Slur
{
public:
    void prepare (double seconds, double sampleRate) noexcept
    {
        m_share = static_cast<float> (-std::expm1 (-interval / (seconds * sampleRate)));
    }

    [[nodiscard]] float next (float pitch, bool atOnce) noexcept
    {
        constexpr float there = 0.001f;
        m_pitch += m_share * (pitch - m_pitch);

        if (atOnce || std::abs (pitch - m_pitch) < there)
            m_pitch = pitch;

        return m_pitch;
    }

private:
    float m_share = 1.0f;
    float m_pitch = 0.0f;
};

/**
    Everything a loop runs on that moves to a new value over `interval` samples, so that nothing clicks. The loop adds the steps.
*/
template <size_t Count>
struct Ramps
{
    void moveTo (const std::array<double, Count>& targets, bool atOnce) noexcept
    {
        for (size_t i = 0; i < Count; ++i)
        {
            const auto next = static_cast<float> (targets[i]);
            now[i] = atOnce ? next : target[i];
            target[i] = next;
            step[i] = (next - now[i]) / static_cast<float> (interval);
        }
    }

    /**
        Starts one of them elsewhere, from where it still gets to its target.
    */
    void startAt (size_t i, float value) noexcept
    {
        now[i] = value;
        step[i] = (target[i] - value) / static_cast<float> (interval);
    }

    std::array<float, Count> now {};
    std::array<float, Count> target {};
    std::array<float, Count> step {};
};

/**
    A value that gets to a new target in `interval` samples.
*/
struct Glide
{
    void moveTo (double newTarget, bool atOnce) noexcept
    {
        value = atOnce ? static_cast<float> (newTarget) : target;
        target = static_cast<float> (newTarget);
        step = (target - value) / static_cast<float> (interval);
    }

    [[nodiscard]] float next() noexcept
    {
        const auto now = value;
        value += step;
        return now;
    }

    float value = 0.0f;
    float target = 0.0f;
    float step = 0.0f;
};

/**
    A delay line that holds a period of the lowest note.
*/
class DelayLine
{
public:
    void prepare (double sampleRate)
    {
        constexpr size_t spare = 8;
        m_samples.assign (std::bit_ceil (static_cast<size_t> (std::ceil (sampleRate / lowestFrequency)) + spare), 0.0f);
        m_write = 0;
    }

    void clear() noexcept { std::fill (m_samples.begin(), m_samples.end(), 0.0f); }

    [[nodiscard]] size_t size() const noexcept { return m_samples.size(); }

    [[nodiscard]] double longest() const noexcept { return static_cast<double> (m_samples.size() - 4); }

    void write (float x) noexcept
    {
        m_samples[m_write] = x;
        m_write = (m_write + 1) & (m_samples.size() - 1);
    }

    /**
        What was written `delay` samples ago, at least 2, between four samples.
    */
    [[nodiscard]] float read (float delay) const noexcept
    {
        const auto whole = static_cast<size_t> (delay);
        const auto f = delay - static_cast<float> (whole);
        const auto at = [&] (size_t back)
        { return m_samples[(m_write + m_samples.size() - back) & (m_samples.size() - 1)]; };
        const auto a = at (whole - 1);
        const auto b = at (whole);
        const auto c = at (whole + 1);
        const auto d = at (whole + 2);
        return b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - d + f * (3.0f * (b - c) + d - a)));
    }

private:
    std::vector<float> m_samples; // a power of two of them
    size_t m_write = 0;
};

/**
    Tells when a loop has nothing left in it, so that it can rest until it is blown again.
*/
class Rest
{
public:
    void begin() noexcept { *this = {}; }

    /**
        Notes how far a stretch of samples went, or that it left the numbers.
    */
    void note (float peak) noexcept { m_peak = peak; }

    [[nodiscard]] float peak() const noexcept { return m_peak; }

    /**
        Asked every `interval` samples: whether nothing was heard for longer than `length` samples without breath.
    */
    [[nodiscard]] bool reached (bool blown, size_t length) noexcept
    {
        constexpr float inaudible = 1.0e-7f;
        m_quiet = m_peak < inaudible && ! blown ? m_quiet + interval : 0;
        m_peak = 0.0f;
        return m_quiet > static_cast<int> (length);
    }

private:
    int m_quiet = 0;
    float m_peak = 0.0f;
};

/**
    The node around a loop. The loop has prepare(), seed(), silence(), rests(), update(), which it calls every `interval` samples
    and which returns false once the loop rests, and run() for up to as many.
*/
template <typename Loop>
class WindNode final : public Node
{
public:
    explicit WindNode (const NodeDescriptor& nodeDescriptor)
        : Node (nodeDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_loop.prepare (spec.sampleRate);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto& ramp : m_ramps)
            ramp.reset();

        m_loop.silence();
        m_untilUpdate = 0;
        m_seeded = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto* in = context.audioInputs[0][0];
        auto* out = context.audioOutputs[0][0];

        if (m_bypassed.load())
        {
            if (in != out)
                juce::FloatVectorOperations::copy (out, in, context.numSamples);

            return;
        }

        if (! m_seeded)
        {
            m_loop.seed (randomSeed (0));
            m_seeded = true;
        }

        for (size_t i = 0; i < m_ramps.size(); ++i)
            m_ramps[i].begin (params().get (i + 1), context.modulatedValues (i + 1));

        for (int s = 0; s < context.numSamples;)
        {
            // It rests until there is breath or something comes in, and starts at that very sample, wherever a block began.
            if (m_loop.rests())
            {
                const auto now = valuesAt (s, 1);

                if (! (now[breathParam] > 0.0f) && ! (std::abs (in[s]) > 0.0f))
                {
                    out[s++] = 0.0f;
                    continue;
                }

                std::ignore = m_loop.update (now);
                m_loop.run (in + s, out + s, 1);
                m_untilUpdate = interval - 1;
                ++s;
                continue;
            }

            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = interval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            const auto now = valuesAt (s, count);

            if (starts && ! m_loop.update (now))
            {
                m_untilUpdate = 0;
                std::fill (out + s, out + s + count, 0.0f);
                s += count;
                continue;
            }

            m_untilUpdate -= count;
            m_loop.run (in + s, out + s, count);
            s += count;
        }
    }

private:
    [[nodiscard]] Values valuesAt (int sample, int count) noexcept
    {
        Values now {};
        now[choiceParam] = params().get (choiceParam);

        for (size_t i = 0; i < m_ramps.size(); ++i)
            now[i + 1] = m_ramps[i].advance (sample, count);

        return now;
    }

    Loop m_loop;
    int m_untilUpdate = 0;
    bool m_seeded = false;

    // The pitch glides to a new setting, and follows a note's exactly.
    std::array<ParamRamp, std::tuple_size_v<Values> - 1> m_ramps {
        ParamRamp { ParamRamp::Follow::exact },
        ParamRamp { ParamRamp::Follow::exact },
        ParamRamp {},
        ParamRamp {},
        ParamRamp {},
        ParamRamp {},
        ParamRamp {},
    };
    std::atomic<bool> m_bypassed { false };
};

/**
    The parameters of a panel, or of a test, in their order, without the noise of the air. Without breath it is the usual one: in a
    voice an envelope blows, and the knob is at 0.
*/
[[nodiscard]] inline Values valuesFrom (const std::map<juce::String, double>& params, const NodeDescriptor& descriptor)
{
    Values values {};

    for (size_t i = 0; i < values.size(); ++i)
    {
        const auto found = params.find (descriptor.params[i].id);
        values[i] = found != params.end() ? static_cast<float> (found->second) : descriptor.params[i].defaultValue;
    }

    if (values[breathParam] <= 0.0f)
        values[breathParam] = descriptor.params[breathParam].defaultValue;

    values[airParam] = 0.0f;
    return values;
}

/**
    The harmonics a loop sounds with, whose note is at `frequency`. There is no sum for them: it is played, until it stands, and then looked at for some periods.
*/
template <typename Loop>
[[nodiscard]] std::vector<ResonatorPartial> harmonicsOf (const Values& values, double frequency, double sampleRate)
{
    Loop loop;
    loop.prepare (sampleRate);
    constexpr double periodsToStand = 60.0;
    constexpr double periodsSeen = 16.0;
    const auto seen = static_cast<size_t> (std::lround (periodsSeen * sampleRate / frequency));
    const auto before = static_cast<size_t> (periodsToStand * sampleRate / frequency);
    std::vector<float> out (before + seen + static_cast<size_t> (interval), 0.0f);
    const std::vector<float> nothing (static_cast<size_t> (interval), 0.0f);

    for (size_t at = 0; at + nothing.size() <= out.size(); at += nothing.size())
    {
        std::ignore = loop.update (values);
        loop.run (nothing.data(), out.data() + at, interval);
    }

    constexpr size_t mostPartials = 24;
    constexpr double quietest = 1.0e-4;
    std::vector<ResonatorPartial> partials;

    for (size_t n = 1; n <= mostPartials; ++n)
    {
        const auto partial = static_cast<double> (n) * frequency;

        if (partial > std::min (20000.0, 0.45 * sampleRate))
            break;

        std::complex<double> sum;

        for (size_t i = 0; i < seen; ++i)
        {
            const auto window = 1.0 - std::cos (twoPi * static_cast<double> (i) / static_cast<double> (seen));
            sum += window * static_cast<double> (out[before + i])
                   * std::polar (1.0, -twoPi * partial * static_cast<double> (i) / sampleRate);
        }

        const auto level = 2.0 * std::abs (sum) / static_cast<double> (seen);

        if (level > quietest)
            partials.push_back ({ partial, 20.0 * std::log10 (level), 0.0 });
    }

    return partials;
}

} // namespace dawg::wind
