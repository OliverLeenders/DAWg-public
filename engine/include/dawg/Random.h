#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>

namespace dawg
{

/**
    Mixes two numbers into a seed that differs in about half its bits when either input changes by one (the splitmix64
    finaliser applied to a combination of both). Used to derive a seed from a node, a note and a seed parameter
    (docs/design/voice-instrument-roadmap.md, A3).

    @param a  A number, such as the previous seed.
    @param b  Another number, such as a note id.
    @return   The mixed seed.
*/
[[nodiscard]] constexpr juce::uint64 mixSeed (juce::uint64 a, juce::uint64 b) noexcept
{
    auto z = a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6U) + (a >> 2U));
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
}

/**
    A seed that differs on every call, for a node set to new random values on every play (A3's "New per play").

    @note  Any thread. Never allocates or locks.
*/
[[nodiscard]] inline juce::uint64 freshSeed() noexcept
{
    static std::atomic<juce::uint64> calls { 0 };
    return mixSeed (static_cast<juce::uint64> (juce::Time::getHighResolutionTicks()), calls.fetch_add (1) + 1U);
}

/**
    A small random number generator (PCG32: a 64-bit linear congruential state with a permuted 32-bit output) that
    every random source in the engine uses, so that a seed fully decides what it produces
    (docs/design/voice-instrument-roadmap.md, A3).

    @note  Never allocates; safe on the audio thread.
*/
class Random
{
public:
    /**
        Creates a generator seeded with 0.
    */
    constexpr Random() noexcept { seed (0); }

    /**
        Creates a generator.

        @param value  The seed.
    */
    constexpr explicit Random (juce::uint64 value) noexcept { seed (value); }

    /**
        Starts the sequence again from a seed: the same seed gives the same numbers.

        @param value  The seed.
    */
    constexpr void seed (juce::uint64 value) noexcept
    {
        m_state = 0;
        next();
        m_state += value;
        next();
    }

    /**
        Returns the next number, uniform over all 32-bit values.
    */
    constexpr std::uint32_t next() noexcept
    {
        const auto old = m_state;
        m_state = old * 6364136223846793005ULL + increment;
        const auto shifted = static_cast<std::uint32_t> (((old >> 18U) ^ old) >> 27U);
        const auto rotation = static_cast<std::uint32_t> (old >> 59U);
        return (shifted >> rotation) | (shifted << ((32U - rotation) & 31U));
    }

    /**
        Returns the next number in [0, 1).
    */
    [[nodiscard]] constexpr float unit() noexcept
    {
        return static_cast<float> (next() >> 8U) * (1.0f / 16777216.0f); // 24 bits: exact in a float
    }

    /**
        Returns the next number in [-1, 1).
    */
    [[nodiscard]] constexpr float bipolar() noexcept { return unit() * 2.0f - 1.0f; }

    /**
        Returns the next whole number in [0, count), or 0 when count is 0.

        @param count  How many values there are to pick from.
    */
    [[nodiscard]] constexpr std::uint32_t below (std::uint32_t count) noexcept
    {
        return count == 0 ? 0 : static_cast<std::uint32_t> ((static_cast<juce::uint64> (next()) * count) >> 32U);
    }

private:
    static constexpr juce::uint64 increment = 1442695040888963407ULL;
    juce::uint64 m_state = 0;
};

} // namespace dawg
