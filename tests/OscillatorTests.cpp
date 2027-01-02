#include "TestUtils.h"
#include "dawg/AudioSource.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <complex>
#include <numeric>
#include <optional>

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
// An oscillator with some parameters set, rendered in one block, optionally with a constant modulated pitch.
struct Oscillator
{
    explicit Oscillator (std::initializer_list<std::pair<const char*, float>> settings)
        : node (NodeRegistry::builtin().create (nodetype::oscillator))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ sampleRate, 48000 });

        for (const auto& [id, value] : settings)
        {
            const auto index = node->descriptor().indexOfParam (id);
            REQUIRE (index >= 0);
            node->params().set (static_cast<size_t> (index), value);
        }

        configure();
    }

    // Hands the node its model state, as a compilation does, and waits for the table it asks for (A7). A built-in table
    // needs no wait, but this is also what applies a change of Table.
    void configure (const Curve& shape = {}, std::shared_ptr<const AudioSource> file = nullptr) const
    {
        GraphNode model;
        model.type = nodetype::oscillator;
        model.modulationShape = shape;
        model.fileId = file != nullptr ? 1 : 0;
        node->configure (model);
        node->setAudioFile (std::move (file));
        wavetable::Builder::shared().waitIdle();
    }

    void set (const char* id, float value) const
    {
        const auto index = node->descriptor().indexOfParam (id);
        REQUIRE (index >= 0);
        node->params().set (static_cast<size_t> (index), value);
    }

    // Renders in blocks of up to 48000 samples, optionally with a constant modulated pitch.
    [[nodiscard]] StereoBuffer render (int numSamples, std::optional<float> modulatedPitch = std::nullopt) const
    {
        StereoBuffer out (numSamples);
        std::vector<float> pitch (48000, modulatedPitch.value_or (0.0f));
        const std::array modulated { ModulatedParam { 1, pitch.data() } };

        for (int start = 0; start < numSamples; start += 48000)
        {
            std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0] + start, out.channels()[1] + start } };
            ProcessContext context;
            context.numSamples = std::min (48000, numSamples - start);
            context.audioOutputs = outputs;

            if (modulatedPitch.has_value())
                context.modulatedParams = modulated;

            node->process (context);
        }

        return out;
    }

    // Renders one block with signals on the FM and Sync inputs (C2, C3); an empty one is silence.
    [[nodiscard]] StereoBuffer renderWith (int numSamples, std::vector<float> fm, std::vector<float> sync) const
    {
        StereoBuffer out (numSamples);
        fm.resize (static_cast<size_t> (numSamples), 0.0f);
        sync.resize (static_cast<size_t> (numSamples), 0.0f);
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        const std::array inputs { AudioInput { fm.data(), fm.data() }, AudioInput { sync.data(), sync.data() } };
        ProcessContext context;
        context.numSamples = numSamples;
        context.audioOutputs = outputs;
        context.audioInputs = inputs;
        node->process (context);
        return out;
    }

    std::unique_ptr<Node> node;
};

// A sine of a frequency, `count` samples long.
[[nodiscard]] std::vector<float> sine (double frequency, int count)
{
    std::vector<float> values (static_cast<size_t> (count));

    for (size_t n = 0; n < values.size(); ++n)
        values[n] = static_cast<float> (
            std::sin (juce::MathConstants<double>::twoPi * frequency * static_cast<double> (n) / sampleRate));

    return values;
}

// The power of one frequency in a signal, from a Hann-windowed DFT of the whole signal at that frequency.
[[nodiscard]] double powerAt (const std::vector<float>& samples, double frequency)
{
    constexpr double pi = juce::MathConstants<double>::pi;
    std::complex<double> sum;
    const auto length = static_cast<double> (samples.size());

    for (size_t n = 0; n < samples.size(); ++n)
    {
        const auto window = 0.5 - 0.5 * std::cos (2.0 * pi * static_cast<double> (n) / length);
        sum += static_cast<double> (samples[n]) * window
               * std::polar (1.0, -2.0 * pi * frequency * static_cast<double> (n) / sampleRate);
    }

    return std::norm (sum);
}

// A noise's average power per frequency over an octave from `low`, in dB, from Hann-windowed 2048-sample segments.
[[nodiscard]] double octavePowerDb (const std::vector<float>& samples, double low)
{
    constexpr size_t length = 2048;
    constexpr double pi = juce::MathConstants<double>::pi;
    const auto binWidth = sampleRate / static_cast<double> (length);
    const auto first = static_cast<size_t> (std::ceil (low / binWidth));
    const auto last = static_cast<size_t> (std::floor (2.0 * low / binWidth));
    double total = 0.0;
    size_t count = 0;

    for (size_t start = 0; start + length <= samples.size(); start += length)
        for (auto k = first; k <= last; ++k, ++count)
        {
            std::complex<double> sum;

            for (size_t n = 0; n < length; ++n)
            {
                const auto window =
                    0.5 - 0.5 * std::cos (2.0 * pi * static_cast<double> (n) / static_cast<double> (length));
                sum += static_cast<double> (samples[start + n]) * window
                       * std::polar (1.0, -2.0 * pi * static_cast<double> (k * n) / static_cast<double> (length));
            }

            total += std::norm (sum);
        }

    return 10.0 * std::log10 (total / static_cast<double> (count));
}

// The frequency from the zero crossings of one second.
[[nodiscard]] double frequencyOf (const std::vector<float>& samples)
{
    return static_cast<double> (zeroCrossings (samples, 0, samples.size())) / 2.0 * sampleRate
           / static_cast<double> (samples.size());
}

// The energy of a periodic signal outside its harmonics, against the energy on them, in dB. The window is
// `length` samples with the fundamental on bin `bin` (Hann-windowed; a harmonic's two neighbours count as harmonic).
// Only bins up to `highest` count, all of them by default.
[[nodiscard]] double aliasingDb (const std::vector<float>& samples, size_t length, size_t bin, size_t highest = 0)
{
    constexpr double pi = juce::MathConstants<double>::pi;
    double harmonic = 0.0;
    double alias = 0.0;

    for (size_t k = 0; k <= (highest > 0 ? highest : length / 2); ++k)
    {
        std::complex<double> sum;

        for (size_t n = 0; n < length; ++n)
        {
            const auto window =
                0.5 - 0.5 * std::cos (2.0 * pi * static_cast<double> (n) / static_cast<double> (length));
            // std::polar takes no negative magnitude (libc++ answers NaN): the sample scales a unit phasor instead.
            sum += static_cast<double> (samples[n]) * window
                   * std::polar (1.0, -2.0 * pi * static_cast<double> (k * n) / static_cast<double> (length));
        }

        const auto nearest = std::min (k % bin, bin - k % bin);
        (nearest <= 2 ? harmonic : alias) += std::norm (sum);
    }

    return 10.0 * std::log10 (alias / harmonic);
}

