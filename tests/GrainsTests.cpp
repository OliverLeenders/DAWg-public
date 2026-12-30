#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/AudioSource.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/GrainMaterial.h"
#include "dawg/Model.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// Grains (docs/design/grains.md): a recording played as a cloud of short pieces.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double rate = 48000.0;
constexpr double twoPi = juce::MathConstants<double>::twoPi;
using Settings = std::map<juce::String, double>;
using Audio = std::array<std::vector<float>, 2>;

// A mono file of what `value` gives at each second.
[[nodiscard]] std::shared_ptr<const AudioSource> fileOf (double seconds, const std::function<double (double)>& value,
                                                         double fileRate = rate)
{
    juce::AudioBuffer<float> audio (1, static_cast<int> (seconds * fileRate));

    for (int i = 0; i < audio.getNumSamples(); ++i)
        audio.setSample (0, i, static_cast<float> (value (static_cast<double> (i) / fileRate)));

    return AudioSource::fromBuffer (std::move (audio), fileRate);
}

[[nodiscard]] std::shared_ptr<const AudioSource> sineFile (double frequency, double fileRate = rate)
{
    return fileOf (4.0, [frequency] (double t) { return 0.5 * std::sin (twoPi * frequency * t); }, fileRate);
}

// One Hz value for each second of the file: 300, 500, 700 and 900.
[[nodiscard]] std::shared_ptr<const AudioSource> stairsFile()
{
    return fileOf (4.0, [] (double t) { return 0.5 * std::sin (twoPi * (300.0 + 200.0 * std::floor (t)) * t); });
}

struct Cloud
{
    // Without a file, the built-in sound.
    explicit Cloud (const Settings& settings, std::optional<std::shared_ptr<const AudioSource>> file = {})
        : node (NodeRegistry::builtin().create (nodetype::grains))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ rate, 480000 });

        for (const auto& [id, value] : settings)
            set (id, value);

        GraphNode model;
        model.type = nodetype::grains;
        model.fileId = file.has_value() ? 7 : 0;
        node->configure (model);

        if (file.has_value())
            node->setAudioFile (*file);

        waitForGrainBuilds();
        restart();
    }

    // A new note.
    void restart() const { (*node).reset(); }

    [[nodiscard]] size_t indexOf (const juce::String& id) const
    {
        const auto index = node->descriptor().indexOfParam (id.toRawUTF8());
        REQUIRE (index >= 0);
        return static_cast<size_t> (index);
    }

    void set (const juce::String& id, double value) const
    {
        node->params().set (indexOf (id), static_cast<float> (value));
    }

    [[nodiscard]] Audio run (double seconds, int block = 512, std::span<const ModulatedParam> modulated = {}) const
    {
        const auto length = static_cast<int> (seconds * rate);
        Audio out { std::vector<float> (static_cast<size_t> (length)),
                    std::vector<float> (static_cast<size_t> (length)) };

        for (int from = 0; from < length; from += block)
        {
            std::array<AudioOutput, 1> outs { AudioOutput { out[0].data() + from, out[1].data() + from } };
            ProcessContext context;
            context.numSamples = std::min (block, length - from);
            context.audioOutputs = outs;
            context.modulatedParams = modulated;
            node->process (context);
        }

        return out;
    }

    std::unique_ptr<Node> node;
};

[[nodiscard]] double rmsOf (const std::vector<float>& x, size_t from = 0)
{
    auto sum = 0.0;

    for (auto n = from; n < x.size(); ++n)
        sum += static_cast<double> (x[n]) * static_cast<double> (x[n]);

    return std::sqrt (sum / static_cast<double> (x.size() - from));
}

[[nodiscard]] double decibels (double gain)
{
    return 20.0 * std::log10 (std::max (gain, 1.0e-12));
}

