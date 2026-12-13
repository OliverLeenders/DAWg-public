#pragma once

#include "dawg/Curve.h"
#include "dawg/Realtime.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace dawg
{
class AudioSource;
}

/**
    The oscillator's drawn and table waveforms (docs/design/voice-instrument-roadmap.md, A7): single-cycle frames turned
    into band-limited copies per octave (a mipmap) on a worker thread and handed to the audio thread as immutable
    snapshots.
*/
namespace dawg::wavetable
{

/**
    The samples in one stored cycle.
*/
inline constexpr int frameLength = 2048;

/**
    The most frames a table holds.
*/
inline constexpr int maxFrames = 256;

/**
    The band-limited copies of each frame: level k keeps the harmonics up to 512 >> k, so the last keeps only the
    fundamental.
*/
inline constexpr int levelCount = 10;

/**
    The harmonics level 0 keeps: a quarter of the frame length, so linear interpolation reads even the highest one from
    four samples a cycle.
*/
inline constexpr int topHarmonics = 512;

/**
    The frame lengths an audio file can be cut at; others mean frameLength.
*/
inline constexpr std::array<int, 5> fileFrameLengths { 256, 512, 1024, 2048, 4096 };

/**
    A built table: every frame at every level, each stored with one guard sample (a copy of its first) so a read
    between the last sample and the first needs no wrap.
*/
struct Table
{
    /**
        The number of frames, 1 to maxFrames.
    */
    int frames = 0;

    /**
        frames * levelCount cycles of frameLength + 1 samples, frame-major.
    */
    std::vector<float> samples;

    /**
        Returns one cycle.

        @param frame  The frame, 0 to frames - 1.
        @param level  The level, 0 to levelCount - 1.
        @return       frameLength + 1 samples.
    */
    [[nodiscard]] const float* cycle (int frame, int level) const noexcept
    {
        return samples.data()
               + (static_cast<size_t> (frame) * levelCount + static_cast<size_t> (level)) * (frameLength + 1);
    }
};

/**
    The level to play at a phase step, the one that keeps every harmonic from folding back below 18 kHz (or below
    Nyquist, at low rates). Harmonics between Nyquist and that fold above the audible range, so the switch from one
    level to the next takes away only what is above about 14 kHz.

    @param step        Cycles per sample at the rendering rate.
    @param sampleRate  The rendering rate in Hz.
    @return            0 to levelCount - 1.
*/
[[nodiscard]] int levelFor (double step, double sampleRate) noexcept;

/**
    The cycles a read at one level and position mixes: one frame, or two with the share of the second. Worked out once
    while the level and position hold, so a read per sample only interpolates.
*/
struct Frames
{
    const float* from = nullptr; ///< frameLength + 1 samples; null reads silence
    const float* to = nullptr;   ///< the next frame's, or null when the position is on `from`'s
    float mix = 0.0f;            ///< the share of `to`
};

/**
    Returns the cycles a table's read at a level and position mixes.

    @param table     The table.
    @param level     The level (levelFor()).
    @param position  0 (the first frame) to 1 (the last). On a frame, within a ten-thousandth of one, only that frame.
    @note  Never allocates; safe on the audio thread.
*/
[[nodiscard]] Frames framesAt (const Table& table, int level, double position) noexcept;

/**
    Reads frames at a phase, linearly interpolated.

    @param frames  framesAt()'s.
    @param phase   0 to 1.
    @note  Safe on the audio thread.
*/
[[nodiscard]] inline float read (const Frames& frames, double phase) noexcept
{
    if (frames.from == nullptr)
        return 0.0f;

    const auto x = phase * frameLength;
    const auto i = std::clamp (static_cast<int> (x), 0, frameLength - 1);
    const auto t = static_cast<float> (x - static_cast<double> (i));
    const auto a = frames.from[i] + t * (frames.from[i + 1] - frames.from[i]);

    if (frames.to == nullptr)
        return a;

    const auto b = frames.to[i] + t * (frames.to[i + 1] - frames.to[i]);
    return a + frames.mix * (b - a);
}

/**
    Reads a table: the frame at a position between frames, at a phase, linearly interpolated both ways. A position on a
    frame, within a ten-thousandth of one, reads that frame alone.

    @param table     The table.
    @param level     The level (levelFor()).
    @param position  0 (the first frame) to 1 (the last).
    @param phase     0 to 1.
    @return          The sample.
    @note  Never allocates; safe on the audio thread.
*/
[[nodiscard]] float read (const Table& table, int level, double position, double phase) noexcept;

/**
    What a table is made from.
*/
enum class Kind
{
    curve,   ///< A drawn cycle: GraphNode::modulationShape.
    builtin, ///< One of builtinNames.
    file,    ///< An audio file cut into frames.
};

/**
    The built-in tables, in the oscillator's Table choice order: Basic shapes (sine, triangle, saw and square, morphing,
    the pure shapes at frames 0, 21, 42 and 63), Pulse width (50 % to 2 %), Harmonics (a saw's harmonics added one by one)
    and Sync (a saw hard-synced at one to eight times the frequency). Each has 64 frames.
*/
inline constexpr std::array<const char*, 4> builtinNames { "Basic shapes", "Pulse width", "Harmonics", "Sync" };

/**
    Returns a built-in table, built on the first call and kept as long as the program runs, so the audio thread may hold
    it by pointer.

    @param index  The index into builtinNames (clamped).
    @return       The table; never null.
    @note  Any thread but the audio thread: the first call for a table builds it.
*/
[[nodiscard]] const Table* builtinTable (int index);

/**
    What a node asks the builder for. Equal recipes share one table.
*/
struct Recipe
{
    Kind kind = Kind::curve;                   ///< What the table is made from.
    Curve curve;                               ///< Kind::curve: the cycle; empty is the LFO's sine.
    int builtin = 0;                           ///< Kind::builtin: the index into builtinNames.
    std::shared_ptr<const AudioSource> source; ///< Kind::file: the file, or null for a missing one.
    int fileFrameLength = frameLength;         ///< Kind::file: the samples per frame in the file.