[[nodiscard]] double rms (const std::vector<float>& samples)
{
    double sum = 0.0;

    for (const auto value : samples)
        sum += static_cast<double> (value) * static_cast<double> (value);

    return std::sqrt (sum / static_cast<double> (samples.size()));
}

[[nodiscard]] double dbToGainForTest (float db)
{
    return std::pow (10.0, static_cast<double> (db) / 20.0);
}

// The pitch, relative to C4, of a frequency.
[[nodiscard]] float pitchOf (double frequency)
{
    return static_cast<float> (69.0 + 12.0 * std::log2 (frequency / 440.0) - 60.0);
}
} // namespace

TEST_CASE ("the oscillator plays its pitch, tuning and a modulated pitch", "[oscillator][dsp]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    Oscillator plain ({ { "position", 0.0f } });
    CHECK_THAT (frequencyOf (plain.render (second).left()), WithinAbs (middleC, 1.0));

    Oscillator tuned ({ { "position", 0.0f }, { "coarse", 12.0f }, { "fine", 50.0f } });
    CHECK_THAT (frequencyOf (tuned.render (second).left()), WithinAbs (middleC * 2.0 * std::exp2 (0.5 / 12.0), 1.0));

    // The modulated pitch replaces the parameter: 9 semitones above C4 is A4.
    Oscillator modulated ({ { "position", 0.0f }, { "pitch", -24.0f } });
    CHECK_THAT (frequencyOf (modulated.render (second, 9.0f).left()), WithinAbs (440.0, 1.0));
}

TEST_CASE ("the oscillator's tables are band-limited", "[oscillator][dsp][wavetable]")
{
    // The fundamental on a whole bin of a 4800-sample window, so the harmonics fall on whole bins and their aliases
    // between them: 430 Hz and 1730 Hz. The table levels keep what folds back above 18 kHz (A7), so only what lands
    // below counts. A naive saw has -13 dB at 1730 Hz, all of it counted; polyBLEP, which the oscillator once played,
    // left -38 dB below 18 kHz. The tables measured -76 dB (Sync) to -115 dB (triangle) at 430 Hz and -93 to -119 dB at
    // 1730 Hz.
    constexpr size_t length = 4800;
    const std::vector<std::pair<const char*, std::vector<std::pair<const char*, float>>>> cases {
        { "triangle", { { "position", 100.0f / 3.0f } } },
        { "saw", { { "position", 200.0f / 3.0f } } },
        { "square", { { "position", 100.0f } } },
        { "between saw and square", { { "position", 80.0f } } },
        { "pulse 25 %", { { "table", 1.0f }, { "position", 100.0f * 33.0f / 63.0f } } },
        { "sync", { { "table", 3.0f }, { "position", 60.0f } } },
    };

    for (const size_t bin : { 43U, 173U })
    {
        const auto pitch = pitchOf (sampleRate * static_cast<double> (bin) / static_cast<double> (length));

        for (const auto& [name, settings] : cases)
        {
            Oscillator oscillator ({});

            for (const auto& [id, value] : settings)
                oscillator.set (id, value);

            oscillator.configure();
            const auto out = oscillator.render (static_cast<int> (length), pitch);
            const auto db = aliasingDb (out.left(), length, bin, 18000 * length / static_cast<size_t> (sampleRate));
            INFO (name << " at bin " << bin << ": aliasing below 18 kHz " << db << " dB");
            CHECK (db < -70.0);
        }
    }
}

TEST_CASE ("a new oscillator plays a saw at once", "[oscillator][dsp][wavetable]")
{
    // The built-in tables are built once and kept: a node configured plays on its first block, without waiting for the
    // builder. Basic shapes at its default Position is the saw.
    auto node = NodeRegistry::builtin().create (nodetype::oscillator);
    REQUIRE (node != nullptr);
    node->prepare ({ sampleRate, 4800 });
    GraphNode model;
    model.type = nodetype::oscillator;
    node->configure (model);

    StereoBuffer out (4800);
    std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
    ProcessContext context;
    context.numSamples = 4800;
    context.audioOutputs = outputs;
    node->process (context);

    // A saw at -12 dB: 1/sqrt(3) of a quarter.
    CHECK_THAT (rms (out.left()), WithinAbs (dbToGainForTest (-12.0f) / std::sqrt (3.0), 0.01));
}

TEST_CASE ("unison copies are detuned and spread across the stereo field", "[oscillator][dsp]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    // Two copies, 100 cents apart, panned hard left and right: each side plays one.
    Oscillator wide ({ { "position", 0.0f }, { "unison", 2.0f }, { "detune", 100.0f }, { "spread", 100.0f } });
    const auto out = wide.render (second);
    CHECK_THAT (frequencyOf (out.left()), WithinAbs (middleC * std::exp2 (-0.5 / 12.0), 1.0));
    CHECK_THAT (frequencyOf (out.right()), WithinAbs (middleC * std::exp2 (0.5 / 12.0), 1.0));

    // Without spread both sides are the same mix, at the level of one copy (equal power).
    Oscillator centred ({ { "position", 0.0f }, { "unison", 4.0f }, { "spread", 0.0f }, { "level", 0.0f } });
    const auto mono = centred.render (second);
    CHECK (mono.left() == mono.right());
    CHECK_THAT (rms (mono.left()), WithinAbs (std::sqrt (0.5), 0.15));
}