// How much of a stretch's power lies within `reach` Hz of a frequency, 0 to 1: grains blur a sine into a hump.
[[nodiscard]] double shareAround (const std::vector<float>& x, double frequency, double reach, size_t from = 0)
{
    const auto length = std::min<size_t> (x.size() - from, 48000);
    const auto bin = rate / static_cast<double> (length);
    auto power = 0.0;
    auto total = 0.0;

    for (size_t n = 0; n < length; ++n)
        total += static_cast<double> (x[from + n]) * static_cast<double> (x[from + n]);

    for (auto f = frequency - reach; f <= frequency + reach; f += bin)
    {
        // A sum at one frequency, by Goertzel's recursion.
        const auto k = 2.0 * std::cos (twoPi * f / rate);
        auto a = 0.0;
        auto b = 0.0;

        for (size_t n = 0; n < length; ++n)
            b = std::exchange (a, static_cast<double> (x[from + n]) + k * a - b);

        power += a * a + b * b - k * a * b;
    }

    return 2.0 * power / (total * static_cast<double> (length));
}

// One grain after another, plain: no jitter, no scatter, in the middle.
[[nodiscard]] Settings plain (const Settings& more = {})
{
    Settings settings { { "jitter", 0.0 }, { "spray", 0.0 }, { "spread", 0.0 }, { "speed", 0.0 } };

    for (const auto& [id, value] : more)
        settings[id] = value;

    return settings;
}
} // namespace

TEST_CASE ("Grains is a source for voice and track graphs that takes a file", "[grains]")
{
    const auto* descriptor = NodeRegistry::builtin().find (nodetype::grains);
    REQUIRE (descriptor != nullptr);
    CHECK (nodetype::allowedInVoiceGraph (nodetype::grains));
    CHECK (nodetype::usesAudioFile (nodetype::grains));

    for (const auto& port : descriptor->inputs)
        CHECK (port.type == PortType::modulation);

    for (const auto* id : { "position", "speed", "size", "density", "spray", "pitch", "pitchSpray", "spread", "level" })
        CHECK (descriptor->params[static_cast<size_t> (descriptor->indexOfParam (id))].acceptsModulation());

    CHECK_FALSE (descriptor->params[static_cast<size_t> (descriptor->indexOfParam ("sound"))].acceptsModulation());
}

TEST_CASE ("Grains plays a file at its root's pitch and moves it with the note", "[grains][dsp]")
{
    const auto fileRate = GENERATE (48000.0, 44100.0, 96000.0);
    const auto semitones = GENERATE (-12.0, 0.0, 7.0, 24.0);
    CAPTURE (fileRate, semitones);

    // The file holds A4, so at a Root of 69 the pitch that plays A4 is 69 - 60.
    const Cloud cloud ({ { "root", 69.0 }, { "pitch", 9.0 + semitones }, { "size", 200.0 } },
                       sineFile (440.0, fileRate));
    const auto out = cloud.run (1.2);
    CHECK (shareAround (out[0], 440.0 * std::exp2 (semitones / 12.0), 25.0, 9600) > 0.95);
}

TEST_CASE ("Grains stands still at Speed 0, and its speed leaves the pitch alone", "[grains][dsp]")
{
    // Position 60 % of four seconds is 2.4 s in, where the file holds 700 Hz.
    const Cloud still (plain ({ { "position", 60.0 }, { "size", 100.0 }, { "spray", 50.0 } }), stairsFile());
    CHECK (shareAround (still.run (3.0)[0], 700.0, 40.0, 96000) > 0.95);

    // At half speed, after 2 to 3 seconds it is 1 to 1.5 s in: 500 Hz.
    const Cloud slow (plain ({ { "speed", 50.0 }, { "size", 100.0 } }), stairsFile());
    CHECK (shareAround (slow.run (3.0)[0], 500.0, 40.0, 100000) > 0.95);

    // Backwards from the end, it is in the last second, then in the third.
    const Cloud back (plain ({ { "speed", -100.0 }, { "size", 100.0 } }), stairsFile());
    const auto out = back.run (2.0);
    CHECK (shareAround (std::vector<float> (out[0].begin() + 9600, out[0].begin() + 38400), 900.0, 40.0) > 0.9);
    CHECK (shareAround (std::vector<float> (out[0].begin() + 57600, out[0].begin() + 86400), 700.0, 40.0) > 0.9);
}

