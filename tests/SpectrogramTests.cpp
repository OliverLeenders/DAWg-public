#include "EffectTestUtils.h"
#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Spectrogram.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <random>

// The Spectrogram's analysis (docs/design/spectrogram.md): reassignment puts a tone's energy on its frequency and a
// click's on its time, resolves two close low tones that the plain STFT of the same size merges, and does bounded
// work; the node passes its input through and gives the panel its columns.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
[[nodiscard]] std::vector<float> tones (std::initializer_list<std::pair<double, double>> partials, int length,
                                        double phase = 0.0)
{
    std::vector<float> result (static_cast<size_t> (length));

    for (size_t i = 0; i < result.size(); ++i)
    {
        double sum = 0.0;
        auto p = phase;

        for (const auto& [frequency, amplitude] : partials)
        {
            sum += amplitude * std::sin (2.0 * std::numbers::pi * frequency * static_cast<double> (i) / sampleRate + p);
            p += 1.0;
        }

        result[i] = static_cast<float> (sum);
    }

    return result;
}

// Runs a signal through a Spectrogram and returns its columns (rows values each, dB).
[[nodiscard]] std::vector<std::vector<float>> columnsOf (const SpectrogramSettings& settings,
                                                         const std::vector<float>& signal)
{
    Spectrogram spectrogram;
    spectrogram.configure (settings);
    std::vector<float> flat;

    // In pieces of a panel frame (30 Hz), as the node pushes them.
    const auto piece = static_cast<size_t> (sampleRate / 30.0);

    for (size_t offset = 0; offset < signal.size(); offset += piece)
    {
        const auto count = std::min (piece, signal.size() - offset);
        spectrogram.push (std::span<const float> (signal).subspan (offset, count));
        static_cast<void> (spectrogram.takeColumns (flat));
    }

    std::vector<std::vector<float>> result;
    const auto rows = static_cast<size_t> (settings.rows);

    for (size_t start = 0; start + rows <= flat.size(); start += rows)
        result.emplace_back (flat.begin() + static_cast<std::ptrdiff_t> (start),
                             flat.begin() + static_cast<std::ptrdiff_t> (start + rows));

    return result;
}

// The power per row averaged over the columns from `skip` on, in dB.
[[nodiscard]] std::vector<double> averageDb (const std::vector<std::vector<float>>& columns, size_t skip)
{
    REQUIRE (columns.size() > skip);
    std::vector<double> sum (columns[0].size(), 0.0);

    for (auto c = skip; c < columns.size(); ++c)
        for (size_t row = 0; row < sum.size(); ++row)
            sum[row] += std::pow (10.0, columns[c][row] / 10.0);

    for (auto& value : sum)
        value = 10.0 * std::log10 (value / static_cast<double> (columns.size() - skip) + 1.0e-30);

    return sum;
}

// Two tones' separation in a profile: how far the quieter of the two true lines (the loudest row within 0.6 Hz of each
// frequency) stands above anything in the middle fifth between them, in dB. 0 or less: one blob, or a false line in
// the middle (where the beating of the two tones puts its energy when the window can't tell them apart).
[[nodiscard]] double dipDb (const std::vector<double>& profile, const Spectrogram& grid, double a, double b)
{
    const auto loudest = [&] (double from, double to)
    {
        double best = -1000.0;

        for (auto row = static_cast<int> (std::floor (grid.rowOf (from)));
             row <= static_cast<int> (std::ceil (grid.rowOf (to))); ++row)
            best = std::max (best, profile[static_cast<size_t> (row)]);

        return best;
    };

    const auto middle = 0.5 * (a + b);
    const auto fifth = 0.1 * (b - a);
    return std::min (loudest (a - 0.6, a + 0.6), loudest (b - 0.6, b + 0.6)) - loudest (middle - fifth, middle + fifth);
}

[[nodiscard]] std::unique_ptr<Spectrogram> gridFor (const SpectrogramSettings& settings)
{
    auto grid = std::make_unique<Spectrogram>();
    grid->configure (settings);
    return grid;
}
} // namespace

