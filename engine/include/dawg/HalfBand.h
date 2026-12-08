#pragma once

#include <array>
#include <cstddef>
#include <vector>

/**
    Oversampling by halving and doubling the sample rate with polyphase IIR half-band filters: the design JUCE's
    juce::dsp::Oversampling uses for filterHalfBandPolyphaseIIR, with its coefficients and latency, rendered with the
    filters' state in locals for a block (docs/design/voice-instrument-roadmap.md, section 7).
*/
namespace dawg
{

/**
    One half-band low-pass, as two cascades of first-order allpasses, one a sample behind the other: doubles a
    signal's rate, or halves it. Up to two channels, each with its own state.

    Each allpass's output feeds the next, and its state the same allpass a sample later, so a cascade is one long chain
    of dependent steps. The two paths of both channels are four such chains: they run side by side in the lanes of one
    SIMD register, each with the arithmetic it would have alone, so the result is the same to the bit. A mono signal
    runs in both channels' lanes, so the right channel's state follows the left's and is ready for a stereo block.
*/
class HalfBand
{
public:
    /**
        The most first-order allpasses a half-band may have, both paths together.
    */
    static constexpr size_t maxAllpasses = 16;

    /**
        Designs the filter.

        @param transitionWidth  The transition band's width, as a share of the doubled rate (JUCE's
                                normalisedTransitionWidth).
        @param stopbandDb       The stopband's level in dB, below zero.
    */
    HalfBand (float transitionWidth, float stopbandDb);

    /**
        Clears both channels' state.
    */
    void reset() noexcept;

    /**
        Doubles `count` samples of `channels` channels (1 or 2) to `count` * 2 in `to`, which must not overlap `from`.
    */
    void interpolate (const std::array<const float*, 2>& from, const std::array<float*, 2>& to, size_t count,
                      size_t channels) noexcept;

    /**
        Halves `count` * 2 samples of `channels` channels (1 or 2) to `count` in `to`, which may be `from` itself.
    */
    void decimate (const std::array<const float*, 2>& from, const std::array<float*, 2>& to, size_t count,
                   size_t channels) noexcept;

private:
    static constexpr size_t maxStages = maxAllpasses / 2;

    // Lanes: the left channel's direct and delayed paths, then the right's. Stage n is the direct path's allpass n
    // and the delayed path's allpass n; the delayed path has one fewer when the count is odd.
    std::array<std::array<float, 4>, maxStages> m_alphas {};
    std::array<std::array<float, 4>, maxStages> m_states {};
    std::array<float, 4> m_lastActive {}; // the last stage: 1 in the lanes it filters, 0 in those it passes
    size_t m_stages = 0;
    std::array<float, 2> m_delays {}; // the delayed path's last output, when decimating
};

/**
    2x or 4x oversampling of up to two channels: half-bands up, the caller's work at the high rate, half-bands down,
    then a first-order Thiran allpass that rounds the latency up to whole samples, as juce::dsp::Oversampling does with
    integer latency. Its filters are those of juce::dsp::Oversampling<float> (2 or 4x, filterHalfBandPolyphaseIIR, at
    maximum quality), so it sounds the same and has the same latency.
*/
class Oversampler
{
public:
    /**
        @param stages  1 for 2x, 2 for 4x.
    */
    explicit Oversampler (int stages);

    /**
        Makes room for blocks of up to `maxBlockSize` samples at the base rate.

        @note  Message thread.
    */
    void prepare (size_t maxBlockSize);

    /**
        Clears every filter.
    */
    void reset() noexcept;

    /**
        The latency at the base rate in whole samples.
    */
    [[nodiscard]] int latency() const noexcept { return m_wholeLatency; }

    /**
        The oversampling factor, 2 or 4.
    */
    [[nodiscard]] int factor() const noexcept { return 1 << m_stages.size(); }

    /**
        Raises `count` samples of `channels` channels to the high rate, in buffers of its own, and returns them.
    */
    [[nodiscard]] std::array<float*, 2> up (const std::array<const float*, 2>& from, size_t channels,
                                            size_t count) noexcept;

    /**
        Brings what up() returned back to `count` samples at the base rate in `to`. After a mono block the right
        channel's state is the left's, ready for a stereo one.
    */
    void down (const std::array<float*, 2>& to, size_t channels, size_t count) noexcept;

private:
    struct Stage
    {
        HalfBand up;
        HalfBand down;
        std::array<std::vector<float>, 2> buffers; // this stage's output when going up, at its doubled rate
    };

    std::vector<Stage> m_stages;
    int m_wholeLatency = 0;
    float m_thiran = 0.0f;               // the allpass's coefficient, or 0 when the latency is whole already
    std::array<float, 2> m_thiranIn {};  // the last input, per channel
    std::array<float, 2> m_thiranOut {}; // the last output
    bool m_rounds = false;
};

} // namespace dawg
