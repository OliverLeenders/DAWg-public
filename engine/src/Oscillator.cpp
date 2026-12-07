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
#include <utility>

// The oscillator (docs/design/phase12-voice-scope.md, V3, V14): band-limited sine, triangle, saw and pulse, white,
// pink and brown noise, a drawn cycle and a wavetable, with up to eight detuned unison copies spread across the stereo
// field. It has no note input: its pitch is a parameter, which Note Expression's pitch signal drives at 100 % depth.
//
// The drawn cycle and the wavetable play from band-limited copies per octave that a worker thread builds
// (dawg/Wavetable.h; docs/design/voice-instrument-roadmap.md, A7). Quality renders at 2x or 4x and decimates with
// half-band filters, as the Filter does (A8); at 1x the classic waveforms stay on polyBLEP.
//
// Two audio inputs (C2, C3): FM moves the phase each copy is read at by the input times FM amount, which is linear
// through-zero FM as FM synths do it (phase modulation), and Feedback does the same with the copy's own last output.
// A rising zero crossing on Sync restarts every copy at its start phase, with a polyBLEP correction for the step it
// makes. Once either input carries a signal, or Feedback is up, the copies render at least at 2x until the next reset.
//
// Shaping (C7): Phase distortion bends the phase each copy is read at, as Casio's phase distortion does, and Fold sends
// each copy through a sine wavefolder. Both add harmonics, so they too make the copies render at least at 2x.