TEST_CASE ("unison's low and high copies sit on both sides, so that neither side is flat", "[oscillator][dsp]")
{
    // Sines at C7, from four copies on, as far apart in pitch and place as they go.
    const auto base = 440.0 * std::exp2 (27.0 / 12.0);

    for (const size_t count : { 4U, 5U, 6U, 7U, 8U })
    {
        const Oscillator osc ({ { "position", 0.0f },
                                { "pitch", 36.0f },
                                { "unison", static_cast<float> (count) },
                                { "detune", 100.0f },
                                { "spread", 100.0f } });
        const auto out = osc.render (static_cast<int> (sampleRate));
        // Each side's pitch: its copies' detuning, from -1 to 1, by how loud each of them is there.
        std::array<double, 2> lean {};
        std::array<double, 2> power {};

        for (size_t i = 0; i < count; ++i)
        {
            const auto detuned = 2.0 * static_cast<double> (i) / static_cast<double> (count - 1) - 1.0;
            const auto frequency = base * std::exp2 (detuned * 50.0 / 1200.0);
            const std::array<double, 2> heard { powerAt (out.left(), frequency), powerAt (out.right(), frequency) };

            for (size_t side = 0; side < heard.size(); ++side)
            {
                lean[side] += detuned * heard[side];
                power[side] += heard[side];
            }
        }

        INFO (count << " copies: " << lean[0] / power[0] << " left, " << lean[1] / power[1] << " right");
        CHECK (std::abs (lean[0] / power[0]) < 0.1);
        CHECK (std::abs (lean[1] / power[1]) < 0.1);
        // Spread still tells the sides apart.
        CHECK (out.left() != out.right());
    }
}

TEST_CASE ("random phase starts each note's unison copies at new phases, the same on every play", "[oscillator]")
{
    // Starts are the first block and each reset (a new note in a voice slot). Notes 1, 2, 3 play in turn.
    const auto starts = [] (float randomPhase, std::initializer_list<std::pair<const char*, float>> more = {})
    {
        Oscillator osc ({ { "position", 0.0f }, { "unison", 4.0f }, { "randomPhase", randomPhase } });

        for (const auto& [id, value] : more)
            osc.node->params().set (static_cast<size_t> (osc.node->descriptor().indexOfParam (id)), value);

        osc.node->setRandomIdentity (42);
        std::vector<std::vector<float>> result;

        for (ObjectId note = 1; note <= 3; ++note)
        {
            osc.node->seedForNote (note);
            (*osc.node).reset();
            result.push_back (osc.render (64).left());
        }

        return result;
    };

    // Without it every note starts alike, so unison attacks repeat their phasing.
    const auto fixed = starts (0.0f);
    CHECK (fixed[0] == fixed[1]);
    CHECK (fixed[1] == fixed[2]);

    // With it, every note starts differently...
    const auto random = starts (100.0f);
    CHECK (random[0] != random[1]);
    CHECK (random[1] != random[2]);

    // ...but the same on every play (docs/design/voice-instrument-roadmap.md, A3), until the seed changes.
    CHECK (starts (100.0f) == random);
    const auto reseeded = starts (100.0f, { { "seed", 7.0f } });
    CHECK (reseeded[0] != random[0]);
    CHECK (starts (100.0f, { { "seed", 7.0f } }) == reseeded);

    // New per play draws new ones every time.
    CHECK (starts (100.0f, { { "newPerPlay", 1.0f } }) != starts (100.0f, { { "newPerPlay", 1.0f } }));

    // Two oscillator nodes don't share a sequence either.
    const Oscillator first ({ { "position", 0.0f }, { "randomPhase", 100.0f } });
    const Oscillator second ({ { "position", 0.0f }, { "randomPhase", 100.0f } });
    first.node->setRandomIdentity (1);
    second.node->setRandomIdentity (2);
    CHECK (first.render (64).left() != second.render (64).left());
}

TEST_CASE ("a random phase starts every unison copy within its range around the phase", "[oscillator]")
{
    // Sines hard left and right, so that each side's first sample tells where its copy started: around half a cycle the
    // sine falls steadily, and a range of 20 % reaches a tenth of a cycle to either side.
    const Oscillator osc ({ { "position", 0.0f },
                            { "level", 0.0f },
                            { "unison", 2.0f },
                            { "detune", 0.0f },
                            { "spread", 100.0f },
                            { "phase", 180.0f },
                            { "randomPhase", 20.0f } });
    osc.node->setRandomIdentity (42);
    const auto gain = std::sqrt (2.0f); // undoes the equal-power mix of two copies
    std::array<float, 2> lowest { 1.0f, 1.0f };
    std::array<float, 2> highest { -1.0f, -1.0f };

    for (ObjectId note = 1; note <= 200; ++note)
    {
        osc.node->seedForNote (note);
        (*osc.node).reset();
        const auto out = osc.render (64);
        const std::array<float, 2> firsts { out.left()[0] * gain, out.right()[0] * gain };

        for (size_t side = 0; side < firsts.size(); ++side)
        {
            lowest[side] = std::min (lowest[side], firsts[side]);
            highest[side] = std::max (highest[side], firsts[side]);
        }
    }

    // A tenth of a cycle from its middle the sine is at 0.588; 200 notes come close to both ends.
    for (size_t side = 0; side < lowest.size(); ++side)
    {
        INFO ("side " << side << ": " << lowest[side] << " to " << highest[side]);
        CHECK (lowest[side] > -0.59f);
        CHECK (lowest[side] < -0.5f);
        CHECK (highest[side] < 0.59f);
        CHECK (highest[side] > 0.5f);
    }
}

TEST_CASE ("the drawn cycle plays band-limited", "[oscillator][dsp][wavetable]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    // No curve is a sine, like the LFO's.
    Oscillator sine ({ { "table", 4.0f }, { "level", 0.0f } });
    sine.configure();
    const auto plain = sine.render (second);
    CHECK_THAT (frequencyOf (plain.left()), WithinAbs (middleC, 1.0));
    CHECK_THAT (rms (plain.left()), WithinAbs (std::sqrt (0.5), 0.01));

    // A drawn ramp is a saw: what folds back below 18 kHz stays well under the harmonics, at both test pitches of
    // the built-in tables (A7's levels leave the folds above 18 kHz).
    constexpr size_t length = 4800;
    const Curve ramp { { 0, -1.0 }, { modulationShapeTicks - 1, 1.0 }, { modulationShapeTicks, -1.0 } };

    for (const size_t bin : { 43U, 173U })
    {
        Oscillator saw ({ { "table", 4.0f } });
        saw.configure (ramp);
        const auto pitch = pitchOf (sampleRate * static_cast<double> (bin) / static_cast<double> (length));
        const auto out = saw.render (static_cast<int> (length), pitch);
        const auto db = aliasingDb (out.left(), length, bin, 18000 * length / static_cast<size_t> (sampleRate));
        INFO ("bin " << bin << ": aliasing below 18 kHz " << db << " dB");
        CHECK (db < -75.0); // measured -82 dB at bin 43, -100 dB at bin 173
    }
}

