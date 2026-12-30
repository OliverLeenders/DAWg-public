#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

// What goes round in the feedback of the Frequency Shifter and of the Pitch Shifter.

namespace dawg
{

/**
    What the feedback can come to: straight up to about 0 dBFS, and never past four times that.

    @param x  A sample.
    @return   It, held.
*/
[[nodiscard]] inline double heldFeedback (double x) noexcept
{
    return x / std::sqrt (1.0 + x * x / 16.0);
}

/**
    What goes round in a shifter's feedback: without the lowest and the highest sounds. A shift sends every sound there in the
    end, where nobody hears it but it takes up level, and one that came back to the same place every time would never end.
*/
class ShiftLoop
{
public:
    /**
        Sets the sample rate, and resets.

        @param sampleRate  The sample rate.
        @param lowestHz    Below here it gets quieter.
    */
    void prepare (double sampleRate, double lowestHz) noexcept
    {
        m_low = std::exp (-2.0 * std::numbers::pi * lowestHz / sampleRate);
        const auto t = std::tan (std::numbers::pi * std::min (highestHz / sampleRate, 0.4));
        m_high = t / (1.0 + t);
        m_highBack = (1.0 - t) / (1.0 + t);
        reset();
    }

    /**
        Forgets what goes round.
    */
    void reset() noexcept
    {
        m_in = 0.0;
        m_middle = 0.0;
        m_out = 0.0;
    }

    /**
        Returns what comes back at this sample.
    */
    [[nodiscard]] double last() const noexcept { return m_out; }

    /**
        Takes one sample in.

        @param wet  What came out of the shifter.
    */
    void process (double wet) noexcept
    {
        const auto x = heldFeedback (wet);
        const auto middle = m_low * (m_middle + x - m_in);
        m_out = m_high * (middle + m_middle) + m_highBack * m_out;
        m_in = x;
        m_middle = middle;
    }

private:
    static constexpr double highestHz = 16000.0;

    double m_low = 0.0;
    double m_high = 0.0;
    double m_highBack = 0.0;
    double m_in = 0.0;
    double m_middle = 0.0;
    double m_out = 0.0;
};

} // namespace dawg
