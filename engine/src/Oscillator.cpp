#include "dawg/BuiltinNodes.h"
#include "dawg/CompiledEngine.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/PolyBlep.h"
#include "dawg/Random.h"
#include "dawg/Wavetable.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>

// The oscillator (docs/design/phase12-voice-scope.md, V3, V14): band-limited sine, triangle, saw and pulse, white
// noise, a drawn cycle and a wavetable, with up to eight detuned unison copies spread across the stereo field. It has
// no note input: its pitch is a parameter, which Note Expression's pitch signal drives at 100 % depth.
//
// The drawn cycle and the wavetable play from band-limited copies per octave that a worker thread builds
// (dawg/Wavetable.h; docs/design/voice-instrument-roadmap.md, A7). Quality renders at 2x or 4x and decimates with
// half-band filters, as the Filter does (A8); at 1x the classic waveforms stay on polyBLEP.

namespace dawg
{

namespace
{
constexpr double twoPi = juce::MathConstants<double>::twoPi;
constexpr size_t maxUnison = 8;
constexpr float toggleThreshold = 0.5f;

constexpr std::array<const char*, 7> waveformChoices { "Sine",  "Triangle", "Saw",      "Pulse",
                                                       "Noise", "Custom",   "Wavetable" };
constexpr std::array<const char*, 5> frameSizeChoices { "256", "512", "1024", "2048", "4096" };
constexpr std::array<const char*, 3> qualityChoices { "1x", "2x", "4x" };

enum class Waveform
{
    sine,
    triangle,
    saw,
    pulse,
    noise,
    custom,
    wavetable,
};

constexpr std::array<ParamInfo, 18> oscillatorParams { {
    { "waveform", "Waveform", 0.0f, 6.0f, 2.0f, ParamKind::choice, "", 0.0f, waveformChoices },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "coarse", "Coarse", -48.0f, 48.0f, 0.0f, ParamKind::integer, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "pulseWidth", "Pulse width", 1.0f, 99.0f, 50.0f, ParamKind::continuous, "%" },
    { "level", "Level", -60.0f, 0.0f, -12.0f, ParamKind::continuous, "dB" },
    { "unison", "Unison", 1.0f, static_cast<float> (maxUnison), 1.0f, ParamKind::integer },
    { "detune", "Detune", 0.0f, 100.0f, 20.0f, ParamKind::continuous, "ct" },
    { "spread", "Spread", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "phase", "Phase", 0.0f, 360.0f, 0.0f, ParamKind::continuous, "deg" },
    { "randomPhase", "Random phase", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "free", "Free phase", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "position", "Position", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "table", "Table", 0.0f, static_cast<float> (wavetable::builtinNames.size() - 1), 0.0f, ParamKind::choice, "",
      0.0f, wavetable::builtinNames },
    { "frameSize", "Frame size", 0.0f, 4.0f, 3.0f, ParamKind::choice, "", 0.0f, frameSizeChoices },
    { "quality", "Quality", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, qualityChoices },
} };

enum OscillatorParam : size_t
{
    waveformParam,
    pitchParam,
    coarseParam,
    fineParam,
    pulseWidthParam,
    levelParam,
    unisonParam,
    detuneParam,
    spreadParam,
    phaseParam,
    randomPhaseParam,
    freeParam,
    seedParam,
    newPerPlayParam,
    positionParam,
    tableParam,
    frameSizeParam,
    qualityParam,
};

constexpr std::array<PortInfo, 0> noInputs {};
constexpr auto oscillatorInputs = withModulationInputs (noInputs);
constexpr std::array<PortInfo, 1> stereoOutput { { { PortType::audio, "Audio" } } };

const NodeDescriptor oscillatorDescriptor { nodetype::oscillator, "Oscillator", oscillatorInputs,     stereoOutput,
                                            oscillatorParams,     true,         NodeCategory::utility };

using polyblep::blamp;
using polyblep::blep;

[[nodiscard]] double wrap (double phase) noexcept
{
    return phase - std::floor (phase);
}

[[nodiscard]] float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db / 20.0f);
}

