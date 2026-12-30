#include "dawg/AudioSource.h"
#include "dawg/CycleCutter.h"
#include "dawg/LadderTables.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <span>
#include <vector>

// Recordings of a held note cut at each cycle (docs/design/analog-tables.md, AT7).

using namespace dawg;
using namespace dawg::wavetable;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double twoPi = juce::MathConstants<double>::twoPi;
constexpr auto length = static_cast<size_t> (frameLength);

// A recording whose phase follows pitchOf (seconds) in Hz, with harmonics at levelOf (harmonic, seconds), each at a phase of
// its own as an instrument's are.
template <typename Pitch, typename Level>
[[nodiscard]] std::vector<float> recordingOf (double seconds, double sampleRate, Pitch pitchOf, Level levelOf)
{
    std::vector<float> audio (static_cast<size_t> (seconds * sampleRate));
    auto phase = 0.3;

    for (size_t i = 0; i < audio.size(); ++i)
    {
        const auto time = static_cast<double> (i) / sampleRate;
        const auto pitch = pitchOf (time);
        auto sum = 0.0;

        for (int n = 1; n * pitch < 0.45 * sampleRate && n <= 60; ++n)
            sum += levelOf (n, time) * std::sin (twoPi * n * phase + 0.7 * n * n);

        audio[i] = static_cast<float> (0.2 * sum);
        phase += pitch / sampleRate;
        phase -= std::floor (phase);
    }

    return audio;
}

[[nodiscard]] std::span<const float> frameIn (const std::vector<float>& cycles, size_t frame)
{
    return std::span (cycles).subspan (frame * length, length);
}

[[nodiscard]] std::complex<double> harmonicIn (std::span<const float> cycle, int harmonic)
{
    std::complex<double> sum;

    for (size_t i = 0; i < cycle.size(); ++i)
        sum += static_cast<double> (cycle[i])
               * std::polar (1.0, -twoPi * harmonic * static_cast<double> (i) / static_cast<double> (cycle.size()));

    return sum * 2.0 / static_cast<double> (cycle.size());
}

[[nodiscard]] double relative (std::span<const float> cycle, int harmonic)
{
    return juce::Decibels::gainToDecibels (std::abs (harmonicIn (cycle, harmonic)) / std::abs (harmonicIn (cycle, 1)));
}

[[nodiscard]] double rmsOf (std::span<const float> cycle)
{
    auto sum = 0.0;

    for (const auto value : cycle)
        sum += static_cast<double> (value) * static_cast<double> (value);

    return std::sqrt (sum / static_cast<double> (cycle.size()));
}
} // namespace

TEST_CASE ("a held note's cycles have its harmonics, whatever its pitch", "[wavetable][cutter]")
{
    const auto pitch = GENERATE (31.7, 55.3, 130.81, 440.0, 1234.5);
    const auto sampleRate = GENERATE (44100.0, 96000.0);
    INFO (pitch << " Hz at " << sampleRate);
    const auto audio =
        recordingOf (1.5, sampleRate, [=] (double) { return pitch; }, [] (int n, double) { return 1.0 / n; });
    const auto cycles = cutAtCycles (audio, sampleRate);
    const auto expected = std::min (static_cast<size_t> (maxFrames), static_cast<size_t> (1.5 * pitch) - 2);
    REQUIRE (cycles.size() / length >= expected);

    for (size_t f = 0; f < cycles.size() / length; f += 7)
    {
        INFO ("frame " << f);
        const auto frame = frameIn (cycles, f);
        CHECK_THAT (rmsOf (frame), WithinAbs (1.0, 0.001));

        for (int n = 2; n <= 40 && n * pitch < 15000.0; n += 3)
        {
            INFO ("harmonic " << n);
            CHECK_THAT (relative (frame, n), WithinAbs (-20.0 * std::log10 (n), 0.5));
        }

        // All start where the first does: at the start of the fundamental, as a sine.
        CHECK_THAT (std::arg (harmonicIn (frame, 1)), WithinAbs (-0.5 * juce::MathConstants<double>::pi, 0.35));
    }
}

