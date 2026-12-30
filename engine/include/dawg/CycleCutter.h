#pragma once

#include <span>
#include <vector>

/**
    Wavetables from a plain recording of one held note (docs/design/analog-tables.md, AT7).
*/
namespace dawg::wavetable
{

/**
    How much of a recording is looked at, in seconds from its start.
*/
inline constexpr double longestRecording = 60.0;

/**
    Cuts a recording of a held note at its cycles: evenly spread from where the note begins to where it has died away, each
    stretched to frameLength samples, turned so that it lies on the one before, and brought to the same level.

    What is far quieter than the rest or has no pitch near the note's is left out.

    @param audio       The recording, mono.
    @param sampleRate  Its sample rate.
    @return            The cycles, back to back, at most maxFrames; empty if no steady pitch between 20 Hz and 2 kHz was
                       found.
    @note  Allocates; not for the audio thread.
*/
[[nodiscard]] std::vector<float> cutAtCycles (std::span<const float> audio, double sampleRate);

} // namespace dawg::wavetable