TEST_CASE ("reassignment moves a pure tone's energy onto its frequency", "[spectrogram][dsp]")
{
    // Frequencies between bins, at least eight bins up (near DC the negative frequencies' image pulls a little).
    for (const auto& [order, frequency] : { std::pair { 12, 123.4 }, std::pair { 12, 1234.5 }, std::pair { 12, 9876.5 },
                                            std::pair { 14, 41.3 }, std::pair { 14, 61.7 }, std::pair { 14, 1234.5 } })
    {
        CAPTURE (order, frequency);
        ReassignmentFrame frame (order);
        const auto signal = tones ({ { frequency, 1.0 } }, frame.size());
        frame.analyse (signal, sampleRate);
        const auto binHz = sampleRate / frame.size();
        const auto peak = static_cast<int> (std::lround (frequency / binHz));
        double total = 0.0;

        // Every bin of the main lobe lands within a hundredth of a bin of the tone, at the frame's centre.
        for (int bin = peak - 1; bin <= peak + 1; ++bin)
        {
            const auto point = frame.point (bin);
            CHECK_THAT (point.frequency, WithinAbs (frequency, 0.01 * binHz));
            CHECK_THAT (point.time * sampleRate, WithinAbs (0.0, 1.0));
            CHECK_THAT (point.slope, WithinAbs (0.0, 0.05));
        }

        // The whole main lobe holds the sine's energy: 1 for a full-scale sine.
        for (int bin = peak - 3; bin <= peak + 3; ++bin)
            total += frame.point (bin).power;

        CHECK_THAT (total, WithinAbs (1.0, 0.01));
        // Synchrosqueezing's complex sum over the lobe has the sine's amplitude.
        std::complex<double> sum;

        for (int bin = peak - 3; bin <= peak + 3; ++bin)
            sum += frame.value (bin);

        CHECK_THAT (std::abs (sum), WithinAbs (1.0, 0.01));
    }
}

TEST_CASE ("reassignment moves a click's energy onto its time", "[spectrogram][dsp]")
{
    ReassignmentFrame frame (12);

    for (const auto offset : { -1500, -300, 0, 700 })
    {
        CAPTURE (offset);
        std::vector<float> signal (static_cast<size_t> (frame.size()), 0.0f);
        signal[static_cast<size_t> (frame.size() / 2 + offset)] = 1.0f;
        frame.analyse (signal, sampleRate);

        // Every bin, low to high, says the click came `offset` samples after the centre and looks like a hit.
        for (const auto bin : { 10, 100, 1000, 2000 })
        {
            const auto point = frame.point (bin);
            CHECK_THAT (point.time * sampleRate, WithinAbs (offset, 0.01));
            CHECK_THAT (point.slope, WithinAbs (1.0, 0.01));
            CHECK_THAT (point.frequency, WithinAbs (bin * sampleRate / frame.size(), 0.01));
        }
    }
}