TEST_CASE ("vibrato and a slow drift don't blur the cycles", "[wavetable][cutter]")
{
    // 25 cents each way at 5.5 Hz, and a semitone up over the three seconds.
    const auto audio = recordingOf (
        3.0, 48000.0,
        [] (double time) { return 98.0 * std::exp2 ((0.25 * std::sin (twoPi * 5.5 * time) + time / 3.0) / 12.0); },
        [] (int n, double) { return 1.0 / n; });
    const auto cycles = cutAtCycles (audio, 48000.0);
    REQUIRE (cycles.size() == length * maxFrames);

    for (size_t f = 0; f < maxFrames; f += 5)
        for (const auto n : { 2, 10, 30 })
        {
            INFO ("frame " << f << ", harmonic " << n);
            CHECK_THAT (relative (frameIn (cycles, f), n), WithinAbs (-20.0 * std::log10 (n), 1.0));
        }
}

TEST_CASE ("a recorded filter sweep becomes a table of the sweep", "[wavetable][cutter]")
{
    // The driven ladder table itself, played at 55 Hz from its first frame to its last.
    constexpr size_t frames = 128;
    constexpr double sampleRate = 48000.0;
    constexpr double pitch = 55.0;
    const auto table = build (ladderCycles (static_cast<int> (frames), drivenLadder), true);
    std::vector<float> audio (static_cast<size_t> (4.0 * sampleRate));

    for (size_t i = 0; i < audio.size(); ++i)
    {
        const auto phase = static_cast<double> (i) * pitch / sampleRate;
        audio[i] =
            read (*table, 0, static_cast<double> (i) / static_cast<double> (audio.size()), phase - std::floor (phase));
    }

    const auto cycles = cutAtCycles (audio, sampleRate);
    const auto count = cycles.size() / length;
    REQUIRE (count > 200);

    for (size_t f = 0; f < count; f += 10)
    {
        const auto position = (static_cast<double> (f) + 1.0) / (static_cast<double> (count) + 1.0);
        std::vector<float> expected (length);

        for (size_t i = 0; i < length; ++i)
            expected[i] = read (*table, 0, position, static_cast<double> (i) / static_cast<double> (length));

        for (const auto n : { 2, 3, 5, 9, 20, 60 })
        {
            const auto level = relative (expected, n);

            if (level < -45.0)
                continue;

            INFO ("frame " << f << ", harmonic " << n);
            CHECK_THAT (relative (frameIn (cycles, f), n), WithinAbs (level, 1.5));
        }
    }

    // What a Position between two frames plays keeps its level.
    for (size_t f = 0; f + 1 < count; ++f)
    {
        std::vector<float> middle (length);

        for (size_t i = 0; i < length; ++i)
            middle[i] = 0.5f * (cycles[f * length + i] + cycles[(f + 1) * length + i]);

        INFO ("frame " << f);
        CHECK (rmsOf (middle) > 0.97);
    }
}

TEST_CASE ("silence, and an octave that is easily misheard, don't get into the table", "[wavetable][cutter]")
{
    // Mostly even harmonics: it nearly repeats twice in a cycle. A second of silence stands on each side, and noise far
    // below. On the higher note many cycles fit between the start of the note and that of the first stretch that is loud.
    const auto pitch = GENERATE (65.4, 261.6);
    INFO (pitch << " Hz");
    juce::Random random (7);
    auto audio = recordingOf (
        2.0, 48000.0, [pitch] (double) { return pitch; },
        [] (int n, double) { return n % 2 == 0 ? 1.0 / n : 0.35 / n; });
    audio.insert (audio.begin(), 48000, 0.0f);
    audio.insert (audio.end(), 48000, 0.0f);

    for (auto& value : audio)
        value += 1.0e-4f * (random.nextFloat() - 0.5f);

    const auto cycles = cutAtCycles (audio, 48000.0);
    const auto count = cycles.size() / length;
    CHECK (count >= 120);
    CHECK (static_cast<double> (count) <= 2.0 * pitch + 1.0);

    for (size_t f = 0; f < count; ++f)
        CHECK_THAT (rmsOf (frameIn (cycles, f)), WithinAbs (1.0, 0.001));

    for (size_t f = 1; f + 1 < count; f += 5)
    {
        INFO ("frame " << f);
        CHECK_THAT (relative (frameIn (cycles, f), 2), WithinAbs (20.0 * std::log10 (0.5 / 0.35), 0.5));
        CHECK_THAT (relative (frameIn (cycles, f), 3), WithinAbs (20.0 * std::log10 (1.0 / 3.0), 0.5));
    }
}

