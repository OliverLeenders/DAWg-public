#pragma once

#include <vector>

/**
    The built-in wavetables of a solved filter circuit: an analog saw held through a transistor ladder
    (docs/design/analog-tables.md).
*/
namespace dawg::wavetable
{

/**
    How the ladder is set.
*/
struct LadderSettings
{
    double resonance = 0.0; ///< The feedback, 0 to below 4, where the filter would sing by itself.
    double drive = 1.0;     ///< The saw's peak, in units of what bends a transistor pair (twice the thermal voltage).
};

/**
    One cycle of the analog saw through the ladder, once it repeats itself.

    @param cutoff    The cutoff as a multiple of the note's frequency.
    @param settings  How the ladder is set.
    @param steps     The steps that the cycle is solved in, and the samples that come back.
    @return          The cycle.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<double> ladderCycle (double cutoff, const LadderSettings& settings, int steps);

/**
    The analog saw that goes into the ladder: a cosine that takes nearly the whole cycle to rise and the rest to fall, as
    measured on a Minimoog Voyager (analog-tables.md, AT4).

    @param phase  0 to 1.
    @return       -1 to 1.
*/
[[nodiscard]] double analogSaw (double phase) noexcept;

/**
    The ladder's cutoff sweep, evenly in pitch from the note's second harmonic to its hundredth.

    @param frames    How many cycles.
    @param settings  How the ladder is set.
    @return          The cycles, frameLength samples each, back to back.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> ladderCycles (int frames, const LadderSettings& settings);

/**
    The built-in Ladder sweep.
*/
inline constexpr LadderSettings ladderSweep { 2.6, 1.2 };

/**
    The built-in Driven ladder.
*/
inline constexpr LadderSettings drivenLadder { 3.7, 3.0 };

} // namespace dawg::wavetable
