#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

namespace dawg
{

/**
    A chain of up to 64 second-order sections that each take some of their band-pass away from the signal: the Filter's
    Notches and Disperser (docs/design/modern-bass.md, MB5).

    With s in terms of a section's own frequency its band-pass is s / (s^2 + k s + 1). Take k times that away and a
    notch is left, (s^2 + 1) / (s^2 + k s + 1). Take 2 k times it away and an all-pass is left,
    (s^2 - k s + 1) / (s^2 + k s + 1), which changes no level and holds back what is near the frequency.

    @note  Not thread-safe. Nothing here allocates.
*/
class SectionBank
{
public:
    static constexpr int maxNotches = 16;           ///< The most notches.
    static constexpr int allpassesPerStep = 4;      ///< All-passes for each step of the Disperser's Count.
    static constexpr int maxSections = 64;          ///< The most sections.
    static constexpr double notchesPerOctave = 2.0; ///< How close together the notches are.

    /**
        Notches' damping k for a resonance in per cent: a quarter of the notch's frequency wide, down to a fiftieth.
    */
    [[nodiscard]] static double notchDamping (double resonance) noexcept
    {
        return 0.25 * std::pow (0.08, std::clamp (resonance, 0.0, 100.0) / 100.0);
    }

    /**
        Disperser's damping k for a resonance in per cent: from sqrt 2, a delay over several octaves, to a tenth of that.
    */
    [[nodiscard]] static double allpassDamping (double resonance) noexcept
    {
        return std::numbers::sqrt2 * std::pow (0.1, std::clamp (resonance, 0.0, 100.0) / 100.0);
    }

    /**
        The frequency of one of several notches, which lie around the cutoff.

        @param cutoff  The cutoff in Hz.
        @param count   How many notches.
        @param index   Which one, from the lowest.
    */
    [[nodiscard]] static double notchFrequency (double cutoff, int count, int index) noexcept
    {
        return cutoff * std::exp2 ((index - 0.5 * (count - 1)) / notchesPerOctave);
    }

    /**
        Clears every section.
    */
    void reset() noexcept
    {
        m_states = {};
        m_used = 0;
    }

    /**
        Sets the chain to notches around a cutoff.

        @param cutoff      The cutoff in Hz.
        @param resonance   How narrow they are, in per cent.
        @param count       How many, 1 to maxNotches.
        @param sampleRate  The sample rate.
    */
    void setNotches (double cutoff, double resonance, int count, double sampleRate) noexcept
    {
        const auto k = notchDamping (resonance);
        const auto notches = std::clamp (count, 1, maxNotches);

        for (int i = 0; i < notches; ++i)
        {
            const auto frequency = notchFrequency (cutoff, notches, i);
            m_sections[static_cast<size_t> (i)] =
                sectionAt (frequency, k, k * presence (frequency, sampleRate), sampleRate);
        }

        use (notches);
    }

    /**
        Sets the chain to all-passes at a cutoff.

        @param cutoff      The cutoff in Hz.
        @param resonance   How narrow the band is that they hold back, in per cent.
        @param count       How many times allpassesPerStep of them.
        @param sampleRate  The sample rate.
    */
    void setAllpasses (double cutoff, double resonance, int count, double sampleRate) noexcept
    {
        const auto k = allpassDamping (resonance);
        const auto sections = std::clamp (count * allpassesPerStep, 1, maxSections);
        std::fill_n (m_sections.begin(), sections, sectionAt (cutoff, k, 2.0 * k, sampleRate));
        use (sections);
    }