namespace dawg
{

namespace
{
constexpr double twoPi = juce::MathConstants<double>::twoPi;
constexpr size_t maxUnison = 8;
constexpr float toggleThreshold = 0.5f;

constexpr std::array<const char*, 9> waveformChoices { "Sine",   "Triangle",  "Saw",  "Pulse", "Noise",
                                                       "Custom", "Wavetable", "Pink", "Brown" };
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
    pink,
    brown,
};

constexpr std::array<ParamInfo, 22> oscillatorParams { {
    { "waveform", "Waveform", 0.0f, static_cast<float> (waveformChoices.size() - 1), 2.0f, ParamKind::choice, "", 0.0f,
      waveformChoices },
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
    { "fmAmount", "FM amount", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "feedback", "Feedback", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "fold", "Fold", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "phaseDistortion", "Phase distortion", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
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
    fmAmountParam,
    feedbackParam,
    foldParam,
    phaseDistortionParam,
};

// The phase offset, in cycles, that an FM input of 1 at 100 % moves a copy by (a modulation index of 4 pi), and that
// Feedback at 100 % moves it by at its own full level (pi, beyond which a sine turns to noise).
constexpr double fmCycles = 2.0;
constexpr double feedbackCycles = 0.5;

// Fold at 100 % drives the folder eight times as hard as at its start (C7), and is fully wet from 25 % on.
constexpr double foldGainRange = 7.0;
constexpr double foldWetRate = 4.0;

// Phase distortion at 100 % reads the first half of the cycle in 2 % of it (C7).
constexpr double kneeRange = 0.48;

constexpr std::array<PortInfo, 2> fmAndSyncInputs { {
    { PortType::audio, "FM" },
    { PortType::audio, "Sync" },
} };

enum OscillatorInput : size_t
{
    fmInput,
    syncInput,
};

constexpr auto oscillatorInputs = withModulationInputs (fmAndSyncInputs);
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
        m_modulated = false;
        m_lastFm = 0.0f;
        m_lastSync = 0.0f;
        m_feedback = {};
        m_lastValues = {};
        m_noises = {};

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
        const Signals signals { context.modulatedValues (pitchParam),          context.modulatedValues (fineParam),
                                context.modulatedValues (pulseWidthParam),     context.modulatedValues (levelParam),
                                context.modulatedValues (positionParam),       context.modulatedValues (fmAmountParam),
                                context.modulatedValues (feedbackParam),       context.modulatedValues (foldParam),
                                context.modulatedValues (phaseDistortionParam) };
        const auto* fm = inputOf (context, fmInput);
        const auto* sync = inputOf (context, syncInput);
        noteModulation (context.numSamples, signals, fm, sync);

        if (m_snapLevel)
        {
            m_level = dbToGain (signals.level != nullptr ? signals.level[0] : params().get (levelParam));
            m_snapLevel = false;
        }

        Shape shape;
        shape.waveform = static_cast<Waveform> (std::clamp (
            static_cast<int> (std::lround (params().get (waveformParam))), 0, static_cast<int> (Waveform::brown)));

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

            const auto fmDepth =
                fmCycles
                * static_cast<double> (signals.fmAmount != nullptr ? signals.fmAmount[s] : params().get (fmAmountParam))
                / 100.0;
            const auto feedbackDepth =
                feedbackCycles
                * static_cast<double> (signals.feedback != nullptr ? signals.feedback[s] : params().get (feedbackParam))
                / 100.0;

            const auto foldAmount = std::clamp (
                static_cast<double> (signals.fold != nullptr ? signals.fold[s] : params().get (foldParam)) / 100.0, 0.0,
                1.0);
            const auto knee = 0.5
                              - kneeRange
                                    * std::clamp (static_cast<double> (signals.distortion != nullptr
                                                                           ? signals.distortion[s]
                                                                           : params().get (phaseDistortionParam))
                                                      / 100.0,
                                                  0.0, 1.0);

            // The FM input, at this rate: a straight line from the last base-rate sample to this one.
            const auto fmFrom = m_lastFm;
            const auto fmTo = fm != nullptr ? fm[s] : 0.0f;
            m_lastFm = fmTo;

            // A rising zero crossing on Sync: the subsample after it, and how far into the interval before that it lies.
            const auto reset = syncReset (sync != nullptr ? sync[s] : 0.0f, factor);

            for (int j = 0; j < factor; ++j)
            {
                const auto fmValue = static_cast<double> (
                    fmFrom + (fmTo - fmFrom) * static_cast<float> (j + 1) / static_cast<float> (factor));
                const auto index = static_cast<size_t> (s * factor + j);
                const auto resetHere = reset.has_value() && reset->first == j;
                float left = 0.0f;
                float right = 0.0f;

                for (size_t i = 0; i < unison.count; ++i)
                {
                    const auto offset = fmDepth * fmValue + feedbackDepth * m_feedback[i];
                    double value = 0.0;

                    if (resetHere)
                    {
                        // The copy restarts within the interval: it would have read `before` at that instant and
                        // reads `after` there now. Its naive value carries on from the start, and polyBLEP rounds
                        // the step off here and in the subsample before.
                        const auto fraction = reset->second;
                        const auto before =
                            naive (shape, distort (wrap (m_phases[i] + fraction * steps[i] + offset), knee), levels[i]);
                        const auto after = naive (shape, distort (wrap (m_starts[i] + offset), knee), levels[i]);
                        const auto jump = isNoise (shape.waveform) ? 0.0 : after - before;
                        m_phases[i] = wrap (m_starts[i] + (1.0 - fraction) * steps[i]);
                        const auto t = distort (wrap (m_phases[i] + offset), knee);
                        const auto x = 1.0 - fraction; // samples since the step
                        value = (isNoise (shape.waveform) ? sample (shape, t, steps[i], levels[i], i)
                                                          : naive (shape, t, levels[i]))
                                + jump / 2.0 * (x + x - x * x - 1.0);

                        if (index > 0)
                        {
                            const auto y = -fraction; // the step, seen from the subsample before
                            const auto earlier = static_cast<float> (jump / 2.0 * (y * y + y + y + 1.0));
                            render[0][index - 1] += earlier * unison.gains[i][0];
                            render[1][index - 1] += earlier * unison.gains[i][1];
                        }

                        m_reads[i] = t;
                        m_phases[i] = wrap (m_phases[i] + steps[i]);
                    }
                    else
                    {
                        // Phase modulation and distortion: the copy is read away from its phase. The polyBLEP
                        // corrections then need how far the read point moved, which may be backwards (through zero).
                        const auto t = distort (wrap (m_phases[i] + offset), knee);
                        auto dt = steps[i];

                        if (offset != 0.0 || knee < 0.5 || m_reads[i] != m_phases[i])
                        {
                            auto moved = t - m_reads[i];
                            moved -= std::round (moved);
                            dt = std::clamp (std::abs (moved), 1.0e-9, 0.49);
                        }

                        value = sample (shape, t, dt, levels[i], i);
                        m_reads[i] = t;
                        m_phases[i] = wrap (m_phases[i] + steps[i]);
                    }

                    value = fold (value, foldAmount);

                    // Feedback reads the average of the last two outputs, which keeps it from ringing at Nyquist.
                    m_feedback[i] = 0.5 * (value + m_lastValues[i]);
                    m_lastValues[i] = value;

                    left += static_cast<float> (value) * unison.gains[i][0];
                    right += static_cast<float> (value) * unison.gains[i][1];
                }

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
        const float* fmAmount = nullptr;
        const float* feedback = nullptr;
        const float* fold = nullptr;
        const float* distortion = nullptr;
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

    // The oversampling Quality asks for, as a power of two: at least 2x once FM, Feedback, Sync, Fold or Phase
    // distortion is in use (C2, C3, C7).
    [[nodiscard]] int oversamplingShift() const noexcept
    {
        const auto quality = std::clamp (static_cast<int> (std::lround (params().get (qualityParam))), 0, 2);
        return m_modulated ? std::max (quality, 1) : quality;
    }

    // An audio input's left channel, or nullptr when the node has no such input.
    [[nodiscard]] static const float* inputOf (const ProcessContext& context, size_t port) noexcept
    {
        return port < context.audioInputs.size() ? context.audioInputs[port][0] : nullptr;
    }

    // Notes whether FM, Feedback, Sync or shaping is in use this block. Once they are, they stay so until the next reset, so the
    // oversampling doesn't switch in and out while a note plays.
    void noteModulation (int numSamples, const Signals& signals, const float* fm, const float* sync) noexcept
    {
        if (m_modulated)
            return;

        const auto any = [numSamples] (const float* values)
        { return values != nullptr && std::any_of (values, values + numSamples, [] (float x) { return x != 0.0f; }); };
        const auto fmOn = any (signals.fmAmount) || params().get (fmAmountParam) > 0.0f;
        const auto feedbackOn = any (signals.feedback) || params().get (feedbackParam) > 0.0f;
        const auto shapingOn = any (signals.fold) || params().get (foldParam) > 0.0f || any (signals.distortion)
                               || params().get (phaseDistortionParam) > 0.0f;
        m_modulated = (fmOn && any (fm)) || feedbackOn || any (sync) || shapingOn;
    }

    // A rising zero crossing on Sync between the last base-rate sample and this one: the subsample (0..factor - 1)
    // that follows it, and how far into the interval before that subsample it lies (0..1). Each base-rate sample
    // stands for the last of its subsamples, and the input is taken as a straight line between them.
    [[nodiscard]] std::optional<std::pair<int, double>> syncReset (float value, int factor) noexcept
    {
        const auto from = m_lastSync;
        m_lastSync = value;

        if (! (from <= 0.0f && value > 0.0f))
            return std::nullopt;

        const auto crossing = static_cast<double> (from / (from - value)); // 0..1 across the base-rate interval
        const auto at = -1.0 + crossing * static_cast<double> (factor);    // in subsamples, from the first
        const auto before = std::floor (at);

        // Exactly on this sample: the step lies at the end of the last subsample's interval.
        if (static_cast<int> (before) + 1 >= factor)
            return std::pair { factor - 1, 1.0 };

        return std::pair { static_cast<int> (before) + 1, at - before };
    }

    // Phase distortion (C7): the first half of the cycle is read in the part of it up to `knee`, the second half in
    // the rest, so a sine leans towards a saw. A knee of 0.5 leaves the phase as it is.
    [[nodiscard]] static double distort (double t, double knee) noexcept
    {
        if (knee >= 0.5)
            return t;

        return t < knee ? 0.5 * t / knee : 0.5 + 0.5 * (t - knee) / (1.0 - knee);
    }

    // The sine wavefolder (C7): sin(pi/2 g x), whose drive g rises from 1 to 8 with the amount, mixed in over the
    // first quarter of the amount so turning it up from 0 doesn't jump. 0 leaves the value as it is.
    [[nodiscard]] static double fold (double x, double amount) noexcept
    {
        if (amount <= 0.0)
            return x;

        const auto drive = 1.0 + foldGainRange * amount;
        const auto wet = std::min (1.0, foldWetRate * amount);
        return x + (std::sin (juce::MathConstants<double>::halfPi * drive * x) - x) * wet;
    }

    [[nodiscard]] static bool isNoise (Waveform waveform) noexcept
    {
        return waveform == Waveform::noise || waveform == Waveform::pink || waveform == Waveform::brown;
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
            m_starts[i] = m_phases[i];
            m_reads[i] = m_phases[i];
        }
    }

    // A waveform's value at a phase, without band-limiting: what a sync step is measured on.
    [[nodiscard]] static double naive (const Shape& shape, double t, int level) noexcept
    {
        switch (shape.waveform)
        {
            case Waveform::sine:
                return std::sin (twoPi * t);

            case Waveform::triangle:
                return 1.0 - 4.0 * std::abs (t - 0.5);

            case Waveform::saw:
                return 2.0 * t - 1.0;

            case Waveform::pulse:
                return t < shape.width ? 1.0 : -1.0;

            case Waveform::custom:
            case Waveform::wavetable:
                return shape.table != nullptr
                           ? static_cast<double> (wavetable::read (*shape.table, level, shape.position, t))
                           : 0.0;

            case Waveform::noise:
            case Waveform::pink:
            case Waveform::brown:
                return 0.0;
        }

        return 0.0;
    }

    // One sample of copy `copy`'s waveform at a phase whose read point moves by dt a sample; the drawn cycle and the
    // wavetable play at a table level.
    [[nodiscard]] double sample (const Shape& shape, double t, double dt, int level, size_t copy) noexcept
    {
        const auto width = shape.width;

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

            case Waveform::pink:
                return m_noises[copy].pink (static_cast<double> (m_noise.bipolar()));

            case Waveform::brown:
                return m_noises[copy].brown (static_cast<double> (m_noise.bipolar()));

            case Waveform::custom:
            case Waveform::wavetable:
                return naive (shape, t, level);
        }

        return 0.0;
    }

    // A copy's coloured noise (C1), filtered from white: pink by Paul Kellet's filter bank, falling 3 dB an octave,
    // and brown by a leaky integrator, 6 dB an octave. Both are scaled to about the white noise's level.
    struct NoiseFilters
    {
        std::array<double, 7> pinkState {};
        double brownState = 0.0;

        [[nodiscard]] double pink (double white) noexcept
        {
            auto& b = pinkState;
            b[0] = 0.99886 * b[0] + white * 0.0555179;
            b[1] = 0.99332 * b[1] + white * 0.0750759;
            b[2] = 0.96900 * b[2] + white * 0.1538520;
            b[3] = 0.86650 * b[3] + white * 0.3104856;
            b[4] = 0.55000 * b[4] + white * 0.5329522;
            b[5] = -0.7616 * b[5] - white * 0.0168980;
            const auto out = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + white * 0.5362;
            b[6] = white * 0.115926;
            return out * 0.2;
        }

        [[nodiscard]] double brown (double white) noexcept
        {
            brownState = (brownState + 0.02 * white) / 1.02;
            return brownState * 3.5;
        }
    };

    // Separates the noise's sequence from the phases'.
    static constexpr juce::uint64 noiseStream = 1;

    double m_sampleRate = 48000.0;
    std::array<double, maxUnison> m_phases {};
    std::array<double, maxUnison> m_starts {};     // where each copy started, which Sync restarts it at (C3)
    std::array<double, maxUnison> m_reads {};      // where each copy was last read, phase modulation included (C2)
    std::array<double, maxUnison> m_feedback {};   // each copy's feedback signal: its last two outputs' average
    std::array<double, maxUnison> m_lastValues {}; // and its last output
    std::array<NoiseFilters, maxUnison> m_noises {};
    float m_lastFm = 0.0f;    // the FM input's last base-rate sample
    float m_lastSync = 0.0f;  // and the Sync input's
    bool m_modulated = false; // FM, Feedback, Sync or shaping has been in use since the last reset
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
