#include "TestUtils.h"
#include "dawg/AudioSource.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Wavetable.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <complex>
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
    }

    // Hands the node its model state, as a compilation does, and waits for the table it asks for (A7).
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

    std::unique_ptr<Node> node;
};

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

    Oscillator plain ({ { "waveform", 0.0f } });
    CHECK_THAT (frequencyOf (plain.render (second).left()), WithinAbs (middleC, 1.0));

    Oscillator tuned ({ { "waveform", 0.0f }, { "coarse", 12.0f }, { "fine", 50.0f } });
    CHECK_THAT (frequencyOf (tuned.render (second).left()), WithinAbs (middleC * 2.0 * std::exp2 (0.5 / 12.0), 1.0));

    // The modulated pitch replaces the parameter: 9 semitones above C4 is A4.
    Oscillator modulated ({ { "waveform", 0.0f }, { "pitch", -24.0f } });
    CHECK_THAT (frequencyOf (modulated.render (second, 9.0f).left()), WithinAbs (440.0, 1.0));
}

TEST_CASE ("the oscillator's waveforms are band-limited", "[oscillator][dsp]")
{
    // The fundamental on a whole bin of a 4800-sample window, so the harmonics fall on whole bins and their aliases
    // between them: 430 Hz and 1730 Hz. The limits measure all alias energy against all harmonic energy. A naive saw
    // has -13 dB at 1730 Hz; polyBLEP measured -35 dB (saw) to -73 dB (triangle) at 430 Hz and -28 dB to -55 dB at
    // 1730 Hz.
    constexpr size_t length = 4800;
    const std::vector<std::pair<const char*, std::vector<std::pair<const char*, float>>>> cases {
        { "triangle", { { "waveform", 1.0f } } },
        { "saw", { { "waveform", 2.0f } } },
        { "square", { { "waveform", 3.0f } } },
        { "pulse 25 %", { { "waveform", 3.0f }, { "pulseWidth", 25.0f } } },
    };

    for (const auto& [bin, limit] : { std::pair<size_t, double> { 43, -32.0 }, { 173, -25.0 } })
    {
        const auto pitch = pitchOf (sampleRate * static_cast<double> (bin) / static_cast<double> (length));

        for (const auto& [name, settings] : cases)
        {
            Oscillator oscillator ({});

            for (const auto& [id, value] : settings)
                oscillator.node->params().set (static_cast<size_t> (oscillator.node->descriptor().indexOfParam (id)),
                                               value);

            const auto out = oscillator.render (static_cast<int> (length), pitch);
            const auto db = aliasingDb (out.left(), length, bin);
            INFO (name << " at bin " << bin << ": aliasing " << db << " dB");
            CHECK (db < limit);
        }
    }
}

TEST_CASE ("unison copies are detuned and spread across the stereo field", "[oscillator][dsp]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    // Two copies, 100 cents apart, panned hard left and right: each side plays one.
    Oscillator wide ({ { "waveform", 0.0f }, { "unison", 2.0f }, { "detune", 100.0f }, { "spread", 100.0f } });
    const auto out = wide.render (second);
    CHECK_THAT (frequencyOf (out.left()), WithinAbs (middleC * std::exp2 (-0.5 / 12.0), 1.0));
    CHECK_THAT (frequencyOf (out.right()), WithinAbs (middleC * std::exp2 (0.5 / 12.0), 1.0));

    // Without spread both sides are the same mix, at the level of one copy (equal power).
    Oscillator centred ({ { "waveform", 0.0f }, { "unison", 4.0f }, { "spread", 0.0f }, { "level", 0.0f } });
    const auto mono = centred.render (second);
    CHECK (mono.left() == mono.right());
    CHECK_THAT (rms (mono.left()), WithinAbs (std::sqrt (0.5), 0.15));
}

TEST_CASE ("the oscillator's noise is white and within range", "[oscillator][dsp]")
{
    Oscillator noise ({ { "waveform", 4.0f }, { "level", 0.0f } });
    const auto out = noise.render (48000).left();
    const auto [low, high] = std::ranges::minmax (out);
    double mean = 0.0;

    for (const auto value : out)
        mean += static_cast<double> (value);

    mean /= static_cast<double> (out.size());
    CHECK (low >= -1.0f);
    CHECK (high <= 1.0f);
    CHECK_THAT (mean, WithinAbs (0.0, 0.02));
    CHECK_THAT (rms (out), WithinAbs (1.0 / std::sqrt (3.0), 0.02)); // uniform in -1..1
}