    /**
        Runs one channel through the chain, in place.

        @param channel     0 or 1.
        @param samples     The samples.
        @param numSamples  How many.
    */
    void process (size_t channel, float* samples, int numSamples) noexcept
    {
        // Each section waits for its own last sample, and each sample for the section before. A few sections at a time,
        // one sample after the other, lets the processor overlap the two kinds of waiting. What the states alone decide
        // is split off, so that a sample passes a section in only two steps.
        constexpr int together = 8;
        auto& states = m_states[channel];

        for (int from = 0; from < m_used; from += together)
        {
            const auto to = static_cast<size_t> (std::min (from + together, m_used));

            for (int i = 0; i < numSamples; ++i)
            {
                auto x = samples[i];

                for (auto n = static_cast<size_t> (from); n < to; ++n)
                {
                    const auto& c = m_sections[n];
                    auto& s = states[n];
                    const auto rest = c.a1 * s.first - c.a2 * s.second;
                    const auto band = rest + c.a2 * x;
                    x = c.through * x - c.taken * rest;
                    s.first = 2.0f * band - s.first;
                    s.second += c.g2 * band;
                }

                samples[i] = x;
            }
        }
    }

    /**
        Copies the first channel's state to the second.
    */
    void copyState() noexcept { m_states[1] = m_states[0]; }

    /**
        The level of a chain of notches at a frequency.

        @param cutoff      The cutoff in Hz.
        @param resonance   How narrow they are, in per cent.
        @param count       How many.
        @param sampleRate  The sample rate.
        @param frequency   The frequency in Hz.
        @return            The level in dB.
    */
    [[nodiscard]] static double notchesDb (double cutoff, double resonance, int count, double sampleRate,
                                           double frequency) noexcept
    {
        const auto k = notchDamping (resonance);
        const auto notches = std::clamp (count, 1, maxNotches);
        const auto z1 =
            std::polar (1.0, -2.0 * std::numbers::pi * std::min (frequency, 0.4999 * sampleRate) / sampleRate);
        std::complex<double> h = 1.0;

        for (int i = 0; i < notches; ++i)
        {
            const auto at = notchFrequency (cutoff, notches, i);
            const auto s = (1.0 - z1) / (prewarped (at, sampleRate) * (1.0 + z1));
            h *= 1.0 - k * presence (at, sampleRate) * s / (s * s + k * s + 1.0);
        }

        return 20.0 * std::log10 (std::max (std::abs (h), 1.0e-9));
    }

private:
    // A state-variable filter (V. Zavalishin, "The Art of VA Filter Design"), of which only the band-pass is needed.
    struct Section
    {
        float a1 = 1.0f;
        float a2 = 0.0f;
        float g2 = 0.0f;
        float taken = 0.0f;   // how much of the band-pass is taken away
        float through = 1.0f; // how much of a sample goes straight through
    };

    struct State
    {
        float first = 0.0f;
        float second = 0.0f;
    };

    [[nodiscard]] static double highest (double sampleRate) noexcept { return std::min (20000.0, 0.45 * sampleRate); }

    // A notch fades away over the last tenth below the highest frequency, so that one that moves past it goes quietly.
    [[nodiscard]] static double presence (double frequency, double sampleRate) noexcept
    {
        const auto top = highest (sampleRate);
        return std::clamp ((top - frequency) / (0.1 * top), 0.0, 1.0);
    }

    [[nodiscard]] static double prewarped (double frequency, double sampleRate) noexcept
    {
        return std::tan (std::numbers::pi * std::min (frequency, highest (sampleRate)) / sampleRate);
    }

    [[nodiscard]] static Section sectionAt (double frequency, double k, double taken, double sampleRate) noexcept
    {
        const auto g = prewarped (frequency, sampleRate);
        const auto a1 = 1.0 / (1.0 + g * (g + k));
        return { static_cast<float> (a1), static_cast<float> (g * a1), static_cast<float> (2.0 * g),
                 static_cast<float> (taken), static_cast<float> (1.0 - taken * g * a1) };
    }

    // Sections that join the chain start from silence.
    void use (int sections) noexcept
    {
        for (auto& states : m_states)
            for (auto i = m_used; i < sections; ++i)
                states[static_cast<size_t> (i)] = {};

        m_used = sections;
    }

    std::array<Section, maxSections> m_sections {};
    std::array<std::array<State, maxSections>, 2> m_states {};
    int m_used = 0;
};

} // namespace dawg
