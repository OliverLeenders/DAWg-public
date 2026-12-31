#pragma once

#include "dawg/SnapshotBuilder.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace dawg
{
class AudioSource;
}

/**
    The recordings that Grains cuts its grains from (docs/design/grains.md, GR2, GR3): a file, or a sound of our own that
    is worked out on first use. They are prepared on a worker thread and handed to the audio thread as immutable snapshots.
*/
namespace dawg::grains
{

/**
    How much of a file is used, in seconds from its start.
*/
inline constexpr double longestSeconds = 60.0;

/**
    The silent frames on either side of each level, so a grain that interpolates at an end needs no test.
*/
inline constexpr int guardFrames = 4;

/**
    A recording at its own rate and at halves of it, each without what its rate can't hold, so a grain that plays several
    octaves up reads one that doesn't fold back.
*/
struct Material
{
    /**
        The recording at one rate: left and right in turn, with guardFrames of silence at either end.
    */
    struct Level
    {
        std::vector<float> samples; ///< The frames and the guards.
        int frames = 0;             ///< Without the guards.

        /**
            Returns a frame's left sample; the right one follows.

            @param index  -guardFrames to frames + guardFrames - 1.
        */
        [[nodiscard]] const float* at (int index) const noexcept
        {
            return samples.data() + 2 * static_cast<std::ptrdiff_t> (index + guardFrames);
        }
    };

    double sampleRate = 48000.0; ///< Of the first level.
    std::vector<Level> levels;   ///< At least one; each at half the rate of the one before.
};

/**
    The most levels a Material has: the last is for grains 32 times as fast.
*/
inline constexpr int mostLevels = 6;

/**
    The built-in sounds, in the order of the node's Sound choice. Each is ten seconds of C4 whose character changes from its
    start to its end: a choir from "oo" through "ah" to "ee", strings from dark to bright, and struck glass.
*/
inline constexpr std::array<const char*, 3> builtinNames { "Choir", "Strings", "Glass" };

/**
    What a node asks the builder for. Equal recipes share one recording.
*/
struct Recipe
{
    int builtin = 0;                           ///< The index into builtinNames, without a file.
    bool file = false;                         ///< Whether to use `source`.
    std::shared_ptr<const AudioSource> source; ///< The file, or null for a missing one, which is silent.

    /**
        Whether both ask for the same recording.
    */
    [[nodiscard]] bool operator== (const Recipe&) const = default;
};

/**
    Prepares a recording.

    @param audio       One channel, or two of which more are ignored.
    @param sampleRate  Its rate.
    @return            The recording; one of silence for no audio.
*/
[[nodiscard]] std::shared_ptr<const Material> build (const juce::AudioBuffer<float>& audio, double sampleRate);

/**
    Works out a built-in sound.

    @param index  The index into builtinNames (clamped).
    @return       Ten seconds in stereo at builtinRate.
    @note  Takes some tenths of a second.
*/
[[nodiscard]] juce::AudioBuffer<float> renderBuiltin (int index);

/**
    The rate of renderBuiltin().
*/
inline constexpr double builtinRate = 48000.0;

/**
    A built-in sound's picture: its largest value in each of 400 even stretches, for the node's panel.

    @param index  The index into builtinNames (clamped).
    @return       The values, or none before the builder has first worked the sound out.
    @note  Not for the audio thread.
*/
[[nodiscard]] std::vector<float> builtinPeaks (int index);

/**
    A node's connection to the builder.
*/
using Inbox = SnapshotBuilder<Recipe, Material>::Inbox;

/**
    The shared background thread that prepares recordings.
*/
class Builder final : public SnapshotBuilder<Recipe, Material>
{
public:
    /**
        Returns the builder.
    */
    [[nodiscard]] static Builder& shared();

private:
    Builder();
};

} // namespace dawg::grains
