#include "dawg/HalfBand.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>

namespace dawg
{

namespace
{
using Lanes = juce::dsp::SIMDRegister<float>;
static_assert (Lanes::size() == 4, "a half-band runs four chains in one register");

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE load (const std::array<float, 4>& values) noexcept
{
    alignas (16) std::array<float, 4> aligned = values;
    return Lanes::fromRawArray (aligned.data());
}

[[nodiscard]] forcedinline std::array<float, 4> JUCE_VECTOR_CALLTYPE store (Lanes lanes) noexcept
{
    alignas (16) std::array<float, 4> aligned {};
    lanes.copyToRawArray (aligned.data());
    return aligned;
}

// Runs a sample through every stage: the four chains' allpasses, output = a x + s, s = x - a output. In the last
// stage of an odd count only the direct paths filter; the delayed ones keep their input, exactly (x 1 + y 0).
template <size_t MaxStages>
[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE allpasses (Lanes x, const std::array<Lanes, MaxStages>& alphas,
                                                                 std::array<Lanes, MaxStages>& states, size_t full,
                                                                 bool partial, Lanes active, Lanes passive) noexcept
{
    for (size_t n = 0; n < full; ++n)
    {
        const auto output = alphas[n] * x + states[n];
        states[n] = x - alphas[n] * output;
        x = output;
    }

    if (partial)
    {
        const auto output = alphas[full] * x + states[full];
        states[full] = x - alphas[full] * output;
        x = output * active + x * passive;
    }

    return x;
}
} // namespace

HalfBand::HalfBand (float transitionWidth, float stopbandDb)
{
    const auto design =
        juce::dsp::FilterDesign<float>::designIIRLowpassHalfBandPolyphaseAllpassMethod (transitionWidth, stopbandDb);
    std::vector<float> direct;
    std::vector<float> delayed;
    direct.reserve (static_cast<size_t> (design.directPath.size()));
    delayed.reserve (static_cast<size_t> (design.delayedPath.size()));

    for (int i = 0; i < design.directPath.size(); ++i)
        direct.push_back (design.directPath.getObjectPointer (i)->coefficients[0]);

    // The delayed path's first section is the delay itself.
    for (int i = 1; i < design.delayedPath.size(); ++i)
        delayed.push_back (design.delayedPath.getObjectPointer (i)->coefficients[0]);

    // JUCE splits them so: the direct path has as many as the delayed one, or one more.
    jassert (direct.size() >= delayed.size() && direct.size() <= delayed.size() + 1);
    jassert (direct.size() <= maxStages);
    m_stages = std::min (direct.size(), maxStages);

    for (size_t n = 0; n < m_stages; ++n)
    {
        const auto lower = n < delayed.size() ? delayed[n] : 0.0f;
        m_alphas[n] = { direct[n], lower, direct[n], lower };
    }

    const auto lastFilters = delayed.size() >= m_stages ? 1.0f : 0.0f;
    m_lastActive = { 1.0f, lastFilters, 1.0f, lastFilters };
}

void HalfBand::reset() noexcept
{
    m_states = {};
    m_delays = {};
}

// The coefficients and the state are copied into registers for the block: kept behind a pointer, they would be reloaded
// after every store to the output, which could alias them.
void HalfBand::interpolate (const std::array<const float*, 2>& from, const std::array<float*, 2>& to, size_t count,
                            size_t channels) noexcept
{
    std::array<Lanes, maxStages> alphas {};
    std::array<Lanes, maxStages> states {};

    for (size_t n = 0; n < m_stages; ++n)
    {
        alphas[n] = load (m_alphas[n]);
        states[n] = load (m_states[n]);
    }

    const auto active = load (m_lastActive);
    const auto passive = Lanes::expand (1.0f) - active;
    const auto partial = juce::exactlyEqual (m_lastActive[1], 0.0f);
    const auto full = partial ? m_stages - 1 : m_stages;
    const auto* left = from[0];
    const auto* right = channels > 1 ? from[1] : from[0];

    for (size_t i = 0; i < count; ++i)
    {
        const auto x = load ({ left[i], left[i], right[i], right[i] });
        const auto y = store (allpasses (x, alphas, states, full, partial, active, passive));
        to[0][2 * i] = y[0];
        to[0][2 * i + 1] = y[1];

        if (channels > 1)
        {
            to[1][2 * i] = y[2];
            to[1][2 * i + 1] = y[3];
        }
    }

    for (size_t n = 0; n < m_stages; ++n)
        m_states[n] = store (states[n]);
}

void HalfBand::decimate (const std::array<const float*, 2>& from, const std::array<float*, 2>& to, size_t count,
                         size_t channels) noexcept
{
    std::array<Lanes, maxStages> alphas {};
    std::array<Lanes, maxStages> states {};

    for (size_t n = 0; n < m_stages; ++n)
    {
        alphas[n] = load (m_alphas[n]);
        states[n] = load (m_states[n]);
    }

    const auto active = load (m_lastActive);
    const auto passive = Lanes::expand (1.0f) - active;
    const auto partial = juce::exactlyEqual (m_lastActive[1], 0.0f);
    const auto full = partial ? m_stages - 1 : m_stages;
    const auto* left = from[0];
    const auto* right = channels > 1 ? from[1] : from[0];
    auto leftDelay = m_delays[0];
    auto rightDelay = m_delays[1];

    for (size_t i = 0; i < count; ++i)
    {
        const auto x = load ({ left[2 * i], left[2 * i + 1], right[2 * i], right[2 * i + 1] });
        const auto y = store (allpasses (x, alphas, states, full, partial, active, passive));
        to[0][i] = (leftDelay + y[0]) * 0.5f;
        leftDelay = y[1];

        if (channels > 1)
            to[1][i] = (rightDelay + y[2]) * 0.5f;

        rightDelay = y[3];
    }

    for (size_t n = 0; n < m_stages; ++n)
        m_states[n] = store (states[n]);

    m_delays = { leftDelay, rightDelay };
}

namespace
{
// juce::dsp::Oversampling's half-bands at maximum quality: stage n's transition widths and stopbands, up and down.
[[nodiscard]] float upWidth (size_t stage) noexcept
{
    return stage == 0 ? 0.05f : 0.10f;
}

[[nodiscard]] float upStopband (size_t stage) noexcept
{
    return -90.0f + 10.0f * static_cast<float> (stage);
}

[[nodiscard]] float downWidth (size_t stage) noexcept
{
    return stage == 0 ? 0.06f : 0.12f;
}

[[nodiscard]] float downStopband (size_t stage) noexcept
{
    return -75.0f + 10.0f * static_cast<float> (stage);
}
} // namespace

Oversampler::Oversampler (int stages)
{
    const auto count = static_cast<size_t> (std::clamp (stages, 1, 2));
    m_stages.reserve (count);

    for (size_t n = 0; n < count; ++n)
        m_stages.push_back (
            Stage { HalfBand (upWidth (n), upStopband (n)), HalfBand (downWidth (n), downStopband (n)), {} });

    // The latency as JUCE works it out, and the fractional delay it rounds it up with (Oversampling::updateDelayLine):
    // between 0.618 and 1.618 samples, where a first-order Thiran allpass is well behaved.
    const juce::dsp::Oversampling<float> reference (
        1, count, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
    const auto latency = reference.getLatencyInSamples();
    auto fraction = 1.0f - (latency - std::floor (latency));

    if (juce::approximatelyEqual (fraction, 1.0f))
        fraction = 0.0f;
    else if (fraction < 0.618f)
        fraction += 1.0f;

    m_rounds = fraction > 0.0f;
    m_thiran = (1.0f - fraction) / (1.0f + fraction);
    m_wholeLatency = static_cast<int> (std::lround (latency + fraction));
}

void Oversampler::prepare (size_t maxBlockSize)
{
    auto length = std::max<size_t> (maxBlockSize, 1);

    for (auto& stage : m_stages)
    {
        length *= 2;

        for (auto& buffer : stage.buffers)
            buffer.assign (length, 0.0f);
    }

    reset();
}

void Oversampler::reset() noexcept
{
    for (auto& stage : m_stages)
    {
        stage.up.reset();
        stage.down.reset();
    }

    m_thiranIn = {};
    m_thiranOut = {};
}

std::array<float*, 2> Oversampler::up (const std::array<const float*, 2>& from, size_t channels, size_t count) noexcept
{
    auto source = from;
    std::array<float*, 2> result {};

    for (auto& stage : m_stages)
    {
        result = { stage.buffers[0].data(), stage.buffers[1].data() };
        stage.up.interpolate (source, result, count, channels);
        source = { result[0], result[1] };
        count *= 2;
    }

    return result;
}

void Oversampler::down (const std::array<float*, 2>& to, size_t channels, size_t count) noexcept
{
    // From the last stage's buffer down through each stage's: stage n decimates into stage n - 1's buffer, and the
    // first into `to`.
    for (auto n = m_stages.size(); n-- > 0;)
    {
        const auto& buffers = m_stages[n].buffers;
        const std::array<float*, 2> destination =
            n == 0 ? to
                   : std::array<float*, 2> { m_stages[n - 1].buffers[0].data(), m_stages[n - 1].buffers[1].data() };
        m_stages[n].down.decimate ({ buffers[0].data(), buffers[1].data() }, destination, count << n, channels);
    }

    if (! m_rounds)
        return;

    // JUCE's Thiran delay line: y[n] = x[n - 1] + a (x[n] - y[n - 1]).
    const auto a = m_thiran;

    for (size_t ch = 0; ch < channels; ++ch)
    {
        auto* samples = to[ch];
        auto last = m_thiranIn[ch];
        auto output = m_thiranOut[ch];

        for (size_t i = 0; i < count; ++i)
        {
            const auto input = samples[i];
            output = last + a * (input - output);
            last = input;
            samples[i] = output;
        }

        m_thiranIn[ch] = last;
        m_thiranOut[ch] = output;
    }

    // A mono block leaves the right channel's delay where the left's is, as the half-bands do.
    if (channels == 1)
    {
        m_thiranIn[1] = m_thiranIn[0];
        m_thiranOut[1] = m_thiranOut[0];
    }
}

} // namespace dawg