TEST_CASE ("Density is how many grains sound at once, and grains at one place add up to the recording's level",
           "[grains][dsp]")
{
    const auto ones = fileOf (4.0, [] (double) { return 0.5; });

    // Smooth windows that overlap by half add up to a constant.
    const Cloud two (plain ({ { "position", 30.0 }, { "density", 2.0 }, { "size", 100.0 } }), ones);
    const auto steady = two.run (1.0);

    for (size_t n = 4800; n < steady[0].size(); ++n)
        REQUIRE_THAT (steady[0][n], WithinAbs (0.5, 0.002));

    // One at a time falls to nothing between them, ten times a second.
    const Cloud one (plain ({ { "position", 30.0 }, { "density", 1.0 }, { "size", 100.0 } }), ones);
    const auto beats = one.run (1.0);

    for (size_t n = 0; n < beats[0].size(); n += 4800)
    {
        CHECK_THAT (beats[0][n], WithinAbs (0.0, 0.001));
        CHECK (beats[0][n + 2400] > 0.49f);
    }
}

TEST_CASE ("Grains is about as loud however many grains there are", "[grains][dsp]")
{
    const auto spray = GENERATE (20.0, 1000.0);
    const auto speed = GENERATE (0.0, 100.0);
    CAPTURE (spray, speed);
    auto lowest = 100.0;
    auto highest = -100.0;

    for (const auto density : { 2.0, 6.0, 16.0, 32.0 })
    {
        const Cloud cloud ({ { "density", density }, { "spray", spray }, { "speed", speed }, { "position", 40.0 } });
        const auto out = cloud.run (4.0);
        const auto level = decibels (std::hypot (rmsOf (out[0], 24000), rmsOf (out[1], 24000)) / std::sqrt (2.0));
        lowest = std::min (lowest, level);
        highest = std::max (highest, level);
    }

    CAPTURE (lowest, highest);
    CHECK (highest - lowest < 3.0);
    // The recording is at -18 dB as a whole; a place in it can be a little quieter.
    CHECK_THAT (0.5 * (lowest + highest), WithinAbs (-19.0, 3.0));
}

TEST_CASE ("Grains that play far above the recording don't fold back", "[grains][dsp]")
{
    // Two octaves up, 9 kHz is 36 kHz: nothing that can be heard.
    const Cloud high ({ { "pitch", 24.0 } }, sineFile (9000.0));
    CHECK (decibels (rmsOf (high.run (1.0)[0], 9600)) < -60.0);

    const Cloud fine ({ { "pitch", 24.0 } }, sineFile (2000.0));
    CHECK (decibels (rmsOf (fine.run (1.0)[0], 9600)) > -16.0);
}

TEST_CASE ("Reverse plays grains backwards", "[grains][dsp]")
{
    // A recording that rises, so a flat grain's top rises or falls.
    const auto rising = fileOf (4.0, [] (double t) { return t / 4.0; });
    const Settings settings { { "position", 40.0 }, { "size", 1000.0 }, { "density", 0.5 }, { "shape", 1.0 } };

    for (const auto reverse : { 0.0, 100.0 })
    {
        auto one = plain (settings);
        one["reverse"] = reverse;
        const auto out = Cloud (one, rising).run (1.0);
        const auto early = out[0][9600];
        const auto late = out[0][38400];
        CHECK_THAT (std::abs (late - early), WithinAbs (0.15, 0.005));
        CHECK ((late > early) == (reverse < 50.0));
    }
}

TEST_CASE ("Pitch spray scatters the grains, on octaves or fifths if asked", "[grains][dsp]")
{
    const auto file = sineFile (440.0);
    const Settings wide {
        { "root", 69.0 }, { "pitch", 9.0 }, { "size", 200.0 }, { "pitchSpray", 12.0 }, { "density", 8.0 }
    };
    const auto sharesOf = [&] (double steps)
    {
        auto settings = wide;
        settings["pitchSteps"] = steps;
        const auto out = Cloud (settings, file).run (4.0);
        // Four one-second stretches together.
        std::array<double, 4> shares {};

        for (size_t from = 0; from + 48000 <= out[0].size(); from += 48000)
            for (size_t i = 0; i < shares.size(); ++i)
                shares[i] += 0.25 * shareAround (out[0], std::array { 220.0, 440.0, 659.3, 880.0 }[i], 14.0, from);

        return shares;
    };

    const auto octaves = sharesOf (3.0);
    CHECK (octaves[0] + octaves[1] + octaves[3] > 0.9);
    CHECK (octaves[0] > 0.05);
    CHECK (octaves[3] > 0.05);
    CHECK (octaves[2] < 0.03);

    const auto fifths = sharesOf (2.0);
    CHECK (fifths[2] > 0.05);

    const auto anywhere = sharesOf (0.0);
    CHECK (anywhere[0] + anywhere[1] + anywhere[2] + anywhere[3] < 0.5);
}