    /**
        Returns whether two recipes make the same table.
    */
    [[nodiscard]] bool operator== (const Recipe& other) const noexcept;
};

/**
    The cycles a recipe describes, frameLength samples each, before band-limiting.

    @param recipe  The recipe.
    @return        The cycles, back to back (at least one: silence for a missing file).
*/
[[nodiscard]] std::vector<float> cyclesOf (const Recipe& recipe);

/**
    Builds a table: each cycle's harmonics by FFT, then each level by an inverse FFT of the harmonics it keeps. The DC
    offset is taken out.

    @param cycles     Whole cycles of frameLength samples, back to back; at most maxFrames are used.
    @param normalise  Whether to scale the table so its loudest input sample is 1 (files and built-ins; a drawn cycle
                      plays as drawn).
    @return           The table.
*/
[[nodiscard]] std::shared_ptr<const Table> build (std::span<const float> cycles, bool normalise);

/**
    Reads the samples per frame a wavetable file names in a 'clm ' chunk ("<!>2048 ..."), as Serum writes them.

    @param file  A WAV file.
    @return      One of fileFrameLengths, or nullopt when the file names none.
*/
[[nodiscard]] std::optional<int> frameLengthIn (const juce::File& file);

/**
    A node's connection to the builder: its newest request and the tables built for it.
*/
class Inbox final
{
public:
    /**
        The tables for the audio thread.
    */
    SnapshotExchange<Table> exchange;

    /**
        Returns whether a build is waiting or running.
    */
    [[nodiscard]] bool pending() const noexcept { return m_pending.load(); }

private:
    friend class Builder;

    std::optional<Recipe> m_request; // under the builder's lock
    std::atomic<bool> m_pending { false };
};

/**
    The shared background thread that builds tables: the newest request per node, one at a time. Nodes asking for the
    same recipe (a voice graph's oscillator in every voice slot) get one table between them.
*/
class Builder final
{
public:
    /**
        Returns the builder.
    */
    [[nodiscard]] static Builder& shared();

    ~Builder();

    Builder (const Builder&) = delete;
    Builder& operator= (const Builder&) = delete;
    Builder (Builder&&) = delete;
    Builder& operator= (Builder&&) = delete;

    /**
        Asks for a table; replaces a request of the same inbox that hasn't started.

        @param inbox   The node's inbox.
        @param recipe  What to build.
        @note  Any thread but the audio thread.
    */
    void request (const std::shared_ptr<Inbox>& inbox, Recipe recipe);

    /**
        Waits until no request is waiting or running.
    */
    void waitIdle();

private:
    Builder();
    void run();
    [[nodiscard]] std::shared_ptr<const Table> tableFor (const Recipe& recipe);

    struct Cached
    {
        Recipe recipe;
        std::weak_ptr<const Table> table;
    };

    std::mutex m_lock;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::vector<std::weak_ptr<Inbox>> m_queue;
    std::vector<std::weak_ptr<Inbox>> m_known;
    std::vector<Cached> m_cache; // builder thread only
    bool m_busy = false;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace dawg::wavetable
