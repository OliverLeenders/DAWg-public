#pragma once

#include <vector>

/**
    The built-in wavetables of analog synths' own waves: what their oscillators and wave shapers put out before any filter
    (docs/design/analog-tables.md, section 4).
*/
namespace dawg::wavetable
{

/**
    How many frames the Analog waves table has: five steps of twelve, so each of its six waves is a frame of its own.
*/
inline constexpr int analogWaveFrames = 61;

/**
    The waves of a transistor synth's oscillator, evenly from the first frame to the last: triangle, shark tooth (between
    the triangle and the saw), saw, square, wide pulse and narrow pulse. All come from analogSaw (LadderTables.h).

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, all equally loud.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> analogWaveCycles (int frames);

/**
    A saw that a pulse an octave above switches off for a part of the time, from whole in the first frame to two thin
    slices in the last.

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, quieter the more is switched off.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> choppedSawCycles (int frames);

/**
    One cycle of the acid synth's square: a falling saw through its one-transistor shaper, once it repeats itself.

    @param frequency  The note in Hz. The shaper's capacitors make the square narrower and its edge steeper as it rises.
    @param steps      The steps that the cycle is solved in, and the samples that come back.
    @return           The voltage at the transistor's collector.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<double> acidSquareCycle (double frequency, int steps);

/**
    The acid square as it is on the notes from C1 to C5, evenly in pitch from the first frame to the last.

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, all equally loud.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> acidSquareCycles (int frames);

/**
    One stage of the diode wavefolder: it passes on what is well below a diode's threshold, and turns back what is above.

    @param volts  The voltage going in.
    @return       The voltage coming out.
*/
[[nodiscard]] double foldStage (double volts) noexcept;

/**
    A sine through six such stages in a row, louder with every frame, so it folds more and more often.

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, all equally loud.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> foldedSineCycles (int frames);

} // namespace dawg::wavetable