TEST_CASE ("a wavetable morphs between its frames with Position", "[oscillator][dsp][wavetable]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    // Basic shapes: a sine at the start, a square at the end, louder.
    Oscillator start ({ { "table", 0.0f }, { "position", 0.0f } });
    start.configure();
    const auto sine = start.render (second);
    CHECK_THAT (frequencyOf (sine.left()), WithinAbs (middleC, 1.0));

    Oscillator end ({ { "table", 0.0f }, { "position", 100.0f } });
    end.configure();
    const auto square = end.render (second);
    CHECK_THAT (frequencyOf (square.left()), WithinAbs (middleC, 1.0));
    CHECK (rms (square.left()) > 1.3 * rms (sine.left()));

    // A table from a file: two frames, a sine and its inverse, which cancel halfway.
    juce::AudioBuffer<float> buffer (1, 2 * wavetable::frameLength);

    for (int i = 0; i < wavetable::frameLength; ++i)
    {
        const auto value = static_cast<float> (
            std::sin (juce::MathConstants<double>::twoPi * i / static_cast<double> (wavetable::frameLength)));
        buffer.setSample (0, i, value);
        buffer.setSample (0, i + wavetable::frameLength, -value);
    }

    Oscillator file ({ { "position", 50.0f }, { "level", 0.0f } });
    file.configure ({}, AudioSource::fromBuffer (std::move (buffer), sampleRate));
    CHECK (rms (file.render (second).left()) < 1.0e-4);

    file.set ("position", 0.0f);
    CHECK_THAT (rms (file.render (second).left()), WithinAbs (std::sqrt (0.5), 0.01));
}

TEST_CASE ("Quality oversamples the oscillator, cutting what aliasing folding adds", "[oscillator][dsp]")
{
    // The tables leave nothing to fold back below 18 kHz, but Fold adds harmonics past Nyquist: it runs at 2x at
    // least, and Quality 4x runs it at 4x. A saw at 1730 Hz, folded, as in the band-limiting test: measured -24 dB at
    // 2x and -30 dB at 4x.
    constexpr size_t length = 4800;
    constexpr size_t bin = 173;
    const auto pitch = pitchOf (sampleRate * static_cast<double> (bin) / static_cast<double> (length));
    std::array<double, 3> measured {};

    for (size_t quality = 0; quality < measured.size(); ++quality)
    {
        Oscillator saw ({ { "fold", 30.0f }, { "quality", static_cast<float> (quality) } });

        // Past the half-band filters' settling.
        std::ignore = saw.render (static_cast<int> (length), pitch);
        const auto out = saw.render (static_cast<int> (length), pitch);
        measured[quality] = aliasingDb (out.left(), length, bin, 18000 * length / static_cast<size_t> (sampleRate));
        INFO ("quality " << quality << ": aliasing " << measured[quality] << " dB");
        // The pitch, from the strongest frequency within 5 Hz: the half-band filters ring near Nyquist after each step,
        // which adds zero crossings.
        const auto second = saw.render (static_cast<int> (sampleRate), pitch).left();
        const auto expected = sampleRate * static_cast<double> (bin) / static_cast<double> (length);
        auto strongest = expected - 5.0;

        for (auto f = expected - 5.0; f <= expected + 5.0; f += 0.25)
            if (powerAt (second, f) > powerAt (second, strongest))
                strongest = f;

        CHECK_THAT (strongest, WithinAbs (expected, 1.0));
    }

    INFO ("1x " << measured[0] << " dB, 2x " << measured[1] << " dB, 4x " << measured[2] << " dB");
    CHECK (measured[0] == measured[1]); // folding runs at 2x at least
    CHECK (measured[2] < measured[1] - 5.0);
}

TEST_CASE ("FM moves the phase linearly, so the pitch holds and sidebands appear", "[oscillator][dsp][fm]")
{
    constexpr int count = 24000;
    const auto carrier = [] (float amount, std::vector<float> fm)
    {
        Oscillator osc (
            { { "position", 0.0f }, { "level", 0.0f }, { "pitch", pitchOf (440.0) }, { "fmAmount", amount } });
        return osc.renderWith (count, std::move (fm), {}).left();
    };

    // No amount: the input does nothing.
    const auto plain = carrier (0.0f, {});
    CHECK (carrier (0.0f, sine (440.0, count)) == plain);

    // A modulator at the carrier's frequency: the second harmonic appears, at an index of pi (25 %).
    const auto modulated = carrier (25.0f, sine (440.0, count));
    CHECK (powerAt (modulated, 880.0) > 0.1 * powerAt (modulated, 440.0));
    CHECK (powerAt (plain, 880.0) < 1.0e-4 * powerAt (plain, 440.0));

    // Through-zero linear FM: a constant input only shifts the phase, so the pitch stays.
    const auto shifted = carrier (100.0f, std::vector<float> (count, 0.3f));
    CHECK_THAT (frequencyOf (std::vector (shifted.begin() + 4800, shifted.end())), WithinAbs (440.0, 2.0));
}

TEST_CASE ("Feedback adds harmonics to a sine without moving its pitch", "[oscillator][dsp][fm]")
{
    constexpr int count = 24000;
    Oscillator plain ({ { "position", 0.0f }, { "level", 0.0f }, { "pitch", pitchOf (440.0) } });
    Oscillator fed ({ { "position", 0.0f }, { "level", 0.0f }, { "pitch", pitchOf (440.0) }, { "feedback", 50.0f } });
    const auto clean = plain.render (count).left();
    const auto rich = fed.render (count).left();
    CHECK (powerAt (rich, 880.0) > 100.0 * powerAt (clean, 880.0));
    CHECK_THAT (frequencyOf (std::vector (rich.begin() + 4800, rich.end())), WithinAbs (440.0, 2.0));
}

