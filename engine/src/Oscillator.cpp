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
#include <vector>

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
//
// Without any of these, each copy renders in a plain loop of its own. With them, the copies render four at a time in
// SIMD lanes (docs/design/voice-instrument-roadmap.md, section 7).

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

// Without SSE4.1, std::floor is a library call; a truncation to an integer is one instruction. Phases stay far inside
// the integer range.
[[nodiscard]] double wrap (double phase) noexcept
{
    auto whole = static_cast<double> (static_cast<std::int64_t> (phase));

    if (whole > phase)
        whole -= 1.0;

    return phase - whole;
}

// sin(2 pi c), for c in cycles: reduced to a quarter cycle, then a Taylor series to the 15th power, within 1e-11 of
// std::sin, which is a library call several times slower.
[[nodiscard]] double sineOfCycles (double c) noexcept
{
    auto r = wrap (c + 0.5) - 0.5; // -0.5..0.5

    if (r > 0.25)
        r = 0.5 - r;
    else if (r < -0.25)
        r = -0.5 - r;

    const auto x = twoPi * r; // -pi/2..pi/2
    const auto x2 = x * x;
    // The coefficients are (-1)^n / (2n + 1)!.
    auto sum = -7.6471637318198164759e-13;
    sum = sum * x2 + 1.6059043836821614599e-10;
    sum = sum * x2 - 2.5052108385441718775e-8;
    sum = sum * x2 + 2.7557319223985890653e-6;
    sum = sum * x2 - 1.9841269841269841270e-4;
    sum = sum * x2 + 8.3333333333333333333e-3;
    sum = sum * x2 - 1.6666666666666666667e-1;
    sum = sum * x2 + 1.0;
    return x * sum;
}

// Four unison copies at once (the full path's copies, docs/design/voice-instrument-roadmap.md, section 7): SSE on Intel,
// NEON on ARM. The phases themselves stay double, as a float phase would drift from the plain path's.
using Lanes = juce::dsp::SIMDRegister<float>;
using LaneMask = Lanes::vMaskType;
constexpr size_t laneCount = Lanes::size();
static_assert (laneCount == 4);

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE splat (float value) noexcept
{
    return Lanes::expand (value);
}