class OscillatorNode final : public Node
{
public:
    OscillatorNode()
        : Node (oscillatorDescriptor)
    {
        for (size_t i = 0; i < m_oversamplers.size(); ++i)
            m_oversamplers[i] = std::make_unique<juce::dsp::Oversampling<float>> (
                2, i + 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_levelCoefficient = modulationSmoothingCoefficient (spec.sampleRate);
        m_started = false;
        m_snapLevel = true;

        for (auto& oversampler : m_oversamplers)
            oversampler->initProcessing (static_cast<size_t> (std::max (spec.maxBlockSize, 1)));
    }

    void reset() noexcept override
    {
        // A free-running oscillator keeps its phases; otherwise the next block starts at the phase parameter.
        if (params().get (freeParam) < toggleThreshold)
            m_started = false;

        m_snapLevel = true;

        for (auto& oversampler : m_oversamplers)
            (*oversampler).reset(); // the oversampler's state, not the pointer
    }

    void configure (const GraphNode& node) override
    {
        m_bypassed.store (node.bypassed);
        m_curve = node.modulationShape;
        m_hasFile = node.fileId != 0;
        requestTable();
    }

    void setAudioFile (std::shared_ptr<const AudioSource> source) override
    {
        m_source = std::move (source);
        requestTable();
    }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            juce::FloatVectorOperations::clear (out[0], context.numSamples);
            juce::FloatVectorOperations::clear (out[1], context.numSamples);
            return;
        }

        // The parameters are applied after prepare(), so the start phases are read on the first block.
        if (! m_started)
        {
            startPhases();
            m_started = true;
        }

        const auto unison = layout();
        const Signals signals { context.modulatedValues (pitchParam), context.modulatedValues (fineParam),
                                context.modulatedValues (pulseWidthParam), context.modulatedValues (levelParam),
                                context.modulatedValues (positionParam) };

        if (m_snapLevel)
        {
            m_level = dbToGain (signals.level != nullptr ? signals.level[0] : params().get (levelParam));
            m_snapLevel = false;
        }

        Shape shape;
        shape.waveform = static_cast<Waveform> (std::clamp (
            static_cast<int> (std::lround (params().get (waveformParam))), 0, static_cast<int> (Waveform::wavetable)));

        // The newest table, even while a plain waveform plays, so the one a switch back finds is current.
        const auto* table = m_tables->exchange.acquire();

        if (shape.waveform == Waveform::custom || shape.waveform == Waveform::wavetable)
            shape.table = table;

        // Oversampled, the copies render into the oversampler's buffer, which is then filtered back down (A8).
        const auto shift = oversamplingShift();

        if (shift != m_shift)
        {
            if (shift > 0)
                (*m_oversamplers[static_cast<size_t> (shift - 1)]).reset();

            m_shift = shift;
        }

        const auto factor = 1 << shift;
        const auto rate = m_sampleRate * static_cast<double> (factor);
        const auto count = static_cast<size_t> (context.numSamples);
        std::array<float*, 2> render { out[0], out[1] };
        juce::dsp::Oversampling<float>* oversampler = nullptr;

        if (shift > 0)
        {
            oversampler = m_oversamplers[static_cast<size_t> (shift - 1)].get();
            juce::FloatVectorOperations::clear (out[0], context.numSamples);
            juce::FloatVectorOperations::clear (out[1], context.numSamples);
            const std::array<const float*, 2> silence { out[0], out[1] };
            auto up = oversampler->processSamplesUp (juce::dsp::AudioBlock<const float> (silence.data(), 2, count));
            render = { up.getChannelPointer (0), up.getChannelPointer (1) };
        }

        // The pitch usually holds still for many samples (a note's pitch): its exponential, and the copies' phase
        // steps and table levels, are worked out again only when it changes.
        Recent pitch;
        std::array<double, maxUnison> steps {};
        std::array<int, maxUnison> levels {};

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto pitchValue = signals.pitch != nullptr ? signals.pitch[s] : params().get (pitchParam);
            const auto fineValue = signals.fine != nullptr ? signals.fine[s] : params().get (fineParam);

            if (pitch.changed (pitchValue, fineValue))
            {
                const auto frequency = frequencyOf (pitchValue, fineValue);

                for (size_t i = 0; i < unison.count; ++i)
                {
                    steps[i] = std::min (0.49, frequency * unison.ratios[i] / rate);
                    levels[i] = wavetable::levelFor (steps[i], rate);
                }
            }

            shape.width = std::clamp (
                static_cast<double> (signals.width != nullptr ? signals.width[s] : params().get (pulseWidthParam))
                    / 100.0,
                0.01, 0.99);
            shape.position = std::clamp (
                static_cast<double> (signals.position != nullptr ? signals.position[s] : params().get (positionParam))
                    / 100.0,
                0.0, 1.0);

