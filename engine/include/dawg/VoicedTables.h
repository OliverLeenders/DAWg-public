#pragma once

#include <vector>

/**
    The built-in wavetables whose cycles come from a model of a sound, not from a formula for a shape
    (docs/design/modern-bass.md, MB6).
*/
namespace dawg::wavetable
{

/**
    A growl: a rough saw, distorted, that goes through a mouth which says "yo-ay-yeah" once from the first frame to the last.

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, all equally loud.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> growlCycles (int frames);

/**
    A voice on A, E, I, O and U, evenly from the first frame to the last, with the Formant node's vowels.

    @param frames  How many cycles.
    @return        The cycles, frameLength samples each, back to back, all equally loud.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> vowelCycles (int frames);

} // namespace dawg::wavetable
