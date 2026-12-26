#pragma once

#include "dawg/Modulation.h"

#include <algorithm>
#include <cmath>

namespace dawg
{

/**
    A parameter's value sample by sample, without the jumps that click: a set or automated one, which steps from block to
    block, ramps to each new value over 20 ms, and a modulated one follows its per-sample values closely
    (docs/design/modulation.md, M5). The first value after reset() is taken as it is, so a note starts where its
    parameters are.
*/
class ParamRamp final
{
public:
    /**
        How a modulated value is followed.
    */
    enum class Follow
    {
        smoothed, ///< Over modulationSmoothingSeconds, so that a source's jump doesn't click.
        exact     ///< As it is, for a pitch that has to be in tune from its first sample.
    };

    /**
        Creates a ramp.

        @param follow  How it follows modulation.
    */
    explicit ParamRamp (Follow follow = Follow::smoothed) noexcept
        : m_follow (follow)
    {
    }

    /**
        Sets the sample rate, and resets.

        @param sampleRate  The sample rate.
    */
    void prepare (double sampleRate) noexcept
    {
        m_length = std::max (1, static_cast<int> (std::lround (rampSeconds * sampleRate)));
        m_coefficient = m_follow == Follow::exact ? 1.0f : modulationSmoothingCoefficient (sampleRate);
        reset();
    }

    /**
        Forgets where the value was: the next block starts at its own.
    */
    void reset() noexcept { m_started = false; }

    /**
        Starts a block.

        @param target     The parameter's value.
        @param modulated  Its values per sample while it is modulated (ProcessContext::modulatedValues()), else nullptr.
    */
    void begin (float target, const float* modulated = nullptr) noexcept
    {
        m_modulated = modulated;

        if (! m_started)
        {
            m_started = true;
            m_value = modulated != nullptr ? modulated[0] : target;
            m_target = m_value;
            m_left = 0;
        }

        if (modulated != nullptr)
        {
            // Ramps on from wherever the modulation leaves it.
            m_left = 0;
            m_target = std::nanf ("");
        }
        else if (! (std::abs (target - m_target) <= 0.0f)) // also when the target is not a number yet
        {
            m_target = target;
            m_left = m_length;
            m_step = (target - m_value) / static_cast<float> (m_length);
        }
    }

    /**
        Moves one sample on. Call once for each sample of the block, in order.

        @param sample  The sample in the block.
        @return        The value there.
    */
    [[nodiscard]] float next (int sample) noexcept
    {
        if (m_modulated != nullptr)
            m_value = m_follow == Follow::exact ? m_modulated[sample]
                                                : m_value + (m_modulated[sample] - m_value) * m_coefficient;
        else if (m_left > 0)
            m_value = --m_left == 0 ? m_target : m_value + m_step;

        return m_value;
    }

private:
    static constexpr double rampSeconds = 0.02;

    Follow m_follow;
    const float* m_modulated = nullptr;
    int m_length = 1;
    int m_left = 0; // samples until the target
    float m_coefficient = 1.0f;
    float m_value = 0.0f;
    float m_target = 0.0f;
    float m_step = 0.0f;
    bool m_started = false;
};

} // namespace dawg