            for (int j = 0; j < factor; ++j)
            {
                float left = 0.0f;
                float right = 0.0f;

                for (size_t i = 0; i < unison.count; ++i)
                {
                    const auto value = static_cast<float> (next (shape, m_phases[i], steps[i], levels[i]));
                    left += value * unison.gains[i][0];
                    right += value * unison.gains[i][1];
                }

                const auto index = static_cast<size_t> (s * factor + j);
                render[0][index] = left;
                render[1][index] = right;
            }
        }

        if (oversampler != nullptr)
        {
            const std::array<float*, 2> outputs { out[0], out[1] };
            juce::dsp::AudioBlock<float> down (outputs.data(), 2, count);
            oversampler->processSamplesDown (down);
        }

        // The level, after the decimation, at the base rate. An unmodulated level is worked out once.
        Recent level;

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto levelDb = signals.level != nullptr ? signals.level[s] : params().get (levelParam);

            if (level.changed (levelDb, 0.0f))
                m_levelGain = dbToGain (levelDb);

            m_level += (m_levelGain - m_level) * m_levelCoefficient;
            out[0][s] *= m_level;
            out[1][s] *= m_level;
        }
    }

private:
    // The per-sample modulated parameters, or nullptr where the parameter is not modulated.
    struct Signals
    {
        const float* pitch = nullptr;
        const float* fine = nullptr;
        const float* width = nullptr;
        const float* level = nullptr;
        const float* position = nullptr;
    };

    // What every copy plays at a sample.
    struct Shape
    {
        Waveform waveform = Waveform::saw;
        double width = 0.5;                      // the pulse's, 0.01 to 0.99
        double position = 0.0;                   // the wavetable's, 0 to 1
        const wavetable::Table* table = nullptr; // the drawn cycle's or the wavetable's, once built
    };

    // The unison copies for this block: each one's frequency ratio and stereo gains.
    struct Unison
    {
        size_t count = 1;
        std::array<double, maxUnison> ratios {};
        std::array<std::array<float, 2>, maxUnison> gains {};
    };

    // The oversampling Quality asks for, as a power of two. FM, sync and fold, when they come (phase C), raise it to
    // at least 2x whatever Quality says.
    [[nodiscard]] int oversamplingShift() const noexcept
    {
        return std::clamp (static_cast<int> (std::lround (params().get (qualityParam))), 0, 2);
    }

    // Asks the builder for the table the waveform plays: the drawn cycle for Custom, the file or the built-in for
    // Wavetable. Only a new recipe is sent, and the classic waveforms send none. Message thread.
    void requestTable()
    {
        const auto waveform = static_cast<int> (std::lround (params().get (waveformParam)));
        wavetable::Recipe recipe;

        if (waveform == static_cast<int> (Waveform::custom))
        {
            recipe.kind = wavetable::Kind::curve;
            recipe.curve = m_curve;
        }
        else if (waveform == static_cast<int> (Waveform::wavetable) && m_hasFile)
        {
            recipe.kind = wavetable::Kind::file;
            recipe.source = m_source;
            const auto size = std::clamp (static_cast<int> (std::lround (params().get (frameSizeParam))), 0,
                                          static_cast<int> (wavetable::fileFrameLengths.size()) - 1);
            recipe.fileFrameLength = wavetable::fileFrameLengths[static_cast<size_t> (size)];
        }
        else if (waveform == static_cast<int> (Waveform::wavetable))
        {
            recipe.kind = wavetable::Kind::builtin;
            recipe.builtin = static_cast<int> (std::lround (params().get (tableParam)));
        }
        else
        {
            return;
        }

        if (m_requested.has_value() && *m_requested == recipe)
            return;

        m_requested = recipe;
        wavetable::Builder::shared().request (m_tables, std::move (recipe));
    }

    [[nodiscard]] Unison layout() const noexcept
    {
        Unison result;
        result.count = static_cast<size_t> (
            std::clamp (static_cast<int> (std::lround (params().get (unisonParam))), 1, static_cast<int> (maxUnison)));
        const auto detune = static_cast<double> (params().get (detuneParam));
        const auto spread = params().get (spreadParam) / 100.0f;
        const auto normalise = 1.0f / std::sqrt (static_cast<float> (result.count));

        for (size_t i = 0; i < result.count; ++i)
        {
            // Spread evenly from -1 to 1 across the copies: detuned by half the detune each way, panned by the spread.
            const auto position =
                result.count > 1 ? 2.0 * static_cast<double> (i) / static_cast<double> (result.count - 1) - 1.0 : 0.0;
            result.ratios[i] = std::exp2 (position * detune / 2.0 / 1200.0);
            const auto pan = panGains (static_cast<float> (position) * spread);
            result.gains[i] = { pan[0] * normalise, pan[1] * normalise };
        }

        return result;
    }

    // Two values, and whether they differ from the last ones (to the bit: a NaN never repeats).
    class Recent
    {
    public:
        [[nodiscard]] bool changed (float a, float b) noexcept
        {
            const auto bits = std::array { std::bit_cast<std::uint32_t> (a), std::bit_cast<std::uint32_t> (b) };

            if (m_known && bits == m_bits && ! std::isnan (a) && ! std::isnan (b))
                return false;

            m_bits = bits;
            m_known = true;
            return true;
        }

    private:
        std::array<std::uint32_t, 2> m_bits {};
        bool m_known = false;
    };

    // The base frequency: the pitch relative to C4, plus coarse and fine tuning.
    [[nodiscard]] double frequencyOf (float pitchValue, float fineValue) const noexcept
    {
        const auto pitch = static_cast<double> (pitchValue);
        const auto fine = static_cast<double> (fineValue);
        const auto semitones =
            pitchSignalCentre + pitch + static_cast<double> (params().get (coarseParam)) + fine / 100.0;
        return 440.0 * std::exp2 ((semitones - 69.0) / 12.0);
    }

    // The copies start at the phase parameter, each further one offset by the golden ratio so they don't start in step.
    // Random phase moves each copy's start by up to a whole cycle, differently for every note, so unison copies don't
    // phase the same way at every attack. Free-running copies start at random phases. The random values, and the
    // noise, come from the node's seed (docs/design/voice-instrument-roadmap.md, A3): a note gets the same ones on every
    // play, unless the node is set to new ones per play.
    void startPhases() noexcept
    {
        constexpr double golden = 0.6180339887498949;
        const auto free = params().get (freeParam) >= toggleThreshold;
        const auto start = static_cast<double> (params().get (phaseParam)) / 360.0;
        const auto randomness = std::clamp (static_cast<double> (params().get (randomPhaseParam)) / 100.0, 0.0, 1.0);
        const auto own = params().get (newPerPlayParam) >= toggleThreshold
                             ? freshSeed()
                             : static_cast<juce::uint64> (params().get (seedParam));
        const auto seed = randomSeed (own);
        Random phases { seed };
        m_noise.seed (mixSeed (seed, noiseStream));

        for (size_t i = 0; i < m_phases.size(); ++i)
        {
            const auto value = static_cast<double> (phases.unit());
            m_phases[i] = free ? value : wrap (start + golden * static_cast<double> (i) + randomness * value);
        }
    }

    // One sample of a waveform at a phase, advancing the phase by dt; the drawn cycle and the wavetable play at a
    // table level.
    [[nodiscard]] double next (const Shape& shape, double& phase, double dt, int level) noexcept
    {
        const auto t = phase;
        const auto width = shape.width;
        phase = wrap (phase + dt);

        switch (shape.waveform)
        {
            case Waveform::sine:
                return std::sin (twoPi * t);

            case Waveform::triangle:
                // 1 - 4 |t - 0.5| has corners at 0 (the slope rises by 8 dt a sample) and at 0.5 (it falls by as much).
                return 1.0 - 4.0 * std::abs (t - 0.5) + 8.0 * dt * (blamp (t, dt) - blamp (wrap (t + 0.5), dt));

            case Waveform::saw:
                return 2.0 * t - 1.0 - blep (t, dt);

            case Waveform::pulse:
                return (t < width ? 1.0 : -1.0) + blep (t, dt) - blep (wrap (t - width), dt);

            case Waveform::noise:
                return static_cast<double> (m_noise.bipolar());

            case Waveform::custom:
            case Waveform::wavetable:
                return shape.table != nullptr
                           ? static_cast<double> (wavetable::read (*shape.table, level, shape.position, t))
                           : 0.0;
        }

        return 0.0;
    }

    // Separates the noise's sequence from the phases'.
    static constexpr juce::uint64 noiseStream = 1;

    double m_sampleRate = 48000.0;
    std::array<double, maxUnison> m_phases {};
    Random m_noise;
    float m_level = 0.0f;
    float m_levelGain = 0.0f; // the level's gain, worked out in process()
    float m_levelCoefficient = 1.0f;
    bool m_started = false;   // whether the phases have been set from the parameters
    bool m_snapLevel = false; // whether the level jumps to its value on the next block
    std::atomic<bool> m_bypassed { false };

    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 2> m_oversamplers; // 2x and 4x
    int m_shift = 0; // the oversampling the last block ran at, as a power of two

    // The tables (A7). The audio thread only reads m_tables->exchange; the rest is the message thread's.
    std::shared_ptr<wavetable::Inbox> m_tables = std::make_shared<wavetable::Inbox>();
    std::optional<wavetable::Recipe> m_requested;
    std::shared_ptr<const AudioSource> m_source;
    Curve m_curve;
    bool m_hasFile = false;
};
} // namespace

void registerOscillator (NodeRegistry& registry)
{
    registry.add (oscillatorDescriptor, [] { return std::make_unique<OscillatorNode>(); });
}

} // namespace dawg