TEST_CASE ("a pure tone draws one thin line at 0 dB", "[spectrogram][dsp]")
{
    SpectrogramSettings settings;
    settings.sampleRate = sampleRate;
    settings.fftOrder = 13;

    for (const auto method : { SpectrogramMethod::reassigned, SpectrogramMethod::synchrosqueezed })
    {
        settings.method = method;
        CAPTURE (static_cast<int> (method));
        const auto columns = columnsOf (settings, tones ({ { 440.0, 1.0 } }, static_cast<int> (sampleRate * 2)));
        const auto grid = gridFor (settings);
        const auto profile = averageDb (columns, columns.size() / 2);
        const auto row = static_cast<size_t> (std::lround (grid->rowOf (440.0)));
        const auto loudest = static_cast<size_t> (std::distance (profile.begin(), std::ranges::max_element (profile)));

        CHECK (std::abs (static_cast<int> (loudest) - static_cast<int> (row)) <= 1);
        // The two rows around 440 Hz hold the tone between them: 0 dB together.
        CHECK_THAT (10.0
                        * std::log10 (std::pow (10.0, profile[row - 1] / 10.0) + std::pow (10.0, profile[row] / 10.0)
                                      + std::pow (10.0, profile[row + 1] / 10.0)),
                    WithinAbs (0.0, 0.5));
        // A semitone away there is nothing to speak of.
        CHECK (profile[static_cast<size_t> (std::lround (grid->rowOf (440.0 * 1.0595)))] < -60.0);
        CHECK (profile[static_cast<size_t> (std::lround (grid->rowOf (440.0 / 1.0595)))] < -60.0);
    }

    // The plain STFT's peak also reads 0 dB, but smeared over the neighbouring semitones.
    settings.method = SpectrogramMethod::stft;
    const auto columns = columnsOf (settings, tones ({ { 440.0, 1.0 } }, static_cast<int> (sampleRate * 2)));
    const auto grid = gridFor (settings);
    const auto profile = averageDb (columns, columns.size() / 2);
    CHECK_THAT (profile[static_cast<size_t> (std::lround (grid->rowOf (440.0)))], WithinAbs (0.0, 1.5));
    CHECK (profile[static_cast<size_t> (std::lround (grid->rowOf (440.0 * 1.0595)))] > -40.0);
}

TEST_CASE ("reassignment resolves 50 Hz and 55 Hz that the plain STFT of the same size merges", "[spectrogram][dsp]")
{
    // A 16384-point window at 48 kHz: 2.93 Hz bins, so the tones are 1.7 bins apart, inside the Hann window's main
    // lobe (4 bins wide). One window size, no multi-resolution, so the comparison is like for like.
    SpectrogramSettings settings;
    settings.sampleRate = sampleRate;
    settings.fftOrder = 14;
    settings.multiResolution = false;
    const auto signal = tones ({ { 50.0, 0.5 }, { 55.0, 0.5 } }, static_cast<int> (sampleRate * 4));

    const auto dip = [&] (SpectrogramMethod method, SpectrogramCleanup cleanup)
    {
        settings.method = method;
        settings.cleanup = cleanup;
        const auto columns = columnsOf (settings, signal);
        return dipDb (averageDb (columns, columns.size() / 3), *gridFor (settings), 50.0, 55.0);
    };

    // The plain STFT shows one blob: nothing between the tones is more than 3 dB below them.
    CHECK (dip (SpectrogramMethod::stft, SpectrogramCleanup::off) < 3.0);

    // Reassigned with the default clean-up, two lines with a clear gap between them. What is left in the gap is the
    // beating's energy, which the clean-up keeps as "hits"; keeping only lines empties the gap.
    for (const auto method : { SpectrogramMethod::reassigned, SpectrogramMethod::synchrosqueezed })
    {
        CAPTURE (static_cast<int> (method));
        CHECK (dip (method, SpectrogramCleanup::linesAndHits) > 6.0);
        CHECK (dip (method, SpectrogramCleanup::lines) > 25.0);
    }
}

TEST_CASE ("a window twice as long resolves the tones much better reassigned than plain", "[spectrogram][dsp]")
{
    // At 32768 points (1.46 Hz bins) the plain STFT just starts to separate them; reassignment separates them fully.
    SpectrogramSettings settings;
    settings.sampleRate = sampleRate;
    settings.fftOrder = 15;
    settings.multiResolution = false;
    const auto signal = tones ({ { 50.0, 0.5 }, { 55.0, 0.5 } }, static_cast<int> (sampleRate * 4));
    settings.method = SpectrogramMethod::stft;
    auto columns = columnsOf (settings, signal);
    const auto plain = dipDb (averageDb (columns, columns.size() / 2), *gridFor (settings), 50.0, 55.0);
    settings.method = SpectrogramMethod::reassigned;
    columns = columnsOf (settings, signal);
    const auto reassigned = dipDb (averageDb (columns, columns.size() / 2), *gridFor (settings), 50.0, 55.0);
    CAPTURE (plain, reassigned);
    CHECK (plain < 6.0);
    CHECK (reassigned > 40.0);
}

