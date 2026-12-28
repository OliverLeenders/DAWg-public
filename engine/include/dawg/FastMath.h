#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace dawg
{

/**
    2 to the power of x, within 1e-7 of itself, from a polynomial: for what runs at every sample or for every partial, where
    std::exp2 would be most of the cost.

    @param x  The exponent. Below -100 or above 100 it counts as that.
    @return   2^x.
*/
[[nodiscard]] inline float fastExp2 (float x) noexcept
{
    x = std::clamp (x, -100.0f, 100.0f);
    const auto whole = std::floor (x);
    const auto f = x - whole;
    const auto fraction =
        0.999999927f
        + f * (0.693152968f + f * (0.240154530f + f * (0.0558236044f + f * (0.00899258413f + f * 0.00187623291f))));
    constexpr int exponentBias = 127;
    constexpr int mantissaBits = 23;
    return fraction * std::bit_cast<float> ((static_cast<std::int32_t> (whole) + exponentBias) << mantissaBits);
}

/**
    The limit on whatever could grow without end, a feedback loop or a bank of resonators (docs/design/feedback-routing.md,
    R6): exact up to full scale, then bends towards +6 dBFS, and never gets there.

    @param x  A sample.
    @return   The limited sample.
*/
[[nodiscard]] inline float softLimit (float x) noexcept
{
    const auto size = std::abs (x);
    return size <= 1.0f ? x : std::copysign (1.0f + std::tanh (size - 1.0f), x);
}

} // namespace dawg