TEST_CASE ("random phase starts each note's unison copies at new phases, the same on every play", "[oscillator]")
{
    // Starts are the first block and each reset (a new note in a voice slot). Notes 1, 2, 3 play in turn.
    const auto starts = [] (float randomPhase, std::initializer_list<std::pair<const char*, float>> more = {})
    {
        Oscillator osc ({ { "waveform", 0.0f }, { "unison", 4.0f }, { "randomPhase", randomPhase } });

        for (const auto& [id, value] : more)
            osc.node->params().set (static_cast<size_t> (osc.node->descriptor().indexOfParam (id)), value);

        osc.node->setRandomIdentity (42);
        std::vector<std::vector<float>> result;

        for (ObjectId note = 1; note <= 3; ++note)
        {
            osc.node->seedForNote (note);
            osc.node->reset();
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
    const Oscillator first ({ { "waveform", 0.0f }, { "randomPhase", 100.0f } });
    const Oscillator second ({ { "waveform", 0.0f }, { "randomPhase", 100.0f } });
    first.node->setRandomIdentity (1);
    second.node->setRandomIdentity (2);
    CHECK (first.render (64).left() != second.render (64).left());
}

TEST_CASE ("a custom waveform plays its drawn cycle, band-limited", "[oscillator][dsp][wavetable]")
{
    constexpr int second = static_cast<int> (sampleRate);
    const auto middleC = 440.0 * std::exp2 (-9.0 / 12.0);

    // No curve is a sine, like the LFO's.
    Oscillator sine ({ { "waveform", 5.0f }, { "level", 0.0f } });
    sine.configure();
    const auto plain = sine.render (second);
    CHECK_THAT (frequencyOf (plain.left()), WithinAbs (middleC, 1.0));
    CHECK_THAT (rms (plain.left()), WithinAbs (std::sqrt (0.5), 0.01));

    // A drawn ramp is a saw: what folds back below 18 kHz stays well under the harmonics, at both test pitches of
    // the classic waveforms (A7's levels leave the folds above 18 kHz).
    constexpr size_t length = 4800;
    const Curve ramp { { 0, -1.0 }, { modulationShapeTicks - 1, 1.0 }, { modulationShapeTicks, -1.0 } };

    for (const size_t bin : { 43U, 173U })
    {
        Oscillator saw ({ { "waveform", 5.0f } });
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

    // Basic: a sine at the start, a square at the end, louder.
    Oscillator start ({ { "waveform", 6.0f }, { "table", 0.0f }, { "position", 0.0f } });
    start.configure();
    const auto sine = start.render (second);
    CHECK_THAT (frequencyOf (sine.left()), WithinAbs (middleC, 1.0));

    Oscillator end ({ { "waveform", 6.0f }, { "table", 0.0f }, { "position", 100.0f } });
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

    Oscillator file ({ { "waveform", 6.0f }, { "position", 50.0f }, { "level", 0.0f } });
    file.configure ({}, AudioSource::fromBuffer (std::move (buffer), sampleRate));
    CHECK (rms (file.render (second).left()) < 1.0e-4);

    file.set ("position", 0.0f);
    CHECK_THAT (rms (file.render (second).left()), WithinAbs (std::sqrt (0.5), 0.01));
}

TEST_CASE ("Quality oversamples the oscillator, cutting what aliasing polyBLEP leaves", "[oscillator][dsp]")
{
    // The saw at 1730 Hz, as in the band-limiting test, counting what folds back below 18 kHz: polyBLEP alone measured
    // -38 dB there, 2x -59 dB and 4x -78 dB.
    constexpr size_t length = 4800;
    constexpr size_t bin = 173;
    const auto pitch = pitchOf (sampleRate * static_cast<double> (bin) / static_cast<double> (length));
    std::array<double, 3> measured {};

    for (size_t quality = 0; quality < measured.size(); ++quality)
    {
        Oscillator saw ({ { "waveform", 2.0f }, { "quality", static_cast<float> (quality) } });

        // Past the half-band filters' settling.
        std::ignore = saw.render (static_cast<int> (length), pitch);
        const auto out = saw.render (static_cast<int> (length), pitch);
        measured[quality] = aliasingDb (out.left(), length, bin, 18000 * length / static_cast<size_t> (sampleRate));
        INFO ("quality " << quality << ": aliasing " << measured[quality] << " dB");
        CHECK_THAT (frequencyOf (saw.render (static_cast<int> (sampleRate), pitch).left()),
                    WithinAbs (sampleRate * static_cast<double> (bin) / static_cast<double> (length), 1.0));
    }

    INFO ("1x " << measured[0] << " dB, 2x " << measured[1] << " dB, 4x " << measured[2] << " dB");
    CHECK (measured[1] < measured[0] - 15.0);
    CHECK (measured[2] < measured[1] - 12.0);
}