TEST_CASE ("the Spectrogram's measurements for the design doc", "[spectrogram][measure]")
{
    // Prints the dips between 50 Hz and 55 Hz for each method, window size and clean-up, and the cost per second of
    // signal (docs/design/spectrogram.md, S6).
    const auto signal = tones ({ { 50.0, 0.5 }, { 55.0, 0.5 } }, static_cast<int> (sampleRate * 4));
    std::printf ("\nSpectrogram: 50 Hz + 55 Hz, dip between the peaks in dB (time-averaged)\n");
    std::printf ("%-6s %-16s %8s %8s %8s\n", "order", "method", "off", "l+h", "lines");

    for (const auto order : { 12, 13, 14, 15 })
        for (const auto method :
             { SpectrogramMethod::stft, SpectrogramMethod::reassigned, SpectrogramMethod::synchrosqueezed })
        {
            std::array<double, 3> dips {};

            for (const auto cleanup :
                 { SpectrogramCleanup::off, SpectrogramCleanup::linesAndHits, SpectrogramCleanup::lines })
            {
                SpectrogramSettings settings;
                settings.sampleRate = sampleRate;
                settings.fftOrder = order;
                settings.multiResolution = false;
                settings.method = method;
                settings.cleanup = cleanup;
                const auto columns = columnsOf (settings, signal);
                dips[static_cast<size_t> (cleanup)] =
                    dipDb (averageDb (columns, columns.size() / 2), *gridFor (settings), 50.0, 55.0);
            }

            static constexpr std::array<const char*, 3> names { "stft", "reassigned", "synchrosqueezed" };
            std::printf ("%-6d %-16s %8.1f %8.1f %8.1f\n", 1 << order, names[static_cast<size_t> (method)], dips[0],
                         dips[1], dips[2]);
        }

    // One frame's analysis alone (three FFTs and the ratios), per window size.
    for (const auto order : { 12, 14, 15 })
    {
        ReassignmentFrame frame (order);
        std::vector<float> samples (static_cast<size_t> (frame.size()), 0.1f);
        const auto start = juce::Time::getHighResolutionTicks();

        for (int i = 0; i < 200; ++i)
            frame.analyse (samples, sampleRate);

        const auto seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start);
        std::printf ("analyse: N=%d %.1f us per frame\n", 1 << order, seconds / 200.0 * 1.0e6);
    }

    // Cost: seconds of analysis per second of signal, at the default settings and the dearest.
    std::mt19937 random (7);
    std::uniform_real_distribution<float> uniform (-0.5f, 0.5f);
    std::vector<float> noise (static_cast<size_t> (sampleRate * 4));

    for (auto& x : noise)
        x = uniform (random);

    for (const auto& [order, speed, multi] : { std::tuple { 14, 80.0, true }, std::tuple { 14, 200.0, true },
                                               std::tuple { 15, 200.0, true }, std::tuple { 12, 80.0, false } })
    {
        SpectrogramSettings settings;
        settings.sampleRate = sampleRate;
        settings.fftOrder = order;
        settings.columnsPerSecond = speed;
        settings.multiResolution = multi;
        const auto start = juce::Time::getHighResolutionTicks();
        static_cast<void> (columnsOf (settings, noise));
        const auto seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start);
        std::printf (
            "cost: N=%d, %.0f columns/s, multi-resolution %s: %.1f ms per second of noise (%.2f %% of a core)\n",
            1 << order, speed, multi ? "on" : "off", seconds / 4.0 * 1000.0, seconds / 4.0 * 100.0);
    }
}

