#include "TestUtils.h"
#include "dawg/AudioSource.h"
#include "dawg/Model.h"
#include "dawg/NodeRegistry.h"
#include "dawg/VarUtils.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <juce_dsp/juce_dsp.h>

#include <cmath>
#include <numbers>

using namespace dawg;
using namespace dawg::wavetable;
using Catch::Matchers::WithinAbs;

// Drawn and table waveforms (docs/design/voice-instrument-roadmap.md, A7).

namespace
{
constexpr double twoPi = 2.0 * std::numbers::pi;

// One cycle of a sum of sines, harmonic n at amplitude amplitude(n).
template <typename Amplitude>
[[nodiscard]] std::vector<float> cycle (int harmonics, Amplitude amplitude, int length = frameLength)
{
    std::vector<float> result (static_cast<size_t> (length));

    for (int i = 0; i < length; ++i)
        for (int n = 1; n <= harmonics; ++n)
            result[static_cast<size_t> (i)] += static_cast<float> (
                amplitude (n) * std::sin (twoPi * n * static_cast<double> (i) / static_cast<double> (length)));

    return result;
}

// The magnitude of each harmonic of a stored cycle.
[[nodiscard]] std::vector<double> harmonicsOf (const float* samples)
{
    const juce::dsp::FFT fft (11);
    std::vector<float> data (2 * frameLength);
    std::copy_n (samples, frameLength, data.begin());
    fft.performFrequencyOnlyForwardTransform (data.data(), true);
    std::vector<double> result (frameLength / 2);

    for (size_t k = 0; k < result.size(); ++k)
        result[k] = static_cast<double> (data[k]) * 2.0 / frameLength;

    return result;
}

// A WAV file with an optional 'clm ' chunk before its samples.
[[nodiscard]] juce::File wavWithChunk (const juce::String& name, const juce::String& clm)
{
    juce::MemoryOutputStream body;
    body.write ("WAVE", 4);
    body.write ("fmt ", 4);
    body.writeInt (16);
    body.writeShort (1);   // PCM
    body.writeShort (1);   // mono
    body.writeInt (48000); // rate
    body.writeInt (96000); // bytes a second
    body.writeShort (2);   // block align
    body.writeShort (16);  // bits

    if (clm.isNotEmpty())
    {
        body.write ("clm ", 4);
        const auto text = clm.toStdString();
        body.writeInt (static_cast<int> (text.size()));
        body.write (text.data(), text.size());

        if (text.size() % 2 != 0)
            body.writeByte (0);
    }

    body.write ("data", 4);
    body.writeInt (4);
    body.writeInt (0);

    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    juce::FileOutputStream out (file);
    out.setPosition (0);
    out.truncate();
    out.write ("RIFF", 4);
    out.writeInt (static_cast<int> (body.getDataSize()));
    out.write (body.getData(), body.getDataSize());
    return file;
}
} // namespace

TEST_CASE ("a built table keeps a sine at every level", "[wavetable]")
{
    const auto sine = cycle (1, [] (int) { return 1.0; });
    const auto table = build (sine, false);
    REQUIRE (table->frames == 1);

    for (int level = 0; level < levelCount; ++level)
    {
        const auto* stored = table->cycle (0, level);
        auto error = 0.0f;

        for (size_t i = 0; i < sine.size(); ++i)
            error = std::max (error, std::abs (stored[i] - sine[i]));

        INFO ("level " << level);
        CHECK (error < 1.0e-4f);
        CHECK_THAT (stored[frameLength], WithinAbs (stored[0], 1.0e-6)); // the guard sample
    }
}

TEST_CASE ("each level keeps only its harmonics, without DC", "[wavetable]")
{
    // A saw with every harmonic up to 1000, offset by 0.5.
    auto saw = cycle (1000, [] (int n) { return 1.0 / n; });

    for (auto& sample : saw)
        sample += 0.5f;

    const auto table = build (saw, false);

    for (int level = 0; level < levelCount; ++level)
    {
        const auto kept = topHarmonics >> level;
        const auto magnitudes = harmonicsOf (table->cycle (0, level));
        INFO ("level " << level);
        CHECK (magnitudes[0] < 1.0e-4);
        CHECK_THAT (magnitudes[static_cast<size_t> (kept)], WithinAbs (1.0 / kept, 1.0e-4));

        auto above = 0.0;

        for (size_t k = static_cast<size_t> (kept) + 1; k < magnitudes.size(); ++k)
            above = std::max (above, magnitudes[k]);

        CHECK (above < 1.0e-4);
    }
}