TEST_CASE ("Feedback that follows the Level falls with it", "[oscillator][dsp][fm]")
{
    // What the second harmonic is of the first, which the Level alone doesn't change.
    constexpr int count = 24000;
    const auto brightness = [] (float level, float feedback, float follows, int unison)
    {
        Oscillator osc ({ { "position", 0.0f },
                          { "level", level },
                          { "pitch", pitchOf (440.0) },
                          { "feedback", feedback },
                          { "feedbackLevel", follows },
                          { "unison", static_cast<float> (unison) },
                          { "detune", 0.0f } });
        const auto out = osc.render (count).left();
        return powerAt (out, 880.0) / powerAt (out, 440.0);
    };

    for (const auto unison : { 1, 4 })
    {
        INFO ("unison " << unison);
        const auto loud = brightness (0.0f, 50.0f, 0.0f, unison);

        // At 0 dB it makes no difference, and by default the Level makes none.
        CHECK_THAT (brightness (0.0f, 50.0f, 1.0f, unison) / loud, WithinAbs (1.0, 1e-3));
        CHECK_THAT (brightness (-20.0f, 50.0f, 0.0f, unison) / loud, WithinAbs (1.0, 1e-3));

        // 20 dB down, a Feedback of 50 % is one of 5 %.
        const auto followed = brightness (-20.0f, 50.0f, 1.0f, unison);
        CHECK (followed < 0.1 * loud);
        CHECK_THAT (followed / brightness (0.0f, 5.0f, 0.0f, unison), WithinAbs (1.0, 1e-2));
    }
}

TEST_CASE ("Sync restarts the oscillator at each rising zero crossing", "[oscillator][dsp][sync]")
{
    // A 700 Hz saw synced to 480 Hz (a period of exactly 100 samples) repeats every 100 samples.
    constexpr int count = 9600;
    Oscillator slave ({ { "level", 0.0f }, { "pitch", pitchOf (700.0) } });
    const auto synced = slave.renderWith (count, {}, sine (480.0, count)).left();
    float largest = 0.0f;

    for (size_t n = 4800; n + 100 < synced.size(); ++n)
        largest = std::max (largest, std::abs (synced[n] - synced[n + 100]));

    // The crossings land on samples, found as the end of one interval or the start of the next, which round apart.
    CHECK (largest < 1.0e-2f);

    // Not synced, it doesn't.
    Oscillator free ({ { "level", 0.0f }, { "pitch", pitchOf (700.0) } });
    const auto unsynced = free.render (count).left();
    CHECK (std::abs (unsynced[5000] - unsynced[5100]) > 0.05f);
}

TEST_CASE ("Sync's correction keeps its aliasing low, however the blocks fall", "[oscillator][dsp][sync]")
{
    // A 3 kHz saw synced to 1370 Hz, with the master's period no whole number of samples, so the restarts fall
    // everywhere between them: played as one block, and as blocks of 32.
    constexpr int count = 9600;
    constexpr int blockLength = 32;
    const std::initializer_list<std::pair<const char*, float>> settings { { "level", 0.0f },
                                                                          { "pitch", pitchOf (3000.0) } };
    const auto master = sine (1370.0, count);
    const Oscillator whole (settings);
    const auto expected = whole.renderWith (count, {}, master).left();

    const Oscillator split (settings);
    std::vector<float> output;

    for (int start = 0; start < count; start += blockLength)
    {
        const std::vector<float> part (master.begin() + start, master.begin() + start + blockLength);
        const auto rendered = split.renderWith (blockLength, {}, part).left();
        output.insert (output.end(), rendered.begin(), rendered.end());
    }

    float difference = 0.0f;

    for (size_t n = 0; n < output.size(); ++n)
        difference = std::max (difference, std::abs (output[n] - expected[n]));

    CHECK (difference < 1.0e-4f);

    // 4800 samples hold 137 whole periods of the master.
    const std::vector<float> steady (expected.begin() + 4800, expected.end());
    const auto aliasing = aliasingDb (steady, 4800, 137);
    CAPTURE (aliasing);
    CHECK (aliasing < -30.0);
}

TEST_CASE ("Sync changes nothing where the oscillator is back at its start anyway", "[oscillator][dsp][sync]")
{
    // A sine synced to its own frequency. At 2x its first subsample lies half a sample before the first sample, and
    // Sync is followed a sample late, so the master crosses zero one and a half samples early.
    constexpr int count = 4800;
    constexpr double frequency = 2900.0;
    std::vector<float> master (count);

    for (size_t n = 0; n < master.size(); ++n)
        master[n] = static_cast<float> (
            std::sin (juce::MathConstants<double>::twoPi * frequency * (static_cast<double> (n) + 1.5) / sampleRate));

    const std::initializer_list<std::pair<const char*, float>> settings {
        { "level", 0.0f }, { "position", 0.0f }, { "quality", 1.0f }, { "pitch", pitchOf (frequency) }
    };
    const auto synced = Oscillator (settings).renderWith (count, {}, master).left();
    const auto unsynced = Oscillator (settings).render (count).left();
    float difference = 0.0f;

    // The master's first sample is above the silence before it, which restarts the oscillator once more, until the
    // master's next period.
    for (size_t n = 200; n < synced.size(); ++n)
        difference = std::max (difference, std::abs (synced[n] - unsynced[n]));

    CHECK (difference < 5.0e-3f);
}

TEST_CASE ("a held oscillator goes on sounding while the table it switches to is built", "[oscillator][wavetable]")
{
    const Oscillator oscillator ({ { "level", 0.0f }, { "pitch", 9.0f } });
    std::ignore = oscillator.render (4800);

    // A drawn cycle, asked for but not waited for: the builder may be done or not when the next block renders.
    oscillator.set ("table", 4.0f);
    GraphNode model;
    model.type = nodetype::oscillator;
    model.modulationShape = { { 0, -1.0 }, { modulationShapeTicks, 1.0 } };
    oscillator.node->configure (model);
    const auto after = oscillator.render (480).left();
    wavetable::Builder::shared().waitIdle();
    CHECK (rms (after) > 0.2);
}