TEST_CASE ("the Spectrogram's columns keep time with the signal", "[spectrogram][dsp]")
{
    // Ten seconds at 100 columns per second make about 1000 columns, less the latency, whatever the window.
    for (const auto method :
         { SpectrogramMethod::stft, SpectrogramMethod::reassigned, SpectrogramMethod::synchrosqueezed })
    {
        SpectrogramSettings settings;
        settings.sampleRate = sampleRate;
        settings.columnsPerSecond = 100.0;
        settings.method = method;
        Spectrogram spectrogram;
        spectrogram.configure (settings);
        std::vector<float> columns;
        int count = 0;
        const std::vector<float> piece (1600, 0.1f);

        for (int i = 0; i < 300; ++i)
        {
            spectrogram.push (piece);
            count += spectrogram.takeColumns (columns);
        }

        const auto expected = (300.0 * 1600.0 / sampleRate - spectrogram.latencySeconds()) * 100.0;
        // Give or take the frames' granularity: half a hop of the long window (2048 samples) either way.
        CHECK_THAT (count, WithinAbs (expected, 1024.0 / 480.0 + 0.5));
        CHECK (columns.size() == static_cast<size_t> (count * settings.rows));
    }
}

TEST_CASE ("the Spectrogram analyses at most half a second per push", "[spectrogram][dsp]")
{
    SpectrogramSettings settings;
    settings.sampleRate = sampleRate;
    settings.columnsPerSecond = 100.0;
    settings.method = SpectrogramMethod::stft;
    Spectrogram spectrogram;
    spectrogram.configure (settings);
    const std::vector<float> tenSeconds (static_cast<size_t> (sampleRate * 10), 0.1f);
    spectrogram.push (tenSeconds);
    std::vector<float> columns;
    CHECK (spectrogram.takeColumns (columns) <= static_cast<int> (Spectrogram::maxBacklogSeconds * 100.0) + 1);
}

namespace
{
// A panel frame's samples (samplesToBase64()).
[[nodiscard]] std::vector<float> samplesOf (const juce::var& text)
{
    juce::MemoryOutputStream block;
    REQUIRE (juce::Base64::convertFromBase64 (block, text.toString()));
    std::vector<float> samples (block.getDataSize() / sizeof (float));
    if (! samples.empty()) // memcpy takes no null pointer, even for nothing
        std::memcpy (samples.data(), block.getData(), samples.size() * sizeof (float));

    return samples;
}
} // namespace

TEST_CASE ("the Spectrogram node passes its input through and gives its panel columns", "[spectrogram]")
{
    EffectRunner runner (nodetype::spectrogram, {});
    REQUIRE (runner.node->descriptor().category == NodeCategory::utility);
    const auto input = tones ({ { 440.0, 0.5 } }, 4096);
    CHECK (runner.run (input) == input);

    // Nothing to show until the panel watches it (its tap runs).
    CHECK (runner.node->panelMeters().isVoid());

    runner.set ({ { "fftSize", 2.0f }, { "speed", 100.0f } });
    runner.node->setTapEnabled (true);
    auto* tap = runner.node->activeTap();
    REQUIRE (tap != nullptr);
    static_cast<void> (runner.node->panelMeters()); // the first frame starts the picture

    auto signal = tones ({ { 1000.0, 1.0 } }, static_cast<int> (sampleRate / 2));
    int count = 0;
    std::vector<juce::uint8> bytes;

    for (size_t offset = 0; offset < signal.size(); offset += 1600)
    {
        const auto n = static_cast<int> (std::min<size_t> (1600, signal.size() - offset));
        tap->push (AudioOutput { signal.data() + offset, signal.data() + offset }, n);
        const auto meters = runner.node->panelMeters();
        REQUIRE (meters["view"].toString() == "spectrogram");
        CHECK (static_cast<int> (meters["rows"]) == 512);
        // Standard base64, as the panel's atob() reads it.
        juce::MemoryOutputStream block;
        REQUIRE (juce::Base64::convertFromBase64 (block, meters["columns"].toString()));
        CHECK (block.getDataSize() == static_cast<size_t> (static_cast<int> (meters["count"]) * 512));
        count += static_cast<int> (meters["count"]);
        bytes.insert (bytes.end(), static_cast<const juce::uint8*> (block.getData()),
                      static_cast<const juce::uint8*> (block.getData()) + block.getDataSize());
    }

    CHECK (count > 20);
    // The last column's loudest row is 1 kHz, near 0 dB.
    const auto last = bytes.end() - 512;
    const auto loudest = std::max_element (last, bytes.end());
    const auto grid = gridFor ({ .sampleRate = sampleRate, .fftOrder = 12 });
    CHECK (std::abs (static_cast<double> (loudest - last) - grid->rowOf (1000.0)) <= 1.0);
    CHECK (*loudest > 220);

    // Speeds past the finest columns only stretch the picture (S11).
    runner.set ({ { "view", 0.0f }, { "speed", 20000.0f } });
    CHECK_THAT (static_cast<double> (runner.node->panelMeters()["rate"]), WithinAbs (1000.0, 1e-6));

    // The waveform view runs no analysis; the mid's samples come with either view, every one as it is.
    runner.set ({ { "view", 1.0f } });
    static_cast<void> (runner.node->panelMeters());
    std::vector<float> silent (signal.size(), 0.0f);
    tap->push (AudioOutput { signal.data(), silent.data() }, 4800);
    const auto meters = runner.node->panelMeters();
    REQUIRE (meters["view"].toString() == "waveform");
    CHECK (meters["columns"].isVoid());
    CHECK_THAT (static_cast<double> (meters["sampleRate"]), WithinAbs (sampleRate, 1e-6));
    const auto samples = samplesOf (meters["samples"]);
    REQUIRE (samples.size() == 4800);
    for (size_t i = 0; i < samples.size(); i += 97)
        CHECK_THAT (samples[i], WithinAbs (signal[i] * 0.5f, 1e-6));
}