TEST_CASE ("Spread places grains between the sides", "[grains][dsp]")
{
    const Cloud middle ({ { "spread", 0.0 } }, sineFile (440.0));
    const auto same = middle.run (0.5);
    CHECK (same[0] == same[1]);

    const Cloud wide ({ { "spread", 100.0 } }, sineFile (440.0));
    const auto apart = wide.run (0.5);
    CHECK (apart[0] != apart[1]);
}

TEST_CASE ("A note's cloud is the same on every play, unless it's new per play", "[grains][dsp]")
{
    const auto file = stairsFile();
    const Settings scattered { { "spray", 500.0 }, { "jitter", 100.0 }, { "pitchSpray", 5.0 }, { "reverse", 50.0 } };
    const Cloud cloud (scattered, file);
    const auto first = cloud.run (0.5);
    cloud.restart();
    CHECK (cloud.run (0.5) == first);

    cloud.set ("seed", 5.0);
    cloud.restart();
    CHECK (cloud.run (0.5) != first);

    cloud.set ("seed", 0.0);
    cloud.set ("newPerPlay", 1.0);
    cloud.restart();
    CHECK (cloud.run (0.5) != first);
}

TEST_CASE ("Free lets the Position go on where the last note left it", "[grains][dsp]")
{
    const Cloud cloud (plain ({ { "speed", 100.0 }, { "size", 100.0 }, { "free", 1.0 } }), stairsFile());
    std::ignore = cloud.run (2.0);
    cloud.restart();
    CHECK (shareAround (cloud.run (0.6)[0], 700.0, 40.0, 4800) > 0.9);

    cloud.set ("free", 0.0);
    cloud.restart();
    CHECK (shareAround (cloud.run (0.6)[0], 300.0, 40.0, 4800) > 0.9);
}

TEST_CASE ("Grains sounds the same in blocks of any size", "[grains][dsp]")
{
    const Settings settings { { "spray", 200.0 }, { "pitch", 5.0 }, { "pitchSpray", 3.0 }, { "density", 12.0 } };
    const auto whole = Cloud (settings, stairsFile()).run (0.5, 24000);

    for (const auto block : { 1, 37, 256 })
    {
        CAPTURE (block);
        const auto parts = Cloud (settings, stairsFile()).run (0.5, block);
        auto largest = 0.0f;

        for (size_t n = 0; n < whole[0].size(); ++n)
            largest = std::max (largest, std::abs (whole[0][n] - parts[0][n]));

        CHECK (largest < 1.0e-3f);
    }
}

TEST_CASE ("Grains follows a modulated Position and Pitch", "[grains][dsp]")
{
    const Cloud cloud (plain ({ { "size", 50.0 }, { "root", 60.0 } }), stairsFile());
    std::vector<float> places (24000, 85.0f);  // 3.4 s in: 900 Hz
    std::vector<float> pitches (24000, 12.0f); // an octave up
    const std::array modulated { ModulatedParam { cloud.indexOf ("position"), places.data() },
                                 ModulatedParam { cloud.indexOf ("pitch"), pitches.data() } };
    CHECK (shareAround (cloud.run (0.5, 24000, modulated)[0], 1800.0, 60.0, 4800) > 0.9);
}