TEST_CASE ("Fold and Phase distortion add harmonics to a sine without moving its pitch", "[oscillator][dsp][shaping]")
{
    // At 480 Hz a period is exactly 100 samples, so a shaped wave that keeps its pitch repeats every 100 samples.
    constexpr int count = 24000;
    const auto shaped = [] (const char* id, float amount)
    {
        Oscillator osc ({ { "position", 0.0f }, { "level", 0.0f }, { "pitch", pitchOf (480.0) }, { id, amount } });
        return osc.render (count).left();
    };
    const auto periodic = [] (const std::vector<float>& out)
    {
        float largest = 0.0f;

        for (size_t n = 4800; n + 100 < out.size(); ++n)
            largest = std::max (largest, std::abs (out[n] - out[n + 100]));

        return largest < 1.0e-3f;
    };

    const auto plain = shaped ("fold", 0.0f);
    CHECK (shaped ("phaseDistortion", 0.0f) == plain);

    // The folder is odd, so it adds odd harmonics, and keeps within the sine's range.
    const auto folded = shaped ("fold", 100.0f);
    CHECK (powerAt (folded, 1440.0) > 100.0 * powerAt (plain, 1440.0));
    CHECK (std::ranges::all_of (folded, [] (float x) { return std::abs (x) <= 1.1f; }));
    CHECK (periodic (folded));

    // The bent phase leans the sine towards a saw, which has even harmonics as well.
    const auto bent = shaped ("phaseDistortion", 100.0f);
    CHECK (powerAt (bent, 960.0) > 0.05 * powerAt (bent, 480.0));
    CHECK (powerAt (bent, 1440.0) > 100.0 * powerAt (plain, 1440.0));
    CHECK (periodic (bent));

    // More fold, more harmonics: the fifth harmonic rises from a light fold to a heavy one.
    const auto light = shaped ("fold", 10.0f);
    CHECK (powerAt (light, 1440.0) > 100.0 * powerAt (plain, 1440.0));
    CHECK (powerAt (folded, 2400.0) > 10.0 * powerAt (light, 2400.0));
}

// The phase shapes (docs/design/synthesis-review.md, SR10), in the order of the choice.
namespace
{
constexpr float pulseShape = 1.0f;
constexpr float resonantShape = 2.0f;
constexpr float fixedFormantShape = 3.0f;
constexpr float softResonantShape = 4.0f;

// The Phase distortion that puts Resonant's and Soft resonant's peak at a harmonic, and Fixed formant's at a frequency.
[[nodiscard]] float peakAtHarmonic (double harmonic)
{
    return static_cast<float> (100.0 * std::log2 (harmonic) / 5.0);
}

[[nodiscard]] float peakAtFrequency (double frequency)
{
    return static_cast<float> (100.0 * std::log2 (frequency / 100.0) / 7.0);
}

// A sine through a phase shape, at a level of 0 dB, always at 2x, as the shapes play.
[[nodiscard]] std::vector<float> bentSine (float shape, float amount, double frequency, int count = 24000)
{
    const Oscillator osc ({ { "position", 0.0f },
                            { "level", 0.0f },
                            { "quality", 1.0f },
                            { "pitch", pitchOf (frequency) },
                            { "phaseShape", shape },
                            { "phaseDistortion", amount } });
    return osc.render (count).left();
}

// The loudest of a sound's harmonics from `first` to `last`.
[[nodiscard]] int loudestHarmonic (const std::vector<float>& samples, double frequency, int first, int last)
{
    auto best = first;

    for (int h = first; h <= last; ++h)
        if (powerAt (samples, h * frequency) > powerAt (samples, best * frequency))
            best = h;

    return best;
}

[[nodiscard]] double meanOf (const std::vector<float>& samples)
{
    return std::accumulate (samples.begin(), samples.end(), 0.0) / static_cast<double> (samples.size());
}
} // namespace

TEST_CASE ("Pulse, Resonant and Soft resonant leave the cycle as it is at 0 % of Phase distortion",
           "[oscillator][dsp][shaping]")
{
    const auto plain = bentSine (0.0f, 0.0f, 480.0);
    CHECK (bentSine (pulseShape, 0.0f, 480.0) == plain);
    CHECK (bentSine (resonantShape, 0.0f, 480.0) == plain);
    CHECK (bentSine (softResonantShape, 0.0f, 480.0) == plain);

    // And a little of it changes a little.
    for (const auto shape : { pulseShape, resonantShape, softResonantShape })
    {
        const auto bent = bentSine (shape, 0.1f, 480.0);
        float largest = 0.0f;

        for (size_t n = 200; n < bent.size(); ++n)
            largest = std::max (largest, std::abs (bent[n] - plain[n]));

        CHECK (largest < 0.03f);
    }
}

TEST_CASE ("every phase shape keeps the pitch, the range and no offset", "[oscillator][dsp][shaping]")
{
    // At 480 Hz a period is exactly 100 samples.
    for (const auto shape : { pulseShape, resonantShape, fixedFormantShape, softResonantShape })
    {
        for (const auto amount : { 30.0f, 55.0f, 100.0f })
        {
            const auto out = bentSine (shape, amount, 480.0);
            float difference = 0.0f;
            float peak = 0.0f;

            for (size_t n = 4800; n + 100 < out.size(); ++n)
            {
                difference = std::max (difference, std::abs (out[n] - out[n + 100]));
                peak = std::max (peak, std::abs (out[n]));
            }

            INFO ("shape " << shape << ", " << amount << " %");
            CHECK (difference < 2.0e-3f);
            CHECK (peak < 1.05f);
            CHECK (peak > 0.3f);
            CHECK (std::abs (meanOf (out)) < 0.02);
        }
    }
}

TEST_CASE ("Resonant puts a peak on a saw, at the harmonic Phase distortion sets", "[oscillator][dsp][shaping]")
{
    for (const auto harmonic : { 4, 8, 16 })
    {
        const auto out = bentSine (resonantShape, peakAtHarmonic (harmonic), 240.0);
        INFO ("harmonic " << harmonic);
        CHECK (loudestHarmonic (out, 240.0, 3, 40) == harmonic);

        // Under the peak a saw's harmonics, each half the last octave's level, and far above it next to nothing.
        CHECK (powerAt (out, 240.0) > 2.0 * powerAt (out, 480.0));
        CHECK (powerAt (out, 240.0 * harmonic) > 300.0 * powerAt (out, 240.0 * harmonic * 3));
    }

    // Between two harmonics, both share it.
    const auto between = bentSine (resonantShape, peakAtHarmonic (8.5), 240.0);
    const auto ratio = powerAt (between, 240.0 * 8) / powerAt (between, 240.0 * 9);
    CHECK (ratio > 0.4);
    CHECK (ratio < 2.5);
}

