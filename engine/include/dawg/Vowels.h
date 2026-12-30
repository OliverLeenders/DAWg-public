#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace dawg
{

/**
    The formants that a Vowel has.
*/
inline constexpr size_t formantCount = 5;

/**
    One vowel's formants, the peaks that a mouth's shape gives a voice.
*/
struct Vowel
{
    std::array<double, formantCount> frequencies; ///< Their centres in Hz.
    std::array<double, formantCount> levels;      ///< Their levels in dB.
    std::array<double, formantCount> bandwidths;  ///< Their widths in Hz.
};

/**
    A, E, I, O and U, a bass voice's (the Csound manual's formant table).
*/
inline constexpr std::array<Vowel, 5> vowels { {
    { { 600, 1040, 2250, 2450, 2750 }, { 0, -7, -9, -9, -20 }, { 60, 70, 110, 120, 130 } },
    { { 400, 1620, 2400, 2800, 3100 }, { 0, -12, -9, -12, -18 }, { 40, 80, 100, 120, 120 } },
    { { 250, 1750, 2600, 3050, 3340 }, { 0, -30, -16, -22, -28 }, { 60, 90, 100, 120, 120 } },
    { { 400, 750, 2400, 2600, 2900 }, { 0, -11, -21, -20, -40 }, { 40, 80, 100, 120, 120 } },
    { { 350, 600, 2400, 2675, 2950 }, { 0, -20, -32, -28, -36 }, { 40, 80, 100, 120, 120 } },
} };

/**
    The formants between vowels: frequencies are interpolated on a log scale, levels in dB and bandwidths linearly, then
    frequencies and bandwidths are scaled by the shift.

    @param vowel  0 to 100 % across A, E, I, O and U.
    @param shift  Semitones up, -12 to 12.
    @return       The formants.
*/
[[nodiscard]] inline Vowel formantsAt (double vowel, double shift) noexcept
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
            scale * std::exp (std::log (a.frequencies[i]) * (1.0 - fraction) + std::log (b.frequencies[i]) * fraction);
        result.levels[i] = a.levels[i] + (b.levels[i] - a.levels[i]) * fraction;
        result.bandwidths[i] = scale * (a.bandwidths[i] + (b.bandwidths[i] - a.bandwidths[i]) * fraction);
    }

    return result;
}

} // namespace dawg