TEST_CASE ("the level keeps every harmonic from folding below 18 kHz", "[wavetable]")
{
    for (const auto rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (auto frequency = 20.0; frequency < 12000.0; frequency *= 1.13)
        {
            const auto step = frequency / rate;
            const auto level = levelFor (step, rate);
            const auto top = static_cast<double> (topHarmonics >> level) * frequency;
            INFO (rate << " Hz, " << frequency << " Hz: level " << level);

            // Folded back, the top harmonic lands above 18 kHz (or stays below Nyquist).
            if (level < levelCount - 1)
                CHECK ((top <= rate / 2.0 || rate - top >= 18000.0 - 1.0e-6));

            // And the level above it would not: no harmonic is dropped that could have stayed.
            if (level > 0)
            {
                const auto brighter = 2.0 * top;
                CHECK ((brighter > rate / 2.0 && rate - brighter < 18000.0));
            }
        }
    }
}

TEST_CASE ("reading a table interpolates between frames and samples", "[wavetable]")
{
    // A sine and its inverse: halfway, they cancel.
    auto cycles = cycle (1, [] (int) { return 1.0; });
    const auto first = cycles;

    for (const auto sample : first)
        cycles.push_back (-sample);

    const auto table = build (cycles, false);
    REQUIRE (table->frames == 2);

    for (const auto phase : { 0.1, 0.25, 0.6, 0.99999 })
    {
        const auto expected = std::sin (twoPi * phase);
        CHECK_THAT (read (*table, 0, 0.0, phase), WithinAbs (expected, 1.0e-3));
        CHECK_THAT (read (*table, 0, 1.0, phase), WithinAbs (-expected, 1.0e-3));
        CHECK_THAT (read (*table, 0, 0.5, phase), WithinAbs (0.0, 1.0e-6));
    }
}

TEST_CASE ("built-in tables and drawn cycles become cycles", "[wavetable]")
{
    for (int builtin = 0; std::cmp_less (builtin, builtinNames.size()); ++builtin)
    {
        Recipe recipe;
        recipe.kind = Kind::builtin;
        recipe.builtin = builtin;
        const auto cycles = cyclesOf (recipe);
        CHECK (cycles.size() == 64 * static_cast<size_t> (frameLength));

        const auto table = build (cycles, true);
        CHECK (table->frames == 64);
    }

    // No curve is the LFO's sine.
    Recipe drawn;
    const auto sine = cyclesOf (drawn);
    REQUIRE (sine.size() == static_cast<size_t> (frameLength));
    CHECK_THAT (sine[frameLength / 4], WithinAbs (1.0, 1.0e-3));
    CHECK_THAT (sine[frameLength * 3 / 4], WithinAbs (-1.0, 1.0e-3));

    // A drawn ramp from -1 to 1.
    drawn.curve = { { 0, -1.0 }, { modulationShapeTicks, 1.0 } };
    const auto ramp = cyclesOf (drawn);
    CHECK_THAT (ramp[0], WithinAbs (-1.0, 1.0e-6));
    CHECK_THAT (ramp[frameLength / 2], WithinAbs (0.0, 1.0e-6));
}