TEST_CASE ("Fixed formant's peak stays at its frequency over the keyboard", "[oscillator][dsp][shaping]")
{
    for (const auto note : { 110.0, 220.0, 330.0 })
    {
        const auto out = bentSine (fixedFormantShape, peakAtFrequency (1000.0), note);
        const auto loudest = loudestHarmonic (out, note, 1, 30);
        INFO ("note " << note << ", harmonic " << loudest);
        CHECK (std::abs (loudest * note - 1000.0) <= 0.51 * note);

        // A band around it: hardly anything an octave and a half below, at a low note.
        if (note < 120.0)
            CHECK (powerAt (out, note * 9) > 1.0e4 * powerAt (out, note * 3));
    }

    // A note above the peak plays at its own pitch.
    const auto high = bentSine (fixedFormantShape, 0.0f, 960.0);
    CHECK (loudestHarmonic (high, 960.0, 1, 10) == 1);
}

TEST_CASE ("Soft resonant plays the same wave at every pitch", "[oscillator][dsp][shaping]")
{
    // The same harmonics at the same levels, whatever the note, which is the same shape: its peak moves with the note.
    const auto levels = [] (double note)
    {
        const auto out = bentSine (softResonantShape, peakAtHarmonic (4.0), note);
        CHECK (loudestHarmonic (out, note, 1, 30) == 4);
        std::array<double, 7> powers {};
        double sum = 0.0;

        for (size_t h = 0; h < powers.size(); ++h)
        {
            powers[h] = powerAt (out, note * static_cast<double> (h + 1));
            sum += powers[h];
        }

        for (auto& power : powers)
            power /= sum;

        return powers;
    };
    const auto reference = levels (240.0);

    for (const auto note : { 60.0, 120.0, 480.0, 960.0 })
    {
        const auto powers = levels (note);

        for (size_t h = 0; h < powers.size(); ++h)
        {
            INFO ("note " << note << ", harmonic " << h + 1);
            CHECK (std::abs (powers[h] - reference[h]) < 0.01);
        }
    }
}

TEST_CASE ("Pulse gets narrower with Phase distortion", "[oscillator][dsp][shaping]")
{
    // The sine's cycle in a quarter of the time has its strongest harmonics around the third.
    const auto quarter = bentSine (pulseShape, 78.125f, 240.0);
    CHECK (loudestHarmonic (quarter, 240.0, 1, 12) == 3);
    const auto narrow = bentSine (pulseShape, 100.0f, 240.0);
    CHECK (loudestHarmonic (narrow, 240.0, 1, 60) > 15);
}

TEST_CASE ("the phase shapes hardly alias", "[oscillator][dsp][shaping]")
{
    // At a note whose folded harmonics fall between its own, what lies halfway between harmonics is what aliased.
    constexpr double note = 1760.0 * 1.0093;

    for (const auto shape : { pulseShape, resonantShape, fixedFormantShape, softResonantShape })
    {
        const auto out = bentSine (shape, 100.0f, note);
        double harmonics = 0.0;
        double folded = 0.0;

        for (int h = 1; h * note < 18000.0; ++h)
            harmonics += powerAt (out, h * note);

        for (double f = 60.0; f < 18000.0; f += 40.0)
            if (std::abs (f / note - std::round (f / note)) * note > 30.0)
                folded = std::max (folded, powerAt (out, f));

        INFO ("shape " << shape << ", folded " << 10.0 * std::log10 (folded / harmonics) << " dB");
        CHECK (folded < 1.0e-4 * harmonics);
    }
}

TEST_CASE ("several voices play the phase shapes as one does", "[oscillator][dsp][shaping]")
{
    // Two voices without detune or spread: the second starts a golden ratio of a cycle on.
    for (const auto table : { 0.0f, 1.0f })
    {
        for (const auto shape : { 0.0f, pulseShape, resonantShape, fixedFormantShape, softResonantShape })
        {
            for (const auto amount : { 6.0f, 60.0f })
            {
                const auto voices = [&] (float count, float phase)
                {
                    const Oscillator osc ({ { "table", table },
                                            { "level", 0.0f },
                                            { "pitch", -9.0f },
                                            { "phaseShape", shape },
                                            { "phaseDistortion", amount },
                                            { "unison", count },
                                            { "detune", 0.0f },
                                            { "spread", 0.0f },
                                            { "phase", phase } });
                    return osc.render (4800).left();
                };
                const auto both = voices (2.0f, 0.0f);
                const auto first = voices (1.0f, 0.0f);
                const auto second = voices (1.0f, 222.4922f);
                float difference = 0.0f;

                for (size_t n = 0; n < both.size(); ++n)
                    difference = std::max (difference, std::abs (both[n] - (first[n] + second[n]) / std::sqrt (2.0f)));

                INFO ("table " << table << ", shape " << shape << ", " << amount << " %");
                CHECK (difference < 3.0e-3f);
            }
        }
    }
}

TEST_CASE ("a phase shape swept by modulation moves without clicks", "[oscillator][dsp][shaping]")
{
    // A slow sweep over the whole range changes the wave by no more from one sample to the next than its fastest sine
    // does.
    for (const auto shape : { resonantShape, fixedFormantShape, softResonantShape })
    {
        const Oscillator osc (
            { { "position", 0.0f }, { "level", 0.0f }, { "pitch", -27.0f }, { "phaseShape", shape } });
        const auto index = osc.node->descriptor().indexOfParam ("phaseDistortion");
        std::vector<float> sweep (48000);

        for (size_t n = 0; n < sweep.size(); ++n)
            sweep[n] = 60.0f * static_cast<float> (n) / static_cast<float> (sweep.size());

        const std::array modulated { ModulatedParam { static_cast<size_t> (index), sweep.data() } };
        StereoBuffer out (48000);
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = 48000;
        context.audioOutputs = outputs;
        context.modulatedParams = modulated;
        osc.node->process (context);
        const auto samples = out.left();
        const auto fastest = shape == fixedFormantShape ? 100.0 * std::exp2 (7.0 * 0.6) : 55.0 * std::exp2 (5.0 * 0.6);
        const auto allowed = static_cast<float> (juce::MathConstants<double>::twoPi * fastest / sampleRate * 1.3);
        float largest = 0.0f;

        for (size_t n = 1; n < samples.size(); ++n)
            largest = std::max (largest, std::abs (samples[n] - samples[n - 1]));

        INFO ("shape " << shape << ", largest " << largest << ", allowed " << allowed);
        CHECK (largest < allowed);
    }
}

