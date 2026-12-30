#include "dawg/Wavetable.h"

#include "dawg/AnalogTables.h"
#include "dawg/AudioSource.h"
#include "dawg/CycleCutter.h"
#include "dawg/LadderTables.h"
#include "dawg/Modulation.h"
#include "dawg/VoicedTables.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

// Drawn and table waveforms (docs/design/voice-instrument-roadmap.md, A7).

namespace dawg::wavetable
{

namespace
{
constexpr int fftOrder = 11; // 2048
static_assert (1 << fftOrder == frameLength);

constexpr int builtinFrames = 64;

// A resonance rings many times in a cycle, and a fold moves quickly, so frames must be closer together for two neighbours
// not to cancel in between.
constexpr int fineFrames = 128;
constexpr int growlTable = 4;
constexpr int vowelsTable = 5;
constexpr int ladderSweepTable = 6;
constexpr int drivenLadderTable = 7;
constexpr int analogWavesTable = 8;
constexpr int choppedSawTable = 9;
constexpr int acidSquareTable = 10;
constexpr int foldedSineTable = 11;
constexpr double twoPi = 2.0 * std::numbers::pi;

[[nodiscard]] double fractionOf (double x) noexcept
{
    return x - std::floor (x);
}

// The built-in cycles: frame f of builtinFrames, at phase t.
[[nodiscard]] double basicShape (int shape, double t) noexcept
{
    switch (shape)
    {
        case 0:
            return std::sin (twoPi * t);
        case 1:
            if (t < 0.25)
                return 4.0 * t;

            return t < 0.75 ? 2.0 - 4.0 * t : 4.0 * t - 4.0;
        case 2:
            return 2.0 * fractionOf (t + 0.5) - 1.0;
        default:
            return t < 0.5 ? 1.0 : -1.0;
    }
}

[[nodiscard]] double builtinSample (int table, int frame, double t) noexcept
{
    const auto f = static_cast<double> (frame) / static_cast<double> (builtinFrames - 1);

    switch (table)
    {
        case 0: // Basic shapes: sine, triangle, saw, square, crossfaded in thirds
        {
            const auto position = f * 3.0;
            const auto from = std::min (static_cast<int> (position), 2);
            const auto mix = position - static_cast<double> (from);
            return (1.0 - mix) * basicShape (from, t) + mix * basicShape (from + 1, t);
        }

        case 1: // Pulse width
            return t < 0.5 - 0.48 * f ? 1.0 : -1.0;

        case 2: // Harmonics
        {
            auto sum = 0.0;

            for (int n = 1; n <= frame + 1; ++n)
                sum += std::sin (twoPi * n * t) / n;

            return sum;
        }

        default: // Sync
            return 2.0 * fractionOf (t * (1.0 + 7.0 * f)) - 1.0;
    }
}

[[nodiscard]] bool sameCurve (const Curve& a, const Curve& b) noexcept
{
    return std::ranges::equal (a, b,
                               [] (const CurvePoint& p, const CurvePoint& q)
                               {
                                   return p.time == q.time && juce::exactlyEqual (p.value, q.value)
                                          && p.shape == q.shape && juce::exactlyEqual (p.tension, q.tension)
                                          && juce::exactlyEqual (p.handleTime, q.handleTime)
                                          && juce::exactlyEqual (p.handleValue, q.handleValue);
                               });
}

[[nodiscard]] int validFrameLength (int length) noexcept
{
    return std::ranges::find (fileFrameLengths, length) != fileFrameLengths.end() ? length : frameLength;
}

// The first frames of a file, its channels averaged.
[[nodiscard]] std::vector<float> monoOf (const AudioSource& source, int frames)
{
    std::vector<float> mono (static_cast<size_t> (frames), 0.0f);
    const auto buffer = source.readAllChannels (0, frames);
    const auto channels = buffer.getNumChannels();

    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < std::min (frames, buffer.getNumSamples()); ++i)
            mono[static_cast<size_t> (i)] += buffer.getSample (ch, i) / static_cast<float> (channels);

    return mono;
}

// A file's frames of `length` samples resampled to frameLength by moving their harmonics into a frameLength spectrum
// (lengths are powers of two). A shorter frame has fewer harmonics; a longer one loses those above frameLength / 2.
void appendResampled (std::vector<float>& cycles, std::span<const float> frame)
{
    const auto length = static_cast<int> (frame.size());

    if (length == frameLength)
    {
        cycles.insert (cycles.end(), frame.begin(), frame.end());
        return;
    }

    const juce::dsp::FFT forward (juce::roundToInt (std::log2 (length)));
    std::vector<float> spectrum (static_cast<size_t> (2 * length), 0.0f);
    std::ranges::copy (frame, spectrum.begin());
    forward.performRealOnlyForwardTransform (spectrum.data(), true);

    const juce::dsp::FFT inverse (fftOrder);
    std::vector<float> cycle (size_t { 2 } * frameLength, 0.0f);
    const auto scale = static_cast<float> (frameLength) / static_cast<float> (length);
    const auto bins = std::min (length, frameLength) / 2 - 1;

    for (int k = 0; k <= bins; ++k)
    {
        const auto real = 2 * static_cast<size_t> (k);
        cycle[real] = spectrum[real] * scale;
        cycle[real + 1] = spectrum[real + 1] * scale;
    }

    inverse.performRealOnlyInverseTransform (cycle.data());
    cycles.insert (cycles.end(), cycle.begin(), cycle.begin() + frameLength);
}
} // namespace

