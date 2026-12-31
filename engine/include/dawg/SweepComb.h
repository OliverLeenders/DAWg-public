#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

namespace dawg
{

/**
    The Filter's Comb + and Comb - (docs/design/modern-bass.md, MB9): a delay fed back into itself, whose first peak lies
    at the cutoff.

    Comb + adds the delayed output, so its peaks are the cutoff and all its harmonics: y = x + g y(t - 1 / cutoff).
    Comb - takes away the output of half that time ago, so only the odd harmonics are left, which sounds hollow.

    The output is scaled by sqrt(1 - g^2). Noise then comes out as loud as it went in at any feedback, and the peaks rise
    by as many dB as the dips between them fall.

    @note  Not thread-safe. Only prepare() allocates.
*/
class SweepComb
{
public:
    static constexpr double lowestCutoff = 20.0; ///< The lowest cutoff there is a delay for, in Hz.
    static constexpr double shortestDelay = 2.0; ///< In samples: the interpolation reads one sample past the delay.
    static constexpr double mostDecibels = 20.0; ///< How high the peaks are at a resonance of 100 %, in dB.

    /**
        The feedback g for a resonance in per cent: 0, which leaves the signal as it is, to 0.98. The peaks rise in even
        steps of dB.
    */
    [[nodiscard]] static double feedback (double resonance) noexcept
    {
        return std::tanh (std::clamp (resonance, 0.0, 100.0) / 100.0 * mostDecibels / 20.0 * std::numbers::ln10);
    }

    /**
        The output's gain for a feedback.
    */
    [[nodiscard]] static double level (double feedback) noexcept { return std::sqrt (1.0 - feedback * feedback); }

    /**
        The delay in samples that puts the first peak at a cutoff.

        @param cutoff      The cutoff in Hz. Held to where the delay is long enough: below a half (Comb +) or a quarter
                           (Comb -) of the sample rate.
        @param negative    Whether this is Comb -.
        @param sampleRate  The sample rate in Hz.
    */
    [[nodiscard]] static double delayFor (double cutoff, bool negative, double sampleRate) noexcept
    {
        return std::max (sampleRate / std::max (cutoff, lowestCutoff) * (negative ? 0.5 : 1.0), shortestDelay);
    }

    /**
        The level in dB at a frequency, with what the interpolation takes from the high peaks.

        @param cutoff      The cutoff in Hz.
        @param resonance   The resonance in per cent.
        @param negative    Whether this is Comb -.
        @param sampleRate  The sample rate in Hz.
        @param frequency   The frequency in Hz.
    */
    [[nodiscard]] static double responseDb (double cutoff, double resonance, bool negative, double sampleRate,
                                            double frequency) noexcept
    {
        const auto g = feedback (resonance);
        const auto delay = delayFor (cutoff, negative, sampleRate);
        const auto whole = std::floor (delay);
        const auto weights = weightsAt (delay - whole);
        const auto turn = -2.0 * std::numbers::pi * frequency / sampleRate;
        std::complex<double> delayed;

        for (size_t i = 0; i < weights.size(); ++i)
            delayed += weights[i] * std::polar (1.0, turn * (whole - 1.0 + static_cast<double> (i)));

        return 20.0 * std::log10 (level (g) / std::abs (1.0 - (negative ? -g : g) * delayed));
    }

    /**
        Allocates the delay lines.

        @param sampleRate  The sample rate in Hz.
    */
    void prepare (double sampleRate)
    {
        const auto longest = static_cast<size_t> (std::ceil (sampleRate / lowestCutoff)) + 4;

        for (auto& line : m_lines)
            line.assign (std::bit_ceil (longest), 0.0f);

        m_sampleRate = sampleRate;
        m_used = false;
        reset();
    }

    /**
        Empties the delay lines, if anything has gone through them.
    */
    void reset() noexcept
    {
        if (m_used)
            for (auto& line : m_lines)
                std::ranges::fill (line, 0.0f);

        m_used = false;
        m_apart = false;
        m_write = 0;
    }

    /**
        Whether the two channels have got different signals since the last reset, so what still rings in them differs.
    */
    [[nodiscard]] bool apart() const noexcept { return m_apart; }