TEST_CASE ("The built-in sounds are C4, equally loud, and their ends meet", "[grains][dsp]")
{
    const auto index = GENERATE (0, 1, 2);
    CAPTURE (index);
    const auto audio = grains::renderBuiltin (index);
    REQUIRE (audio.getNumChannels() == 2);
    REQUIRE (audio.getNumSamples() == static_cast<int> (10.0 * grains::builtinRate));
    const auto power =
        std::hypot (audio.getRMSLevel (0, 0, audio.getNumSamples()), audio.getRMSLevel (1, 0, audio.getNumSamples()))
        / std::sqrt (2.0f);
    CHECK_THAT (decibels (static_cast<double> (power)), WithinAbs (-18.0, 0.1));
    CHECK (audio.getMagnitude (0, audio.getNumSamples()) < 1.0f);

    // C4's own partial is there, and nothing of a semitone below it.
    const std::vector<float> left (audio.getReadPointer (0) + 96000, audio.getReadPointer (0) + 144000);
    CHECK (shareAround (left, 261.63, 6.0) > 0.02);
    CHECK (shareAround (left, 246.9, 3.0) < 0.01);

    // Out of reach of the vibrato, the recording has no step where it comes round.
    if (index == 2)
    {
        const auto* x = audio.getReadPointer (0);
        const auto last = audio.getNumSamples() - 1;
        CHECK (std::abs (x[0] - x[last]) < 0.08f);
    }

    // Its picture is there once a node has asked for it.
    const Cloud asked ({ { "sound", static_cast<double> (index) } });
    CHECK (grains::builtinPeaks (index).size() == 400);
}

TEST_CASE ("A long file is used up to its first minute, and a missing one is silent", "[grains]")
{
    juce::AudioBuffer<float> hum (1, 70000);
    hum.clear();
    const auto inbox = std::make_shared<grains::Inbox>();
    grains::Recipe recipe;
    recipe.file = true;
    recipe.source = AudioSource::fromBuffer (std::move (hum), 1000.0);
    grains::Builder::shared().request (inbox, recipe);
    waitForGrainBuilds();
    const auto* material = inbox->exchange.acquire();
    REQUIRE (material != nullptr);
    CHECK (material->levels.front().frames == 60000);
    CHECK (juce::exactlyEqual (material->sampleRate, 1000.0));

    const Cloud missing ({}, std::shared_ptr<const AudioSource>());
    CHECK (rmsOf (missing.run (0.2)[0]) <= 0.0);
}

TEST_CASE ("Grains bypassed is silent, and a changed sound takes over", "[grains]")
{
    const Cloud cloud ({ { "position", 40.0 } });
    CHECK (rmsOf (cloud.run (0.3)[0]) > 0.01);

    GraphNode model;
    model.type = nodetype::grains;
    model.bypassed = true;
    cloud.node->configure (model);
    CHECK (rmsOf (cloud.run (0.2)[0]) <= 0.0);

    model.bypassed = false;
    cloud.set ("sound", 2.0);
    cloud.node->configure (model);
    waitForGrainBuilds();
    CHECK (rmsOf (cloud.run (0.3)[0]) > 0.005);
}

TEST_CASE ("Grains stays sound at its extremes, without allocating", "[grains][realtime]")
{
    const auto size = GENERATE (5.0, 1000.0);
    const auto pitch = GENERATE (-120.0, 0.0, 120.0);
    const auto shape = GENERATE (0.0, 1.0, 2.0, 3.0);
    CAPTURE (size, pitch, shape);
    const Cloud cloud ({ { "size", size },
                         { "pitch", pitch },
                         { "shape", shape },
                         { "density", 32.0 },
                         { "jitter", 100.0 },
                         { "spray", 5000.0 },
                         { "pitchSpray", 24.0 },
                         { "reverse", 50.0 },
                         { "speed", -200.0 } });
    std::vector<float> left (512);
    std::vector<float> right (512);
    const auto before = allocationViolationCount();

    for (int block = 0; block < 40; ++block)
    {
        std::array<AudioOutput, 1> outs { AudioOutput { left.data(), right.data() } };
        ProcessContext context;
        context.numSamples = 512;
        context.audioOutputs = outs;

        {
            const ScopedNoAllocation guard;
            cloud.node->process (context);
        }

        for (const auto value : left)
            REQUIRE (std::abs (value) < 4.0f);
    }

    CHECK (allocationViolationCount() == before);
}