int levelFor (double step, double sampleRate) noexcept
{
    if (! (step > 0.0) || ! (sampleRate > 0.0))
        return 0;

    // Harmonic h at h * step cycles a sample folds back to 1 - h * step: keep that above 18 kHz.
    const auto limit = std::max (0.5, 1.0 - 18000.0 / sampleRate);
    const auto needed = std::ceil (std::log2 (static_cast<double> (topHarmonics) * step / limit));
    return std::clamp (static_cast<int> (needed), 0, levelCount - 1);
}

Frames framesAt (const Table& table, int level, double position) noexcept
{
    if (table.frames <= 1)
        return { table.cycle (0, level), nullptr, 0.0f };

    const auto x = std::clamp (position, 0.0, 1.0) * static_cast<double> (table.frames - 1);
    const auto from = std::min (static_cast<int> (x), table.frames - 2);
    const auto mix = static_cast<float> (x - static_cast<double> (from));

    if (mix < 1.0e-4f)
        return { table.cycle (from, level), nullptr, 0.0f };

    if (mix > 1.0f - 1.0e-4f)
        return { table.cycle (from + 1, level), nullptr, 0.0f };

    return { table.cycle (from, level), table.cycle (from + 1, level), mix };
}

float read (const Table& table, int level, double position, double phase) noexcept
{
    return read (framesAt (table, level, position), phase);
}

const Table* builtinTable (int index)
{
    static std::mutex lock;
    static std::array<std::shared_ptr<const Table>, builtinNames.size()> tables;
    const auto i = static_cast<size_t> (std::clamp (index, 0, static_cast<int> (builtinNames.size()) - 1));
    const std::scoped_lock held (lock);

    if (tables[i] == nullptr)
    {
        Recipe recipe;
        recipe.kind = Kind::builtin;
        recipe.builtin = static_cast<int> (i);
        tables[i] = build (cyclesOf (recipe), true);
    }

    return tables[i].get();
}

bool Recipe::operator== (const Recipe& other) const noexcept
{
    if (kind != other.kind)
        return false;

    switch (kind)
    {
        case Kind::curve:
            return sameCurve (curve, other.curve);
        case Kind::builtin:
            return builtin == other.builtin;
        case Kind::file:
            return source == other.source && (fileFrameLength == eachCycle) == (other.fileFrameLength == eachCycle)
                   && validFrameLength (fileFrameLength) == validFrameLength (other.fileFrameLength);
    }

    return false;
}

std::vector<float> cyclesOf (const Recipe& recipe)
{
    std::vector<float> cycles;

    switch (recipe.kind)
    {
        case Kind::curve:
        {
            const std::span<const CurvePoint> points =
                recipe.curve.empty() ? std::span<const CurvePoint> (lfoSineShape) : std::span (recipe.curve);
            cycles.resize (frameLength);

            for (int i = 0; i < frameLength; ++i)
                cycles[static_cast<size_t> (i)] = static_cast<float> (std::clamp (
                    evaluateCurve (points,
                                   static_cast<double> (i) / frameLength * static_cast<double> (modulationShapeTicks),
                                   0.0),
                    -1.0, 1.0));

            break;
        }

        case Kind::builtin:
        {
            const auto table = std::clamp (recipe.builtin, 0, static_cast<int> (builtinNames.size()) - 1);

            switch (table)
            {
                case growlTable:
                    return growlCycles (builtinFrames);
                case vowelsTable:
                    return vowelCycles (builtinFrames);
                case ladderSweepTable:
                    return ladderCycles (fineFrames, ladderSweep);
                case drivenLadderTable:
                    return ladderCycles (fineFrames, drivenLadder);
                case analogWavesTable:
                    return analogWaveCycles (analogWaveFrames);
                case choppedSawTable:
                    return choppedSawCycles (builtinFrames);
                case acidSquareTable:
                    return acidSquareCycles (builtinFrames);
                case foldedSineTable:
                    return foldedSineCycles (fineFrames);
                default:
                    break;
            }

            cycles.resize (static_cast<size_t> (builtinFrames) * frameLength);

            for (int f = 0; f < builtinFrames; ++f)
                for (int i = 0; i < frameLength; ++i)
                    cycles[static_cast<size_t> (f) * frameLength + static_cast<size_t> (i)] =
                        static_cast<float> (builtinSample (table, f, static_cast<double> (i) / frameLength));

            break;
        }

        case Kind::file:
        {
            const auto available = recipe.source != nullptr ? recipe.source->frames() : 0;

            if (recipe.fileFrameLength == eachCycle && available > 0)
            {
                const auto rate = recipe.source->sampleRate();
                const auto most = static_cast<juce::int64> (longestRecording * rate);
                cycles = cutAtCycles (monoOf (*recipe.source, static_cast<int> (std::min (available, most))), rate);

                if (! cycles.empty())
                    break;
            }

            const auto length = validFrameLength (recipe.fileFrameLength);
            const auto count = static_cast<int> (std::clamp<juce::int64> (available / length, 1, maxFrames));
            const auto readFrames =
                static_cast<int> (std::min<juce::int64> (available, static_cast<juce::int64> (count) * length));
            auto mono = readFrames > 0 ? monoOf (*recipe.source, readFrames) : std::vector<float> {};
            mono.resize (static_cast<size_t> (count) * static_cast<size_t> (length));

            for (int f = 0; f < count; ++f)
                appendResampled (cycles,
                                 std::span (mono).subspan (static_cast<size_t> (f) * static_cast<size_t> (length),
                                                           static_cast<size_t> (length)));

            break;
        }
    }

    if (cycles.empty())
        cycles.assign (frameLength, 0.0f);

    return cycles;
}

