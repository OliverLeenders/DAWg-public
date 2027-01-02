#pragma once

#include <algorithm>
#include <cstddef>

namespace dawg
{

/**
    Where a unison copy sits across the stereo field, for copies that are detuned evenly and count up from the lowest.

    Each pair of copies, detuned alike up and down, takes the two places of a pair, its lower copy left and right by
    turns, and the least detuned pair furthest out. So from four copies on, both sides have about the same pitch; of two
    or three, the lower one is left.

    @param copy   The copy, below count.
    @param count  How many copies there are.
    @return       Its place, counted from the left, below count.
*/
[[nodiscard]] constexpr std::size_t unisonPlace (std::size_t copy, std::size_t count) noexcept
{
    const auto lower = std::min (copy, count - 1 - copy); // of the copy's pair

    if (2 * lower + 1 == count)
        return copy; // the middle one

    const auto pair = count / 2 - 1 - lower; // counted from the least detuned one
    const auto onLeft = (pair % 2 == 0) == (copy == lower);
    return onLeft ? pair : count - 1 - pair;
}

} // namespace dawg