// `a` where `mask` is set, else `b`.
[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE select (LaneMask mask, Lanes a, Lanes b) noexcept
{
    return (a & mask) + (b & ~mask);
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE divide (Lanes a, Lanes b) noexcept
{
#if JUCE_INTEL
    return Lanes::fromNative (_mm_div_ps (a.value, b.value));
#elif JUCE_ARM && JUCE_64BIT
    return Lanes::fromNative (vdivq_f32 (a.value, b.value));
#else
    Lanes result;

    for (size_t k = 0; k < laneCount; ++k)
        result.set (k, a.get (k) / b.get (k));

    return result;
#endif
}

// Four phases, in float, then each moved on by its step and wrapped (a step is below half a cycle, so one subtraction
// does), in double, in place. Kept in registers: putting the doubles together into floats through memory stalls.
[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE advance (double* phases, const double* steps) noexcept
{
#if JUCE_INTEL
    auto low = _mm_load_pd (phases);
    auto high = _mm_load_pd (phases + 2);
    const auto now = Lanes::fromNative (_mm_movelh_ps (_mm_cvtpd_ps (low), _mm_cvtpd_ps (high)));
    const auto one = _mm_set1_pd (1.0);
    low = _mm_add_pd (low, _mm_load_pd (steps));
    high = _mm_add_pd (high, _mm_load_pd (steps + 2));
    _mm_store_pd (phases, _mm_sub_pd (low, _mm_and_pd (_mm_cmpge_pd (low, one), one)));
    _mm_store_pd (phases + 2, _mm_sub_pd (high, _mm_and_pd (_mm_cmpge_pd (high, one), one)));
    return now;
#elif JUCE_ARM && JUCE_64BIT
    auto low = vld1q_f64 (phases);
    auto high = vld1q_f64 (phases + 2);
    const auto now = Lanes::fromNative (vcombine_f32 (vcvt_f32_f64 (low), vcvt_f32_f64 (high)));
    const auto one = vdupq_n_f64 (1.0);
    const auto wrapped = [&one] (float64x2_t x)
    { return vsubq_f64 (x, vreinterpretq_f64_u64 (vandq_u64 (vcgeq_f64 (x, one), vreinterpretq_u64_f64 (one)))); };
    vst1q_f64 (phases, wrapped (vaddq_f64 (low, vld1q_f64 (steps))));
    vst1q_f64 (phases + 2, wrapped (vaddq_f64 (high, vld1q_f64 (steps + 2))));
    return now;
#else
    Lanes now;

    for (size_t k = 0; k < laneCount; ++k)
    {
        now.set (k, static_cast<float> (phases[k]));
        phases[k] += steps[k];

        if (phases[k] >= 1.0)
            phases[k] -= 1.0;
    }

    return now;
#endif
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE floorOf (Lanes x) noexcept
{
    const auto whole = Lanes::truncate (x);
    return whole - (splat (1.0f) & Lanes::greaterThan (whole, x));
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE wrap (Lanes phase) noexcept
{
    return phase - floorOf (phase);
}

// sineOfCycles() in float: a Taylor series to the 11th power, within 1e-7.
[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE sineOfCycles (Lanes c) noexcept
{
    auto r = wrap (c + splat (0.5f)) - splat (0.5f);
    r = select (Lanes::greaterThan (r, splat (0.25f)), splat (0.5f) - r, r);
    r = select (Lanes::lessThan (r, splat (-0.25f)), splat (-0.5f) - r, r);
    const auto x = r * static_cast<float> (twoPi);
    const auto x2 = x * x;
    auto sum = splat (-2.5052108e-8f);
    sum = sum * x2 + splat (2.7557319e-6f);
    sum = sum * x2 + splat (-1.9841270e-4f);
    sum = sum * x2 + splat (8.3333333e-3f);
    sum = sum * x2 + splat (-1.6666667e-1f);
    sum = sum * x2 + splat (1.0f);
    return x * sum;
}

// polyblep::blep() and blamp(). Most samples have no lane within dt of the step, and skip the division.
[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE blep (Lanes t, Lanes dt) noexcept
{
    const auto one = splat (1.0f);
    const auto atStart = Lanes::lessThan (t, dt);
    const auto atEnd = Lanes::greaterThan (t, one - dt);

    if ((atStart | atEnd) == 0u)
        return splat (0.0f);

    const auto perDt = divide (one, dt);
    const auto low = t * perDt;
    const auto high = (t - one) * perDt;
    return ((low + low - low * low - one) & atStart) + ((high * high + high + high + one) & atEnd);
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE blamp (Lanes t, Lanes dt) noexcept
{
    const auto one = splat (1.0f);
    const auto atStart = Lanes::lessThan (t, dt);
    const auto atEnd = Lanes::greaterThan (t, one - dt);

    if ((atStart | atEnd) == 0u)
        return splat (0.0f);

    const auto perDt = divide (one, dt);
    const auto low = one - t * perDt;
    const auto high = (t - one) * perDt + one;
    const auto sixth = splat (1.0f / 6.0f);
    return ((low * low * low * sixth) & atStart) + ((high * high * high * sixth) & atEnd);
}

[[nodiscard]] float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db / 20.0f);
}

// One halving of the sample rate: the polyphase IIR half-band low-pass JUCE's oversampler uses (two cascades of
// first-order allpasses, one a sample behind the other), with its coefficients, but only its decimating half. The
// oscillator renders straight into the high-rate buffer, so there is nothing to upsample, and it needs no latency
// rounded to whole samples, which JUCE does with a further fractional delay.
class HalfBand
{
public:
    HalfBand (float transitionWidth, float stopbandDb)
    {
        const auto design = juce::dsp::FilterDesign<float>::designIIRLowpassHalfBandPolyphaseAllpassMethod (
            transitionWidth, stopbandDb);

        for (int i = 0; i < design.directPath.size(); ++i)
            m_alphas.push_back (design.directPath.getObjectPointer (i)->coefficients[0]);

        // The delayed path's first section is the delay itself.
        for (int i = 1; i < design.delayedPath.size(); ++i)
            m_alphas.push_back (design.delayedPath.getObjectPointer (i)->coefficients[0]);

        m_direct = m_alphas.size() - m_alphas.size() / 2;

        for (auto& state : m_states)
            state.assign (m_alphas.size(), 0.0f);
    }

    void reset() noexcept
    {
        for (auto& state : m_states)
            std::ranges::fill (state, 0.0f);

        m_delays = {};
    }

    // Halves `count` * 2 samples of a channel to `count` in `to`, which may be `from` itself.
    void decimate (const float* from, float* to, size_t count, size_t channel) noexcept
    {
        auto* state = m_states[channel].data();
        const auto* alphas = m_alphas.data();
        const auto stages = m_alphas.size();
        auto delay = m_delays[channel];

        for (size_t i = 0; i < count; ++i)
        {
            auto direct = from[2 * i];
            auto delayed = from[2 * i + 1];

            for (size_t n = 0; n < m_direct; ++n)
            {
                const auto output = alphas[n] * direct + state[n];
                state[n] = direct - alphas[n] * output;
                direct = output;
            }

            for (auto n = m_direct; n < stages; ++n)
            {
                const auto output = alphas[n] * delayed + state[n];
                state[n] = delayed - alphas[n] * output;
                delayed = output;
            }

            to[i] = (delay + direct) * 0.5f;
            delay = delayed;
        }

        m_delays[channel] = delay;
    }

    // Gives the right channel the left's state: after a mono block, both carried the same signal.
    void copyLeftToRight() noexcept
    {
        m_states[1] = m_states[0];
        m_delays[1] = m_delays[0];
    }

private:
    std::vector<float> m_alphas;
    size_t m_direct = 0;
    std::array<std::vector<float>, 2> m_states;
    std::array<float, 2> m_delays {};
};

class OscillatorNode final : public Node
{
public:
    OscillatorNode()
        : Node (oscillatorDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_levelCoefficient = modulationSmoothingCoefficient (spec.sampleRate);
        m_frequencies.assign (static_cast<size_t> (std::max (spec.maxBlockSize, 1)), 0.0);
        m_started = false;
        m_snapLevel = true;

        for (auto& channel : m_high)
            channel.assign (static_cast<size_t> (std::max (spec.maxBlockSize, 1)) * 4, 0.0f);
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

        m_halving.reset();
        m_quartering.reset();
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

        // Oversampled, the copies render at the higher rate, which is then filtered back down (A8).
        // A block longer than prepared for (which the engine never sends) plays at 1x rather than overrun the buffer.
        const auto wanted = oversamplingShift();
        const auto shift = static_cast<size_t> (context.numSamples) << wanted <= m_high[0].size() ? wanted : 0;

        if (shift != m_shift)
        {
            m_halving.reset();
            m_quartering.reset();
            m_shift = shift;
        }

        const auto factor = 1 << shift;
        const auto rate = m_sampleRate * static_cast<double> (factor);
        const auto count = static_cast<size_t> (context.numSamples);
        const auto high = shift > 0;
        std::array<float*, 2> render { out[0], out[1] };

        if (high)
            render = { m_high[0].data(), m_high[1].data() };

        // Copies all in the middle play the same on both sides: only the left is rendered and filtered, then copied.
        // The right is still written to by the full path, and ignored.
        const auto mono = std::ranges::all_of (unison.gains.begin(), unison.gains.begin() + unison.count,
                                               [] (const std::array<float, 2>& g) { return g[0] == g[1]; });

        // The parameters, read once a block: each sample takes its modulated value where there is one, else these.
        const Fixed fixed { params().get (pitchParam),          params().get (fineParam),
                            params().get (pulseWidthParam),     params().get (levelParam),
                            params().get (positionParam),       params().get (fmAmountParam),
                            params().get (feedbackParam),       params().get (foldParam),
                            params().get (phaseDistortionParam) };

        // Without FM, Feedback, Sync or shaping, each copy only steps through its waveform: a loop of its own keeps it
        // to that. Noise stays below, as its copies take turns at one generator.
        if (! m_modulated && ! isNoise (shape.waveform) && count <= m_frequencies.size())
        {
            renderPlain (context.numSamples, factor, rate, unison, shape, signals, fixed, render, mono);
            m_lastFm = fm != nullptr ? fm[count - 1] : 0.0f;
            m_lastSync = sync != nullptr ? sync[count - 1] : 0.0f;
        }
        else
        {
            // The pitch usually holds still for many samples (a note's pitch): its exponential, and the copies' phase
            // steps and table levels, are worked out again only when it changes.
            Recent pitch;
            // The copies' state, kept local for the block: members could be overwritten by the stores to the output,
            // as far as the compiler knows, so it would load and store them every sample.
            alignas (16) auto phases = m_phases;
            alignas (16) CopyFloats reads = m_reads;
            alignas (16) CopyFloats feedback = m_feedback;
            alignas (16) CopyFloats lastValues = m_lastValues;
            alignas (16) std::array<float, maxUnison> stepLanes {};
            alignas (16) std::array<float, maxUnison> leftGains {};
            alignas (16) std::array<float, maxUnison> rightGains {};

            for (size_t i = 0; i < unison.count; ++i)
            {
                leftGains[i] = unison.gains[i][0];
                rightGains[i] = unison.gains[i][1];
            }

            // Lanes past the last copy play nothing: zero gains, and a step of zero.
            const auto groups = (unison.count + laneCount - 1) / laneCount;
            const auto starts = m_starts;
            auto lastFm = m_lastFm;

            alignas (16) std::array<double, maxUnison> steps {};
            std::array<int, maxUnison> levels {};

            for (int s = 0; s < context.numSamples; ++s)
            {
                const auto pitchValue = signals.pitch != nullptr ? signals.pitch[s] : fixed.pitch;
                const auto fineValue = signals.fine != nullptr ? signals.fine[s] : fixed.fine;

                if (pitch.changed (pitchValue, fineValue))
                {
                    const auto frequency = frequencyOf (pitchValue, fineValue);

                    for (size_t i = 0; i < unison.count; ++i)
                    {
                        steps[i] = std::min (0.49, frequency * unison.ratios[i] / rate);
                        stepLanes[i] = static_cast<float> (steps[i]);
                        levels[i] = wavetable::levelFor (steps[i], rate);
                    }
                }

                shape.width =
                    std::clamp (static_cast<double> (signals.width != nullptr ? signals.width[s] : fixed.width) / 100.0,
                                0.01, 0.99);
                shape.position = std::clamp (
                    static_cast<double> (signals.position != nullptr ? signals.position[s] : fixed.position) / 100.0,
                    0.0, 1.0);

                const auto fmDepth =
                    fmCycles * static_cast<double> (signals.fmAmount != nullptr ? signals.fmAmount[s] : fixed.fmAmount)
                    / 100.0;
                const auto feedbackDepth =
                    feedbackCycles
                    * static_cast<double> (signals.feedback != nullptr ? signals.feedback[s] : fixed.feedback) / 100.0;

                const auto foldAmount = std::clamp (
                    static_cast<double> (signals.fold != nullptr ? signals.fold[s] : fixed.fold) / 100.0, 0.0, 1.0);
                const auto knee =
                    0.5
                    - kneeRange
                          * std::clamp (static_cast<double> (signals.distortion != nullptr ? signals.distortion[s]
                                                                                           : fixed.distortion)
                                            / 100.0,
                                        0.0, 1.0);

                // The FM input, at this rate: a straight line from the last base-rate sample to this one.
                const auto fmFrom = lastFm;
                const auto fmTo = fm != nullptr ? fm[s] : 0.0f;
                lastFm = fmTo;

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

                    const auto fmOffset = fmDepth * fmValue;

                    if (resetHere)
                    {
                        for (size_t i = 0; i < unison.count; ++i)
                        {
                            const auto value = restart (shape, *reset, phases[i], starts[i], steps[i], levels[i], i,
                                                        fmOffset + feedbackDepth * feedback[i], knee, foldAmount, index,
                                                        reads[i], render, unison.gains[i]);
                            feedback[i] = static_cast<float> (0.5 * (value + lastValues[i]));
                            lastValues[i] = static_cast<float> (value);
                            left += static_cast<float> (value) * unison.gains[i][0];
                            right += static_cast<float> (value) * unison.gains[i][1];
                        }
                    }
                    else if (unison.count == 1)
                    {
                        // One copy fills one lane of four: the scalar route is quicker.
                        const auto value = copyAt (shape, phases[0], reads[0], fmOffset + feedbackDepth * feedback[0],
                                                   steps[0], knee, foldAmount, levels[0]);
                        phases[0] = wrap (phases[0] + steps[0]);
                        feedback[0] = static_cast<float> (0.5 * (value + lastValues[0]));
                        lastValues[0] = static_cast<float> (value);
                        left = static_cast<float> (value) * unison.gains[0][0];
                        right = static_cast<float> (value) * unison.gains[0][1];
                    }
                    else
                    {
                        auto lefts = splat (0.0f);
                        auto rights = splat (0.0f);

                        for (size_t group = 0; group < groups; ++group)
                        {
                            const auto first = group * laneCount;
                            const auto phase = advance (phases.data() + first, steps.data() + first);
                            const auto value =
                                copiesAt (shape, phase, Lanes::fromRawArray (reads.data() + first),
                                          Lanes::fromRawArray (feedback.data() + first),
                                          Lanes::fromRawArray (stepLanes.data() + first), static_cast<float> (fmOffset),
                                          static_cast<float> (feedbackDepth), knee, foldAmount, first,
                                          std::min (laneCount, unison.count - first), levels, reads.data() + first);
                            const auto last = Lanes::fromRawArray (lastValues.data() + first);
                            (splat (0.5f) * (value + last)).copyToRawArray (feedback.data() + first);
                            value.copyToRawArray (lastValues.data() + first);
                            lefts += value * Lanes::fromRawArray (leftGains.data() + first);
                            rights += value * Lanes::fromRawArray (rightGains.data() + first);
                        }

                        left = lefts.sum();
                        right = rights.sum();
                    }

                    render[0][index] = left;
                    render[1][index] = right;
                }
            }

            m_phases = phases;
            m_reads = reads;
            m_feedback = feedback;
            m_lastValues = lastValues;
            m_lastFm = lastFm;
        }

        if (high)
        {
            for (size_t channel = 0; channel < (mono ? 1u : 2u); ++channel)
            {
                if (shift == 2)
                {
                    m_quartering.decimate (render[channel], render[channel], 2 * count, channel);
                    m_halving.decimate (render[channel], out[channel], count, channel);
                }
                else
                {
                    m_halving.decimate (render[channel], out[channel], count, channel);
                }
            }

            if (mono)
            {
                m_halving.copyLeftToRight();
                m_quartering.copyLeftToRight();
            }
        }

        if (mono)
            juce::FloatVectorOperations::copy (out[1], out[0], context.numSamples);

        // The level, after the decimation, at the base rate. An unmodulated level is worked out once.
        // Settled within a millionth, it snaps to its gain, and the block is one multiplication.
        if (signals.level == nullptr)
        {
            m_levelGain = dbToGain (fixed.level);

            if (std::abs (m_level - m_levelGain) <= 1.0e-6f * m_levelGain)
            {
                m_level = m_levelGain;
                juce::FloatVectorOperations::multiply (out[0], m_level, context.numSamples);
                juce::FloatVectorOperations::multiply (out[1], m_level, context.numSamples);
                return;
            }
        }

        // Kept local: a member could be overwritten by the stores to the output, as far as the compiler knows.
        Recent level;
        auto current = m_level;
        auto gain = m_levelGain;

        for (int s = 0; s < context.numSamples; ++s)
        {
            const auto levelDb = signals.level != nullptr ? signals.level[s] : fixed.level;

            if (level.changed (levelDb, 0.0f))
                gain = dbToGain (levelDb);

            current += (gain - current) * m_levelCoefficient;
            out[0][s] *= current;
            out[1][s] *= current;
        }

        m_level = current;
        m_levelGain = gain;
    }

private:
    using CopyFloats = std::array<float, maxUnison>;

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

    // The parameters' own values for a block, in the order of Signals.
    struct Fixed
    {
        float pitch = 0.0f;
        float fine = 0.0f;
        float width = 0.0f;
        float level = 0.0f;
        float position = 0.0f;
        float fmAmount = 0.0f;
        float feedback = 0.0f;
        float fold = 0.0f;
        float distortion = 0.0f;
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
        return x + (sineOfCycles (0.25 * drive * x) - x) * wet;
    }

    // The copies without FM, Feedback, Sync or shaping (the waveforms but noise): each in a loop of its own, its phase
    // stepping on alone and its value added into `render`, at `factor` subsamples a sample. The frequency is worked
    // out once a sample for all of them, and a copy's step and table level only when it changes.
    void renderPlain (int numSamples, int factor, double rate, const Unison& unison, Shape shape,
                      const Signals& signals, const Fixed& fixed, const std::array<float*, 2>& render,
                      bool mono) noexcept
    {
        const auto count = static_cast<size_t> (numSamples);
        const auto subsamples = static_cast<int> (count) * factor;
        juce::FloatVectorOperations::clear (render[0], subsamples);

        if (! mono)
            juce::FloatVectorOperations::clear (render[1], subsamples);
        Recent pitch;
        double frequency = 0.0;

        for (size_t s = 0; s < count; ++s)
        {
            const auto pitchValue = signals.pitch != nullptr ? signals.pitch[s] : fixed.pitch;
            const auto fineValue = signals.fine != nullptr ? signals.fine[s] : fixed.fine;

            if (pitch.changed (pitchValue, fineValue))
                frequency = frequencyOf (pitchValue, fineValue);

            m_frequencies[s] = frequency;
        }

        const auto width = [&] (size_t s)
        {
            return std::clamp (static_cast<double> (signals.width != nullptr ? signals.width[s] : fixed.width) / 100.0,
                               0.01, 0.99);
        };
        const auto position = [&] (size_t s)
        {
            return std::clamp (static_cast<double> (signals.position != nullptr ? signals.position[s] : fixed.position)
                                   / 100.0,
                               0.0, 1.0);
        };
        shape.width = width (0);
        shape.position = position (0);

        for (size_t i = 0; i < unison.count; ++i)
        {
            auto phase = m_phases[i];
            double read = m_reads[i];
            double last = m_lastValues[i];
            auto previous = last;
            const auto [leftGain, rightGain] = unison.gains[i];
            double known = -1.0;
            double step = 0.0;
            int level = 0;
            auto index = 0;

            for (size_t s = 0; s < count; ++s)
            {
                if (m_frequencies[s] != known)
                {
                    known = m_frequencies[s];
                    step = std::min (0.49, known * unison.ratios[i] / rate);
                    level = wavetable::levelFor (step, rate);
                }

                if (signals.width != nullptr)
                    shape.width = width (s);

                if (signals.position != nullptr)
                    shape.position = position (s);

                for (int j = 0; j < factor; ++j, ++index)
                {
                    const auto value = sample (shape, phase, step, level, i);
                    render[0][index] += static_cast<float> (value) * leftGain;

                    if (! mono)
                        render[1][index] += static_cast<float> (value) * rightGain;
                    read = phase;
                    phase += step; // a step is below half a cycle: one subtraction wraps it

                    if (phase >= 1.0)
                        phase -= 1.0;
                    previous = last;
                    last = value;
                }
            }

            m_phases[i] = phase;
            m_reads[i] = static_cast<float> (read);
            m_lastValues[i] = static_cast<float> (last);
            m_feedback[i] = static_cast<float> (0.5 * (last + previous));
        }
    }

    // Four copies' values at one subsample of the full path, `count` of them real: each read at its phase moved by the
    // FM and its feedback, bent by Phase distortion, band-limited by polyBLEP for how far its read point moved (which
    // may be backwards, through zero), then folded. Their read points go to `readsOut`. The classic waveforms run in the
    // lanes; noise and the tables one copy at a time.
    [[nodiscard]] Lanes copiesAt (const Shape& shape, Lanes phase, Lanes read, Lanes feedback, Lanes step,
                                  float fmOffset, float feedbackDepth, double knee, double foldAmount, size_t first,
                                  size_t count, const std::array<int, maxUnison>& levels, float* readsOut) noexcept
    {
        // Noise reads no phase: its copies take turns at the generator.
        if (isNoise (shape.waveform))
        {
            alignas (16) std::array<float, laneCount> values {};

            for (size_t k = 0; k < count; ++k)
                values[k] = static_cast<float> (fold (sample (shape, 0.0, 0.0, 0, first + k), foldAmount));

            return Lanes::fromRawArray (values.data());
        }

        auto t = wrap (phase + splat (fmOffset) + feedback * feedbackDepth);

        if (knee < 0.5)
        {
            const auto k = static_cast<float> (knee);
            const auto half = splat (0.5f);
            t = select (Lanes::lessThan (t, splat (k)), t * (0.5f / k), half + (t - splat (k)) * (0.5f / (1.0f - k)));
        }

        // A read point that hasn't moved is a copy's first sample: it steps as it will.
        const auto moved = wrap (t - read + splat (0.5f)) - splat (0.5f);
        const auto measured = Lanes::min (Lanes::max (Lanes::abs (moved), splat (1.0e-9f)), splat (0.49f));
        const auto dt = select (Lanes::equal (moved, splat (0.0f)), Lanes::max (step, splat (1.0e-9f)), measured);
        t.copyToRawArray (readsOut);
        auto value = splat (0.0f);

        switch (shape.waveform)
        {
            case Waveform::sine:
                value = sineOfCycles (t);
                break;

            case Waveform::triangle:
                value = splat (1.0f) - Lanes::abs (t - splat (0.5f)) * 4.0f
                        + dt * 8.0f * (blamp (t, dt) - blamp (wrap (t + splat (0.5f)), dt));
                break;

            case Waveform::saw:
                value = t * 2.0f - splat (1.0f) - blep (t, dt);
                break;

            case Waveform::pulse:
            {
                const auto width = static_cast<float> (shape.width);
                value = select (Lanes::lessThan (t, splat (width)), splat (1.0f), splat (-1.0f)) + blep (t, dt)
                        - blep (wrap (t - splat (width)), dt);
                break;
            }

            case Waveform::noise:
            case Waveform::custom:
            case Waveform::wavetable:
            case Waveform::pink:
            case Waveform::brown:
            {
                alignas (16) std::array<float, laneCount> ts {};
                alignas (16) std::array<float, laneCount> dts {};
                alignas (16) std::array<float, laneCount> values {};
                t.copyToRawArray (ts.data());
                dt.copyToRawArray (dts.data());

                for (size_t k = 0; k < count; ++k)
                    values[k] = static_cast<float> (sample (shape, ts[k], dts[k], levels[first + k], first + k));

                value = Lanes::fromRawArray (values.data());
                break;
            }
        }

        if (foldAmount > 0.0)
        {
            const auto drive = static_cast<float> (1.0 + foldGainRange * foldAmount);
            const auto wet = static_cast<float> (std::min (1.0, foldWetRate * foldAmount));
            value = value + (sineOfCycles (value * (0.25f * drive)) - value) * wet;
        }

        return value;
    }

    // copiesAt() for one copy, in double: its folded value; moves its read point on.
    [[nodiscard]] double copyAt (const Shape& shape, double phase, float& read, double offset, double step, double knee,
                                 double foldAmount, int level) noexcept
    {
        if (isNoise (shape.waveform))
            return fold (sample (shape, 0.0, 0.0, 0, 0), foldAmount);

        const auto t = distort (wrap (phase + offset), knee);
        const auto moved = wrap (t - static_cast<double> (read) + 0.5) - 0.5;
        const auto dt =
            std::abs (moved) < 1.0e-7 ? std::max (step, 1.0e-9) : std::clamp (std::abs (moved), 1.0e-9, 0.49);
        read = static_cast<float> (t);
        return fold (sample (shape, t, dt, level, 0), foldAmount);
    }

    // A copy at the subsample Sync restarts it in: it would have read `before` at that instant and reads `after` there
    // now. Its naive value carries on from the start, and polyBLEP rounds the step off here and in the subsample
    // before, which is added into `render` at once. Returns the folded value; moves the phase and read point on.
    [[nodiscard]] double restart (const Shape& shape, std::pair<int, double> reset, double& phase, double start,
                                  double step, int level, size_t copy, double offset, double knee, double foldAmount,
                                  size_t index, float& read, const std::array<float*, 2>& render,
                                  const std::array<float, 2>& gains) noexcept
    {
        const auto fraction = reset.second;
        const auto before = naive (shape, distort (wrap (phase + fraction * step + offset), knee), level);
        const auto after = naive (shape, distort (wrap (start + offset), knee), level);
        const auto jump = isNoise (shape.waveform) ? 0.0 : after - before;
        phase = wrap (start + (1.0 - fraction) * step);
        const auto t = distort (wrap (phase + offset), knee);
        const auto x = 1.0 - fraction; // samples since the step
        const auto value = (isNoise (shape.waveform) ? sample (shape, t, step, level, copy) : naive (shape, t, level))
                           + jump / 2.0 * (x + x - x * x - 1.0);

        if (index > 0)
        {
            const auto y = -fraction; // the step, seen from the subsample before
            const auto earlier = static_cast<float> (jump / 2.0 * (y * y + y + y + 1.0));
            render[0][index - 1] += earlier * gains[0];
            render[1][index - 1] += earlier * gains[1];
        }

        read = static_cast<float> (t);
        phase = wrap (phase + step);
        return fold (value, foldAmount);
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
            m_reads[i] = static_cast<float> (m_phases[i]);
        }
    }

    // A waveform's value at a phase, without band-limiting: what a sync step is measured on.
    [[nodiscard]] static double naive (const Shape& shape, double t, int level) noexcept
    {
        switch (shape.waveform)
        {
            case Waveform::sine:
                return sineOfCycles (t);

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
                return sineOfCycles (t);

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
    std::array<double, maxUnison> m_starts {}; // where each copy started, which Sync restarts it at (C3)
    // Per copy, in float for the full path's lanes: where it was last read, phase modulation included (C2), its
    // feedback signal (its last two outputs' average) and its last output.
    CopyFloats m_reads {};
    CopyFloats m_feedback {};
    CopyFloats m_lastValues {};
    std::array<NoiseFilters, maxUnison> m_noises {};
    std::vector<double> m_frequencies; // the plain copies' frequency at each sample of a block
    float m_lastFm = 0.0f;             // the FM input's last base-rate sample
    float m_lastSync = 0.0f;           // and the Sync input's
    bool m_modulated = false;          // FM, Feedback, Sync or shaping has been in use since the last reset
    Random m_noise;
    float m_level = 0.0f;
    float m_levelGain = 0.0f; // the level's gain, worked out in process()
    float m_levelCoefficient = 1.0f;
    bool m_started = false;   // whether the phases have been set from the parameters
    bool m_snapLevel = false; // whether the level jumps to its value on the next block
    std::atomic<bool> m_bypassed { false };

    // The oversampling (A8): the copies' buffer at up to 4x, and its filters, from 4x to 2x and from 2x to 1x, as
    // JUCE's oversampler at its highest quality builds them.
    std::array<std::vector<float>, 2> m_high;
    HalfBand m_halving { 0.06f, -75.0f };
    HalfBand m_quartering { 0.12f, -65.0f };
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