    /**
        Filters a block in place.

        @param channels    The channels' samples.
        @param numChannels One or two. The second channel's line follows the first's while there is only one.
        @param numSamples  How many samples.
        @param cutoffs     The cutoff in Hz at the end of each `interval` samples.
        @param interval    How many samples a cutoff is for.
        @param resonance   The resonance in per cent at the block's end.
        @param negative    Whether this is Comb -.
    */
    void process (const std::array<float*, 2>& channels, size_t numChannels, int numSamples, const float* cutoffs,
                  int interval, double resonance, bool negative) noexcept
    {
        const auto feedbackAt = [negative] (double percent)
        { return static_cast<float> (negative ? -feedback (percent) : feedback (percent)); };

        if (! m_used)
        {
            m_resonance = resonance;
            m_delay = static_cast<float> (delayFor (static_cast<double> (*cutoffs), negative, m_sampleRate));
            m_feedback = feedbackAt (resonance);
            m_level = static_cast<float> (level (static_cast<double> (m_feedback)));
            m_used = true;
        }

        m_apart = m_apart || numChannels == 2;
        const auto resonanceBefore = m_resonance;
        const auto moves = std::abs (resonance - resonanceBefore) > 0.0;
        m_resonance = resonance;

        for (int from = 0; from < numSamples; from += interval)
        {
            const auto count = std::min (interval, numSamples - from);
            auto goal = Ramp { static_cast<float> (delayFor (static_cast<double> (*cutoffs++), negative, m_sampleRate)),
                               m_feedback, m_level };

            if (moves)
            {
                const auto along = static_cast<double> (from + count) / static_cast<double> (numSamples);
                goal.feedback = feedbackAt (std::lerp (resonanceBefore, resonance, along));
                goal.level = static_cast<float> (level (static_cast<double> (goal.feedback)));
            }

            if (numChannels == 2)
                run<2> ({ channels[0] + from, channels[1] + from }, count, goal);
            else
                run<1> ({ channels[0] + from, nullptr }, count, goal);
        }
    }

private:
    /**
        Where the delay in samples, the feedback and the output's level go over an interval.
    */
    struct Ramp
    {
        float delay = 0.0f;
        float feedback = 0.0f;
        float level = 0.0f;
    };

    // Cubic (Catmull-Rom) interpolation between the middle two of four samples.
    template <typename Value>
    [[nodiscard]] static std::array<Value, 4> weightsAt (Value f) noexcept
    {
        const auto half = Value (0.5);
        return { half * f * (f * (Value (2.0) - f) - Value (1.0)),
                 half * (f * f * (Value (3.0) * f - Value (5.0)) + Value (2.0)),
                 half * f * (f * (Value (4.0) - Value (3.0) * f) + Value (1.0)), half * f * f * (f - Value (1.0)) };
    }

    // One interval. The delay, the feedback and the level go to their goals in straight lines, so a sweep has no steps.
    template <size_t Channels>
    void run (const std::array<float*, 2>& channels, int count, const Ramp& goal) noexcept
    {
        const auto slope = 1.0f / static_cast<float> (count);
        const auto delayStep = (goal.delay - m_delay) * slope;
        const auto feedbackStep = (goal.feedback - m_feedback) * slope;
        const auto levelStep = (goal.level - m_level) * slope;
        const std::array<float*, 2> lines { m_lines[0].data(), m_lines[1].data() };
        const auto mask = m_lines[0].size() - 1;
        const auto shortest = static_cast<float> (shortestDelay);
        auto write = m_write;

        for (int i = 0; i < count; ++i)
        {
            const auto along = static_cast<float> (i + 1);
            const auto delay = std::max (m_delay + delayStep * along, shortest);
            const auto whole = static_cast<int> (delay);
            const auto weights = weightsAt (delay - static_cast<float> (whole));
            const auto newest = write - static_cast<size_t> (whole) + 1;
            const auto g = m_feedback + feedbackStep * along;
            const auto gain = m_level + levelStep * along;

            for (size_t ch = 0; ch < Channels; ++ch)
            {
                auto* line = lines[ch];
                const auto delayed = weights[0] * line[newest & mask] + weights[1] * line[(newest - 1) & mask]
                                     + weights[2] * line[(newest - 2) & mask] + weights[3] * line[(newest - 3) & mask];
                const auto y = channels[ch][i] + g * delayed;
                line[write] = y;
                channels[ch][i] = gain * y;
            }

            if constexpr (Channels == 1)
                lines[1][write] = lines[0][write];

            write = (write + 1) & mask;
        }

        m_write = write;
        m_delay = goal.delay;
        m_feedback = goal.feedback;
        m_level = goal.level;
    }

    double m_sampleRate = 48000.0;
    std::array<std::vector<float>, 2> m_lines;
    size_t m_write = 0;
    bool m_used = false;  // since the last reset
    bool m_apart = false; // see apart()

    // Where the last interval ended, and the resonance the last block ended at.
    float m_delay = 0.0f;
    float m_feedback = 0.0f;
    float m_level = 1.0f;
    double m_resonance = 0.0;
};

} // namespace dawg