TEST_CASE ("the Oscilloscope node passes its input through and gives its panel every sample", "[oscilloscope]")
{
    EffectRunner runner (nodetype::oscilloscope, {});
    REQUIRE (runner.node->descriptor().category == NodeCategory::utility);
    const auto input = tones ({ { 440.0, 0.5 } }, 4096);
    CHECK (runner.run (input) == input);
    CHECK (runner.node->panelMeters().isVoid());

    runner.node->setTapEnabled (true);
    auto* tap = runner.node->activeTap();
    REQUIRE (tap != nullptr);
    CHECK (static_cast<bool> (runner.node->panelMeters()["stale"]));

    auto left = input;
    std::vector<float> right (input.size(), 0.25f);
    tap->push (AudioOutput { left.data(), right.data() }, static_cast<int> (left.size()));
    const auto meters = runner.node->panelMeters();
    CHECK_FALSE (static_cast<bool> (meters["stale"]));
    CHECK (samplesOf (meters["left"]) == left);
    CHECK (samplesOf (meters["right"]) == right);
    CHECK (samplesOf (runner.node->panelMeters()["left"]).empty());
    CHECK (nodetype::allowedInVoiceGraph (nodetype::oscilloscope));
}

TEST_CASE ("the Spectrogram node never allocates while processing", "[spectrogram][realtime]")
{
    if constexpr (! allocationGuardEnabled)
        SKIP ("Allocation guard is compiled out in this configuration");

    EffectRunner runner (nodetype::spectrogram, {});
    std::vector<float> left (blockSize, 0.25f);
    std::vector<float> right (blockSize, 0.25f);
    const std::array<AudioInput, 1> inputs { AudioInput { left.data(), right.data() } };
    std::vector<float> outLeft (blockSize);
    std::vector<float> outRight (blockSize);
    const std::array<AudioOutput, 1> outputs { AudioOutput { outLeft.data(), outRight.data() } };
    ProcessContext context;
    context.numSamples = blockSize;
    context.audioInputs = inputs;
    context.audioOutputs = outputs;
    const auto before = allocationViolationCount();
    {
        const ScopedNoAllocation guard;
        runner.node->process (context);
    }
    CHECK (allocationViolationCount() == before);
}