TEST_CASE ("a plain oscillator plays what the full path plays", "[oscillator][dsp]")
{
    // Without FM, Feedback, Sync or shaping, the copies render in a loop of their own. A Sync input that never rises
    // through zero sends them down the full path instead, which then plays the same, both at 2x.
    for (const auto table : { 0.0f, 1.0f, 2.0f, 3.0f })
    {
        const std::initializer_list<std::pair<const char*, float>> settings {
            { "table", table }, { "pitch", 9.0f }, { "unison", 3.0f }, { "quality", 1.0f }, { "position", 40.0f }
        };
        const Oscillator plain (settings);
        const Oscillator full (settings);
        plain.configure();
        full.configure();

        const auto a = plain.renderWith (4800, {}, {}).left();
        const auto b = full.renderWith (4800, {}, std::vector<float> (4800, -1.0f)).left();
        float difference = 0.0f;

        for (size_t n = 0; n < a.size(); ++n)
            difference = std::max (difference, std::abs (a[n] - b[n]));

        INFO ("table " << table);
        CHECK (rms (a) > 0.05);
        CHECK (difference < 1.0e-5f);
    }
}

// A Noise node with some parameters set, rendered in one block (C1).
[[nodiscard]] static StereoBuffer renderNoise (std::initializer_list<std::pair<const char*, float>> settings,
                                               int numSamples, juce::uint64 identity = 0)
{
    auto node = NodeRegistry::builtin().create (nodetype::noise);
    REQUIRE (node != nullptr);
    node->prepare ({ sampleRate, numSamples });

    for (const auto& [id, value] : settings)
    {
        const auto index = node->descriptor().indexOfParam (id);
        REQUIRE (index >= 0);
        node->params().set (static_cast<size_t> (index), value);
    }

    node->setRandomIdentity (identity);
    StereoBuffer out (numSamples);
    std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
    ProcessContext context;
    context.numSamples = numSamples;
    context.audioOutputs = outputs;
    node->process (context);
    return out;
}

TEST_CASE ("Noise is white and within range, stereo or the same on both sides", "[noise][dsp]")
{
    const auto out = renderNoise ({ { "level", 0.0f } }, 48000);
    const auto& left = out.left();
    const auto [low, high] = std::ranges::minmax (left);
    double mean = 0.0;

    for (const auto value : left)
        mean += static_cast<double> (value);

    mean /= static_cast<double> (left.size());
    CHECK (low >= -1.0f);
    CHECK (high <= 1.0f);
    CHECK_THAT (mean, WithinAbs (0.0, 0.02));
    CHECK_THAT (rms (left), WithinAbs (1.0 / std::sqrt (3.0), 0.02)); // uniform in -1..1
    CHECK (out.left() != out.right());

    const auto mono = renderNoise ({ { "level", 0.0f }, { "stereo", 0.0f } }, 4800);
    CHECK (mono.left() == mono.right());

    // At its level: -12 dB is a quarter.
    CHECK_THAT (rms (renderNoise ({}, 48000).left()), WithinAbs (0.25 / std::sqrt (3.0), 0.01));
}

TEST_CASE ("Noise is the same on every play, until its seed changes or it is new per play", "[noise]")
{
    CHECK (renderNoise ({}, 256, 5).left() == renderNoise ({}, 256, 5).left());
    CHECK (renderNoise ({}, 256, 5).left() != renderNoise ({}, 256, 6).left());
    CHECK (renderNoise ({ { "seed", 3.0f } }, 256, 5).left() != renderNoise ({}, 256, 5).left());
    CHECK (renderNoise ({ { "newPerPlay", 1.0f } }, 256, 5).left()
           != renderNoise ({ { "newPerPlay", 1.0f } }, 256, 5).left());
}

TEST_CASE ("pink and brown noise fall 3 and 6 dB an octave", "[noise][dsp]")
{
    // From the octave above 300 Hz to the one above 4800 Hz, four octaves up.
    const auto fall = [] (float colour)
    {
        const auto out = renderNoise ({ { "colour", colour }, { "level", 0.0f } }, 48000).left();
        CHECK (std::ranges::all_of (out, [] (float x) { return std::abs (x) <= 1.5f; }));
        CHECK (rms (out) > 0.1);
        return octavePowerDb (out, 300.0) - octavePowerDb (out, 4800.0);
    };

    CHECK_THAT (fall (0.0f), WithinAbs (0.0, 1.5));  // white
    CHECK_THAT (fall (1.0f), WithinAbs (12.0, 2.0)); // pink
    CHECK_THAT (fall (2.0f), WithinAbs (24.0, 3.0)); // brown
}

TEST_CASE ("Ring Mod multiplies its inputs and mixes the product with A", "[oscillator][ringmod]")
{
    const auto ring = [] (float mix)
    {
        auto node = NodeRegistry::builtin().create (nodetype::ringMod);
        REQUIRE (node != nullptr);
        node->prepare ({ sampleRate, 48000 });
        node->params().set (0, mix);
        std::vector<float> a (4, 0.5f);
        std::vector<float> b (4, -0.4f);
        StereoBuffer out (4);
        std::array<AudioOutput, 1> outputs { AudioOutput { out.channels()[0], out.channels()[1] } };
        const std::array inputs { AudioInput { a.data(), a.data() }, AudioInput { b.data(), b.data() } };
        ProcessContext context;
        context.numSamples = 4;
        context.audioOutputs = outputs;
        context.audioInputs = inputs;
        node->process (context);
        return out.right()[3];
    };

    CHECK_THAT (ring (100.0f), WithinAbs (-0.2, 1.0e-6));
    CHECK_THAT (ring (0.0f), WithinAbs (0.5, 1.0e-6));
    CHECK_THAT (ring (50.0f), WithinAbs (0.15, 1.0e-6));
}