TEST_CASE ("an audio file is cut into frames of its frame length", "[wavetable]")
{
    // Three frames of 1024 samples: a sine at 1, 2 and 3 cycles a frame, and half a frame left over.
    constexpr int length = 1024;
    juce::AudioBuffer<float> buffer (2, 3 * length + length / 2);
    buffer.clear();

    for (int f = 0; f < 3; ++f)
    {
        const auto frame = cycle (f + 1, [f] (int n) { return n == f + 1 ? 0.5 : 0.0; }, length);

        for (int i = 0; i < length; ++i)
        {
            buffer.setSample (0, f * length + i, frame[static_cast<size_t> (i)]);
            buffer.setSample (1, f * length + i, frame[static_cast<size_t> (i)]);
        }
    }

    Recipe recipe;
    recipe.kind = Kind::file;
    recipe.source = AudioSource::fromBuffer (std::move (buffer), 48000.0);
    recipe.fileFrameLength = length;
    const auto cycles = cyclesOf (recipe);
    REQUIRE (cycles.size() == 3 * static_cast<size_t> (frameLength));

    // Resampled to 2048 samples a frame and normalised: each frame its own harmonic, at full scale.
    const auto table = build (cycles, true);
    REQUIRE (table->frames == 3);

    for (int f = 0; f < 3; ++f)
    {
        const auto magnitudes = harmonicsOf (table->cycle (f, 0));
        INFO ("frame " << f);
        CHECK_THAT (magnitudes[static_cast<size_t> (f + 1)], WithinAbs (1.0, 1.0e-3));
    }

    // A missing file is one silent frame.
    recipe.source = nullptr;
    const auto silent = cyclesOf (recipe);
    CHECK (silent.size() == static_cast<size_t> (frameLength));
    CHECK (std::ranges::all_of (silent, [] (float x) { return x == 0.0f; }));
}

TEST_CASE ("a wavetable file's clm chunk names its frame length", "[wavetable]")
{
    const auto named = wavWithChunk ("dawg-wavetable-clm.wav", "<!>1024 10000000 wavetable (www.xferrecords.com)");
    CHECK (frameLengthIn (named) == 1024);

    const auto plain = wavWithChunk ("dawg-wavetable-plain.wav", {});
    CHECK_FALSE (frameLengthIn (plain).has_value());

    const auto odd = wavWithChunk ("dawg-wavetable-odd.wav", "<!>1000");
    CHECK_FALSE (frameLengthIn (odd).has_value());

    named.deleteFile();
    plain.deleteFile();
    odd.deleteFile();
}

TEST_CASE ("nodes asking for the same recipe share one table", "[wavetable]")
{
    const auto a = std::make_shared<Inbox>();
    const auto b = std::make_shared<Inbox>();
    Recipe recipe;
    recipe.kind = Kind::builtin;
    recipe.builtin = 2;

    Builder::shared().request (a, recipe);
    Builder::shared().request (b, recipe);
    Builder::shared().waitIdle();

    const auto* first = a->exchange.acquire();
    REQUIRE (first != nullptr);
    CHECK (b->exchange.acquire() == first);
    CHECK_FALSE (a->pending());

    // A different recipe builds a new one.
    recipe.builtin = 3;
    Builder::shared().request (a, recipe);
    Builder::shared().waitIdle();
    CHECK (a->exchange.acquire() != first);
}

TEST_CASE ("an oscillator keeps a drawn cycle and a wavetable file", "[wavetable][commands]")
{
    auto project = dawg::test::apply ({}, "addTrack", {});
    const auto trackId = project.tracks[0]->id;
    project = dawg::test::apply (project, "addNode", { { "trackId", trackId }, { "type", nodetype::oscillator } });
    const auto nodeId = project.tracks[0]->graph.nodes.back().id;
    const auto node = [&project, nodeId]() -> const GraphNode&
    {
        const auto& graph = project.tracks[0]->graph;
        return graph.nodes[static_cast<size_t> (graph.indexOfNode (nodeId))];
    };

    // A cycle ends where it starts, as an LFO's does.
    juce::Array<juce::var> points;
    points.add (juce::Array<juce::var> { 120, 0.5 });
    points.add (juce::Array<juce::var> { 600, -0.5 });
    project = dawg::test::apply (project, "setModulationShape",
                                 { { "trackId", trackId }, { "nodeId", nodeId }, { "points", points } });
    REQUIRE (node().modulationShape.size() == 4);
    CHECK (node().modulationShape.front().time == 0);
    CHECK (node().modulationShape.back().time == modulationShapeTicks);
    CHECK (juce::exactlyEqual (node().modulationShape.back().value, 0.5));

    const auto file = makeObject ({ { "path", "Audio/table.wav" },
                                    { "name", "table" },
                                    { "sampleRate", 48000.0 },
                                    { "channels", 1 },
                                    { "frames", 2048 * 16 } });
    project =
        dawg::test::apply (project, "setNodeFile", { { "trackId", trackId }, { "nodeId", nodeId }, { "file", file } });
    REQUIRE (project.audioFiles.size() == 1);
    CHECK (node().fileId == project.audioFiles[0].id);
}