std::shared_ptr<const Table> build (std::span<const float> cycles, bool normalise)
{
    auto table = std::make_shared<Table>();
    table->frames = std::clamp (static_cast<int> (cycles.size() / frameLength), 1, maxFrames);
    table->samples.assign (static_cast<size_t> (table->frames) * levelCount * (frameLength + 1), 0.0f);

    auto scale = 1.0f;

    if (normalise)
    {
        const auto used = cycles.first (std::min (cycles.size(), static_cast<size_t> (table->frames) * frameLength));
        const auto peak = used.empty() ? 0.0f : std::ranges::max (used, {}, [] (float x) { return std::abs (x); });

        if (std::abs (peak) > 1.0e-9f)
            scale = 1.0f / std::abs (peak);
    }

    const juce::dsp::FFT fft (fftOrder);
    std::vector<float> spectrum (size_t { 2 } * frameLength);
    std::vector<float> level (size_t { 2 } * frameLength);

    for (int f = 0; f < table->frames; ++f)
    {
        std::ranges::fill (spectrum, 0.0f);

        for (size_t i = 0; i < frameLength; ++i)
        {
            const auto index = static_cast<size_t> (f) * frameLength + i;
            spectrum[i] = index < cycles.size() ? cycles[index] * scale : 0.0f;
        }

        fft.performRealOnlyForwardTransform (spectrum.data(), true);

        for (int l = 0; l < levelCount; ++l)
        {
            // The harmonics this level keeps, without DC.
            const auto harmonics = topHarmonics >> l;
            std::ranges::fill (level, 0.0f);
            std::copy (spectrum.begin() + 2, spectrum.begin() + std::ptrdiff_t { 2 } * (harmonics + 1),
                       level.begin() + 2);
            fft.performRealOnlyInverseTransform (level.data());

            auto* out = table->samples.data()
                        + (static_cast<size_t> (f) * levelCount + static_cast<size_t> (l)) * (frameLength + 1);
            std::copy (level.begin(), level.begin() + frameLength, out);
            out[frameLength] = out[0];
        }
    }

    return table;
}

std::optional<int> frameLengthIn (const juce::File& file)
{
    juce::FileInputStream in (file);

    if (! in.openedOk())
        return std::nullopt;

    std::array<char, 4> id {};

    if (in.read (id.data(), 4) != 4 || std::memcmp (id.data(), "RIFF", 4) != 0)
        return std::nullopt;

    in.readInt(); // the RIFF size

    if (in.read (id.data(), 4) != 4 || std::memcmp (id.data(), "WAVE", 4) != 0)
        return std::nullopt;

    while (! in.isExhausted())
    {
        if (in.read (id.data(), 4) != 4)
            return std::nullopt;

        const auto size = static_cast<juce::int64> (static_cast<juce::uint32> (in.readInt()));
        const auto next = in.getPosition() + size + (size & 1);

        if (std::memcmp (id.data(), "clm ", 4) == 0)
        {
            juce::MemoryBlock text;
            in.readIntoMemoryBlock (text, std::min<juce::int64> (size, 256));
            const auto content = text.toString();
            const auto marker = content.indexOf ("<!>");

            if (marker < 0)
                return std::nullopt;

            const auto length = content.substring (marker + 3).getIntValue();

            if (std::ranges::find (fileFrameLengths, length) == fileFrameLengths.end())
                return std::nullopt;

            return length;
        }

        if (! in.setPosition (next))
            return std::nullopt;
    }

    return std::nullopt;
}

std::optional<int> suggestedFrameLength (const juce::File& file, juce::int64 frames)
{
    if (const auto length = frameLengthIn (file))
        return length;

    return frames % fileFrameLengths.front() != 0 ? std::optional { eachCycle } : std::nullopt;
}

// ---------------------------------------------------------------------------------------------------------
// Builder

Builder& Builder::shared()
{
    static Builder builder;
    return builder;
}

Builder::Builder()
    : SnapshotBuilder ([] (const Recipe& recipe) { return build (cyclesOf (recipe), recipe.kind != Kind::curve); })
{
}

} // namespace dawg::wavetable