TEST_CASE ("a filter that rings on one harmonic doesn't hide the note", "[wavetable][cutter]")
{
    // As measured on a stock sound: the fifth harmonic stands 11 dB above the next, and 25 dB above the first.
    const auto levelOf = [] (int n, double)
    {
        constexpr std::array levels { -46.0, -90.0, -32.0, -90.0, -21.0, -90.0, -37.0, -90.0, -44.0 };
        return n <= std::ssize (levels) ? std::pow (10.0, (levels.at (static_cast<size_t> (n - 1)) + 21.0) / 20.0)
                                        : 0.0;
    };
    const auto cycles = cutAtCycles (recordingOf (2.0, 48000.0, [] (double) { return 65.4; }, levelOf), 48000.0);
    REQUIRE (cycles.size() / length >= 120);

    for (size_t f = 0; f < cycles.size() / length; f += 5)
    {
        INFO ("frame " << f);
        CHECK_THAT (relative (frameIn (cycles, f), 5), WithinAbs (25.0, 0.5));
        CHECK_THAT (relative (frameIn (cycles, f), 3), WithinAbs (14.0, 0.5));
    }
}

TEST_CASE ("a sound without a pitch has no cycles", "[wavetable][cutter]")
{
    CHECK (cutAtCycles ({}, 48000.0).empty());
    CHECK (cutAtCycles (std::vector<float> (48000, 0.0f), 48000.0).empty());

    juce::Random random (3);
    std::vector<float> noise (96000);
    std::ranges::generate (noise, [&random] { return 2.0f * random.nextFloat() - 1.0f; });
    CHECK (cutAtCycles (noise, 48000.0).empty());

    // Less than two cycles.
    CHECK (cutAtCycles (recordingOf (
                            0.02, 48000.0, [] (double) { return 60.0; }, [] (int n, double) { return 1.0 / n; }),
                        48000.0)
               .empty());
}

TEST_CASE ("a file cut at each cycle is one recipe, and falls back to whole frames", "[wavetable][cutter]")
{
    const auto fileOf = [] (const std::vector<float>& audio)
    {
        juce::AudioBuffer<float> buffer (2, static_cast<int> (audio.size()));

        for (int ch = 0; ch < 2; ++ch)
            buffer.copyFrom (ch, 0, audio.data(), static_cast<int> (audio.size()));

        return AudioSource::fromBuffer (std::move (buffer), 48000.0);
    };

    const auto audio =
        recordingOf (1.0, 48000.0, [] (double) { return 100.0; }, [] (int n, double) { return 1.0 / n; });
    Recipe recipe;
    recipe.kind = Kind::file;
    recipe.source = fileOf (audio);
    auto cut = recipe;
    cut.fileFrameLength = eachCycle;
    CHECK_FALSE (cut == recipe);
    CHECK (Recipe { cut } == cut);
    CHECK (cyclesOf (cut) == cutAtCycles (audio, 48000.0));
    CHECK (cyclesOf (cut) != cyclesOf (recipe));

    juce::Random random (3);
    std::vector<float> noise (9000);
    std::ranges::generate (noise, [&random] { return 2.0f * random.nextFloat() - 1.0f; });
    recipe.source = fileOf (noise);
    cut.source = recipe.source;
    CHECK (cyclesOf (cut) == cyclesOf (recipe));

    cut.source = nullptr;
    CHECK (cyclesOf (cut).size() == length);
}
