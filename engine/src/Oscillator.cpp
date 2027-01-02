#include "dawg/BuiltinNodes.h"
#include "dawg/CompiledEngine.h"
#include "dawg/FastMath.h"
#include "dawg/HalfBand.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Random.h"
#include "dawg/Unison.h"
#include "dawg/VarUtils.h"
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
#include <type_traits>
#include <utility>
#include <vector>

// The oscillator (docs/design/phase12-voice-scope.md, V3, V14): a wavetable, with up to eight detuned unison copies
// spread across the stereo field. It has no note input: its pitch is a parameter, which Note Expression's pitch signal
// drives at 100 % depth.
//
// It always plays a table, as Serum's and Vital's oscillators do: a built-in one (Basic shapes, which morphs from sine
// through triangle and saw to square, Pulse width, Harmonics and Sync), the drawn cycle, or an audio file cut into
// frames; Position picks the frame, between frames crossfading. The tables play from band-limited copies per octave
// (dawg/Wavetable.h; docs/design/voice-instrument-roadmap.md, A7). The built-in ones are built once and kept, so a new
// oscillator plays at once; the drawn cycle and files are built by a worker thread. Quality renders at 2x or 4x and
// decimates with half-band filters, as the Filter does (A8). Noise is a node of its own (Noise.cpp).
//
// Two audio inputs (C2, C3): FM moves the phase each copy is read at by the input times FM amount, which is linear
// through-zero FM as FM synths do it (phase modulation), and Feedback does the same with the copy's own last output,
// before the Level or, when it follows the Level, after it, as FM synths' operators do.
// A rising zero crossing on Sync restarts every copy at its start phase, with a polyBLEP correction for the step it
// makes. Once either input carries a signal, or Feedback is up, the copies render at least at 2x until the next reset.
//
// Shaping (C7): Phase distortion bends the phase each copy is read at, as Casio's phase distortion does, in one of four
// ways (Phase shape; docs/design/synthesis-review.md, SR10), and Fold sends each copy through a sine wavefolder. Both add
// harmonics, so they too make the copies render at least at 2x.
//
// Without any of these, each copy renders in a plain loop of its own. With them, the copies' phases move four at a
// time in SIMD lanes (docs/design/voice-instrument-roadmap.md, section 7), and the table is read for each in turn.

namespace dawg
{

namespace
{
constexpr double twoPi = juce::MathConstants<double>::twoPi;
constexpr size_t maxUnison = 8;
constexpr float toggleThreshold = 0.5f;

// The Table choice: the built-in tables and the drawn cycle, which keeps the place it had when there were four of them. A
// loaded file plays instead of any of them.
constexpr std::array<const char*, 13> tableChoices { "Basic shapes",  "Pulse width",  "Harmonics",   "Sync",
                                                     "Drawn",         "Growl",        "Vowels",      "Ladder sweep",
                                                     "Driven ladder", "Analog waves", "Chopped saw", "Acid square",
                                                     "Folded sine" };
static_assert (tableChoices.size() == wavetable::builtinNames.size() + 1);
constexpr int drawnTable = 4;

// Which of the built-in tables a choice is, for one that isn't the drawn cycle.
[[nodiscard]] constexpr int builtinOf (int choice) noexcept
{
    return choice > drawnTable ? choice - 1 : choice;
}

// The frame lengths a file can be cut at, and then at each cycle of a recorded note.
constexpr std::array<const char*, 6> frameSizeChoices { "256", "512", "1024", "2048", "4096", "Each cycle" };
static_assert (frameSizeChoices.size() == wavetable::fileFrameLengths.size() + 1);
constexpr std::array<const char*, 3> qualityChoices { "1x", "2x", "4x" };

// What Phase distortion does to the cycle (SR10): leans it towards a saw, squeezes it into a pulse, or reads it several
// times faster under a window that restarts with each cycle, which makes a peak at a harmonic or at a fixed frequency.
constexpr std::array<const char*, 5> phaseShapeChoices { "Saw", "Pulse", "Resonant", "Fixed formant", "Soft resonant" };

enum class PhaseShape
{
    saw,
    pulse,
    resonant,
    fixedFormant,
    softResonant,
};

// Position starts on Basic shapes' saw: its frames 0, 21, 42 and 63 of 64 are the pure sine, triangle, saw and square.
constexpr std::array<ParamInfo, 22> oscillatorParams { {
    { "table", "Table", 0.0f, static_cast<float> (tableChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      tableChoices },
    // Pitch spans pitchSignalRange so the note's pitch signal lands on it one to one (Modulation.h): far too wide to
    // transpose by hand, which Transpose (whole semitones) and Fine are for (docs/ui-review-2026-12-14.md, 1.3).
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "coarse", "Transpose", -48.0f, 48.0f, 0.0f, ParamKind::integer, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "position", "Position", 0.0f, 100.0f, 200.0f / 3.0f, ParamKind::continuous, "%" },
    { "level", "Level", -60.0f, 0.0f, -12.0f, ParamKind::continuous, "dB" },
    { "unison", "Unison", 1.0f, static_cast<float> (maxUnison), 1.0f, ParamKind::integer },
    { "detune", "Detune", 0.0f, 100.0f, 20.0f, ParamKind::continuous, "ct" },
    { "spread", "Spread", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "phase", "Phase", 0.0f, 360.0f, 0.0f, ParamKind::continuous, "deg" },
    { "randomPhase", "Random phase", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "free", "Free phase", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "frameSize", "Frame size", 0.0f, static_cast<float> (frameSizeChoices.size() - 1), 3.0f, ParamKind::choice, "",
      0.0f, frameSizeChoices },
    { "quality", "Quality", 0.0f, 2.0f, 0.0f, ParamKind::choice, "", 0.0f, qualityChoices },
    { "fmAmount", "FM amount", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "feedback", "Feedback", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "fold", "Fold", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "phaseDistortion", "Phase distortion", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "feedbackLevel", "Feedback follows Level", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "phaseShape", "Phase shape", 0.0f, static_cast<float> (phaseShapeChoices.size() - 1), 0.0f, ParamKind::choice, "",
      0.0f, phaseShapeChoices },
} };

enum OscillatorParam : size_t
{
    tableParam,
    pitchParam,
    coarseParam,
    fineParam,
    positionParam,
    levelParam,
    unisonParam,
    detuneParam,
    spreadParam,
    phaseParam,
    randomPhaseParam,
    freeParam,
    seedParam,
    newPerPlayParam,
    frameSizeParam,
    qualityParam,
    fmAmountParam,
    feedbackParam,
    foldParam,
    phaseDistortionParam,
    feedbackLevelParam,
    phaseShapeParam,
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

// The other phase shapes at 100 % (SR10): Pulse reads the whole cycle in 4 % of it, Resonant and Soft resonant have their
// peak at the 32nd harmonic, and Fixed formant at 12.8 kHz, from 100 Hz at 0 %. The peaks move by the
// same share of an octave for each percent.
constexpr double pulseRange = 0.96;
constexpr float harmonicOctaves = 5.0f;
constexpr double formantLowest = 100.0;
constexpr float formantOctaves = 7.0f;

// Resonant and Soft resonant are fully wet from 12.5 % on, so that turning them up from 0 doesn't jump.
constexpr double harmonicWetRate = 8.0;

// Where Resonant starts to read the cycle: at a sine's lowest point.
constexpr double resonantStart = 0.75;

// None of them reads a cycle faster than this, in cycles a sample at the rate the copies render at: 16 kHz at 2x and
// 48 kHz.
constexpr double fastestRead = 1.0 / 6.0;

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

[[nodiscard]] double upToOne (double x) noexcept
{
    return std::min (x, 1.0);
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE upToOne (Lanes x) noexcept
{
    return Lanes::min (x, splat (1.0f));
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
        m_crossing.reset();
        m_feedback = {};
        m_lastValues = {};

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
        const Signals signals {
            context.modulatedValues (pitchParam),    context.modulatedValues (fineParam),
            context.modulatedValues (levelParam),    context.modulatedValues (positionParam),
            context.modulatedValues (fmAmountParam), context.modulatedValues (feedbackParam),
            context.modulatedValues (foldParam),     context.modulatedValues (phaseDistortionParam)
        };
        const auto* fm = inputOf (context, fmInput);
        const auto* sync = inputOf (context, syncInput);
        noteModulation (context.numSamples, signals, fm, sync);

        if (m_snapLevel)
        {
            m_level = dbToGain (signals.level != nullptr ? signals.level[0] : params().get (levelParam));
            m_snapLevel = false;
        }

        // A built-in table, kept for good, or the newest the builder made, which is taken even while a built-in plays
        // so the one a switch back finds is current. Until the first is built, the oscillator goes on with the built-in
        // it played before the switch, so a held note doesn't stop; a new one is silent.
        Shape shape;
        const auto* built = m_tables->exchange.acquire();

        if (const auto* builtin = m_builtin.load(); builtin != nullptr)
        {
            shape.table = builtin;
            m_lastBuiltin = builtin;
        }
        else
        {
            shape.table = built != nullptr ? built : m_lastBuiltin;
        }

        // Oversampled, the copies render at the higher rate, which is then filtered back down (A8).
        const auto shift = chooseShift (context.numSamples);
        const auto factor = 1 << shift;
        const auto rate = m_sampleRate * static_cast<double> (factor);
        const auto count = static_cast<size_t> (context.numSamples);
        const auto high = shift > 0;
        std::array<float*, 2> render { out[0], out[1] };

        if (high)
            render = { m_high[0].data(), m_high[1].data() };

        // Copies all in the middle play the same on both sides: only the left is rendered and filtered, then copied.
        // The right is still written to by the full path, and ignored.
        const auto mono = std::ranges::all_of (
            unison.gains.begin(), unison.gains.begin() + static_cast<std::ptrdiff_t> (unison.count),
            [] (const std::array<float, 2>& g) { return juce::exactlyEqual (g[0], g[1]); });

        // The parameters, read once a block: each sample takes its modulated value where there is one, else these.
        const Fixed fixed { params().get (pitchParam),    params().get (fineParam),
                            params().get (levelParam),    params().get (positionParam),
                            params().get (fmAmountParam), params().get (feedbackParam),
                            params().get (foldParam),     params().get (phaseDistortionParam) };

        // Without FM, Feedback, Sync or shaping, each copy only steps through its table: a loop of its own keeps it
        // to that.
        if (! m_modulated && count <= m_frequencies.size())
        {
            renderPlain (context.numSamples, factor, rate, unison, shape, signals, fixed, render, mono);
            m_lastFm = fm != nullptr ? fm[count - 1] : 0.0f;
            m_lastSync = sync != nullptr ? sync[count - 1] : 0.0f;
        }
        else
        {
            renderFull (context.numSamples, factor, rate, unison, shape, signals, fixed, { fm, sync }, render);
        }

        if (high)
        {
            const auto channels = mono ? 1u : 2u;

            if (shift == 2)
                m_quartering.decimate ({ render[0], render[1] }, render, 2 * count, channels);

            m_halving.decimate ({ render[0], render[1] }, { out[0], out[1] }, count, channels);
        }

        if (mono)
            juce::FloatVectorOperations::copy (out[1], out[0], context.numSamples);

        applyLevel ({ out[0], out[1] }, context.numSamples, signals.level, fixed.level);
    }

private:
    using CopyFloats = std::array<float, maxUnison>;

    // The per-sample modulated parameters, or nullptr where the parameter is not modulated.
    struct Signals
    {
        const float* pitch = nullptr;
        const float* fine = nullptr;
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
        double position = 0.0;                   // 0 to 1
        const wavetable::Table* table = nullptr; // once there is one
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

    // The oversampling for this block. A block longer than prepared for (which the engine never sends) plays at 1x rather
    // than overrun the buffer.
    [[nodiscard]] int chooseShift (int numSamples) noexcept
    {
        const auto wanted = oversamplingShift();
        const auto shift = static_cast<size_t> (numSamples) << wanted <= m_high[0].size() ? wanted : 0;

        if (shift != m_shift)
        {
            m_halving.reset();
            m_quartering.reset();
            m_shift = shift;
        }

        return shift;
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
        {
            return values != nullptr
                   && std::any_of (values, values + numSamples,
                                   [] (float x) { return ! juce::exactlyEqual (x, 0.0f); });
        };
        const auto fmOn = any (signals.fmAmount) || params().get (fmAmountParam) > 0.0f;
        const auto feedbackOn = any (signals.feedback) || params().get (feedbackParam) > 0.0f;
        const auto shapingOn = any (signals.fold) || params().get (foldParam) > 0.0f || any (signals.distortion)
                               || params().get (phaseDistortionParam) > 0.0f
                               || phaseShape() == PhaseShape::fixedFormant;
        m_modulated = (fmOn && any (fm)) || feedbackOn || any (sync) || shapingOn;
    }

    // A rising zero crossing on Sync between the last base-rate sample and this one: how far between them it lies
    // (0..1), the input taken as a straight line.
    [[nodiscard]] std::optional<double> syncCrossing (float value) noexcept
    {
        const auto from = m_lastSync;
        m_lastSync = value;

        if (from <= 0.0f && value > 0.0f)
            return static_cast<double> (from / (from - value));

        return std::nullopt;
    }

    // The subsample (0..factor - 1) that follows a crossing, and how far into the interval before that subsample it
    // lies (0..1). Each base-rate sample stands for the last of its subsamples.
    [[nodiscard]] static std::optional<std::pair<int, double>> resetAt (std::optional<double> crossing,
                                                                        int factor) noexcept
    {
        if (! crossing.has_value())
            return std::nullopt;

        const auto at = -1.0 + *crossing * static_cast<double> (factor); // in subsamples, from the first
        const auto before = std::floor (at);

        // Exactly on this sample: the step lies at the end of the last subsample's interval.
        if (static_cast<int> (before) + 1 >= factor)
            return std::pair { factor - 1, 1.0 };

        return std::pair { static_cast<int> (before) + 1, at - before };
    }

    [[nodiscard]] PhaseShape phaseShape() const noexcept
    {
        return static_cast<PhaseShape> (std::clamp (static_cast<int> (std::lround (params().get (phaseShapeParam))), 0,
                                                    static_cast<int> (phaseShapeChoices.size()) - 1));
    }

    // Phase distortion (C7) towards a saw: the first half of the cycle is read in the part of it up to `knee`, the second half in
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

    // The copies without FM, Feedback, Sync or shaping: each in a loop of its own, its phase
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

        const auto position = [&] (size_t s)
        {
            return std::clamp (static_cast<double> (signals.position != nullptr ? signals.position[s] : fixed.position)
                                   / 100.0,
                               0.0, 1.0);
        };
        for (size_t i = 0; i < unison.count; ++i)
        {
            auto phase = m_phases[i];
            double last = m_lastValues[i];
            auto previous = last;
            const auto [leftGain, rightGain] = unison.gains[i];
            double known = -1.0;
            double step = 0.0;
            int level = 0;
            wavetable::Frames frames {};
            auto index = 0;
            shape.position = position (0);

            for (size_t s = 0; s < count; ++s)
            {
                if (! juce::exactlyEqual (m_frequencies[s], known))
                {
                    known = m_frequencies[s];
                    step = std::min (0.49, known * unison.ratios[i] / rate);
                    level = wavetable::levelFor (step, rate);
                    frames = framesOf (shape, level);
                }

                if (signals.position != nullptr)
                {
                    const auto now = position (s);

                    if (! juce::exactlyEqual (now, shape.position))
                    {
                        shape.position = now;
                        frames = framesOf (shape, level);
                    }
                }

                for (int j = 0; j < factor; ++j, ++index)
                {
                    const auto value = static_cast<double> (wavetable::read (frames, phase));
                    render[0][index] += static_cast<float> (value) * leftGain;

                    if (! mono)
                        render[1][index] += static_cast<float> (value) * rightGain;
                    phase += step; // a step is below half a cycle: one subtraction wraps it

                    if (phase >= 1.0)
                        phase -= 1.0;
                    previous = last;
                    last = value;
                }
            }

            m_phases[i] = phase;
            m_lastValues[i] = static_cast<float> (last);
            m_feedback[i] = static_cast<float> (0.5 * (last + previous));
        }
    }

    // A parameter's modulated value at a sample, or its own.
    [[nodiscard]] static forcedinline float valueAt (const float* signal, int sample, float own) noexcept
    {
        return signal != nullptr ? signal[sample] : own;
    }

    // How far FM, Feedback and shaping go at a sample: FM and Feedback in cycles, Fold and Phase distortion 0 to 1.
    struct Depths
    {
        double fm = 0.0;
        double feedback = 0.0;
        double fold = 0.0;
        double distortion = 0.0;
    };

    [[nodiscard]] static forcedinline Depths depthsAt (const Signals& signals, const Fixed& fixed, int s) noexcept
    {
        const auto fmAmount = static_cast<double> (valueAt (signals.fmAmount, s, fixed.fmAmount));
        const auto feedback = static_cast<double> (valueAt (signals.feedback, s, fixed.feedback));
        const auto foldAmount = static_cast<double> (valueAt (signals.fold, s, fixed.fold));
        const auto distortion = static_cast<double> (valueAt (signals.distortion, s, fixed.distortion));
        return { fmCycles * fmAmount / 100.0, feedbackCycles * feedback / 100.0,
                 std::clamp (foldAmount / 100.0, 0.0, 1.0), std::clamp (distortion / 100.0, 0.0, 1.0) };
    }

    // How a copy's cycle is read at a sample: Phase distortion, worked out for its shape.
    template <typename Value>
    struct Bend
    {
        PhaseShape shape = PhaseShape::saw;
        double knee = 0.5; // Saw: distort()'s
        double wet = 0.0;  // Resonant and Soft resonant: their share, the plain cycle the rest
        Value ratio {};    // the others: how many times faster than the phase the cycle is read
        Value base {};     // Pulse: the mean to take off; Resonant: the cycle's value at resonantStart
    };

    // The window (4t (1 - t))^2 over the cycle, at phase `t`: 0 at its ends and 1 in the middle.
    template <typename Value>
    [[nodiscard]] static forcedinline Value softWindow (Value t) noexcept
    {
        using Scalar = std::conditional_t<std::is_same_v<Value, double>, double, float>;
        const auto root = (t - t * t) * Scalar { 4 };
        return root * root;
    }

    // A cycle read through one of the phase shapes but Saw (SR10), at phase `t`; `read` gives its value at a phase.
    // Value is a double, or four lanes.
    //
    // Pulse reads the whole cycle early and then rests on its first value. Resonant reads it over and over at `ratio`
    // times the speed, from its lowest point and measured from there, under a window that falls from 1 to 0 over the
    // cycle: a saw whose harmonics end in a peak, as a resonant low-pass filter leaves one. The window closes before the
    // next cycle starts, so the ratio need not be whole. Soft resonant and Fixed formant have the window (4t (1 - t))^2, which
    // opens and closes softly, and nothing under the peak: a band around it. Soft resonant reads around the middle of the cycle,
    // so that at a ratio of 1 it's the plain cycle under the window.
    template <typename Value, typename Read>
    [[nodiscard]] static forcedinline Value throughShape (const Bend<Value>& bend, Value t, const Read& read) noexcept
    {
        using Scalar = std::conditional_t<std::is_same_v<Value, double>, double, float>;

        if (bend.shape == PhaseShape::pulse)
            return read (upToOne (t * bend.ratio)) - bend.base;

        if (bend.shape == PhaseShape::fixedFormant)
            return softWindow (t) * read (wrap ((t - Scalar { 0.5 }) * bend.ratio));

        if (bend.wet <= 0.0)
            return read (t);

        if (bend.shape == PhaseShape::softResonant)
        {
            const auto peaked = softWindow (t) * read (wrap ((t - Scalar { 0.5 }) * bend.ratio + Scalar { 0.5 }));

            if (bend.wet >= 1.0)
                return peaked;

            const auto plain = read (t);
            return plain + (peaked - plain) * static_cast<Scalar> (bend.wet);
        }

        // The window's mean is a half, which leaves half the base as an offset to take off; and two thirds keep the
        // value within -1 and 1.
        const auto window = t * Scalar { -1 } + Scalar { 1 };
        const auto from = read (wrap (t * bend.ratio + static_cast<Scalar> (resonantStart)));
        const auto resonant =
            (window * (from - bend.base) + bend.base * Scalar { 0.5 }) * static_cast<Scalar> (2.0 / 3.0);

        if (bend.wet >= 1.0)
            return resonant;

        const auto plain = read (t);
        return plain + (resonant - plain) * static_cast<Scalar> (bend.wet);
    }

    // The copies' state, kept local for the block: members could be overwritten by the stores to the output, as far as
    // the compiler knows, so it would load and store them every sample. Lanes past the last copy play nothing: zero
    // gains, and a step of zero.
    JUCE_BEGIN_IGNORE_WARNINGS_MSVC (4324) // padded for its alignment, as meant
    struct Copies
    {
        alignas (16) std::array<double, maxUnison> phases {};
        alignas (16) std::array<double, maxUnison> steps {};
        alignas (16) CopyFloats feedback {};
        alignas (16) CopyFloats lastValues {};
        alignas (16) CopyFloats leftGains {};
        alignas (16) CopyFloats rightGains {};
        std::array<int, maxUnison> levels {};
        std::array<wavetable::Frames, maxUnison> frames {};

        // Phase distortion, as Bend has it: the ratio and base differ between copies.
        PhaseShape shape = PhaseShape::saw;
        double knee = 0.5;
        double wet = 0.0;
        alignas (16) CopyFloats ratios {};
        alignas (16) CopyFloats bases {};

        [[nodiscard]] forcedinline Bend<double> bendOf (size_t i) const noexcept
        {
            return { shape, knee, wet, static_cast<double> (ratios[i]), static_cast<double> (bases[i]) };
        }
    };
    JUCE_END_IGNORE_WARNINGS_MSVC

    // The copies' phase steps at a frequency, and the table levels they read at.
    static void tuneCopies (Copies& copies, const Unison& unison, double frequency, double rate) noexcept
    {
        for (size_t i = 0; i < unison.count; ++i)
        {
            copies.steps[i] = std::min (0.49, frequency * unison.ratios[i] / rate);
            copies.levels[i] = wavetable::levelFor (copies.steps[i], rate);
        }
    }

    // How many times faster than its phase a phase shape other than Saw reads the cycle at an amount of Phase distortion;
    // for Fixed formant, the cycles it reads in a sample.
    [[nodiscard]] static double peakOf (PhaseShape shape, double amount, double rate) noexcept
    {
        const auto exponent = static_cast<float> (amount);

        if (shape == PhaseShape::resonant || shape == PhaseShape::softResonant)
            return static_cast<double> (fastExp2 (harmonicOctaves * exponent));

        if (shape == PhaseShape::fixedFormant)
            return static_cast<double> (fastExp2 (formantOctaves * exponent)) * formantLowest / rate;

        return 1.0 / (1.0 - pulseRange * amount);
    }

    // Works out how the copies read their cycles with a phase shape other than Saw, and the table levels that take: a
    // cycle read faster needs fewer harmonics. The level is chosen for the next of four steps an octave, so a sweep works
    // it out only when it passes one. Returns whether a level changed.
    [[nodiscard]] static bool bendCopies (Copies& copies, size_t count, double amount, double rate,
                                          CopyFloats& levelRatios) noexcept
    {
        auto levelsChanged = false;
        copies.wet = std::min (1.0, harmonicWetRate * amount);
        const auto peak = peakOf (copies.shape, amount, rate);

        for (size_t i = 0; i < count; ++i)
        {
            const auto wanted = copies.shape == PhaseShape::fixedFormant ? peak / copies.steps[i] : peak;
            const auto ratio = static_cast<float> (std::max (1.0, std::min (wanted, fastestRead / copies.steps[i])));
            copies.ratios[i] = ratio;

            // Rounded up to two bits after the point.
            constexpr std::uint32_t belowStep = (1u << 21u) - 1u;
            const auto stepped = std::bit_cast<float> ((std::bit_cast<std::uint32_t> (ratio) + belowStep) & ~belowStep);

            if (! juce::exactlyEqual (stepped, levelRatios[i]))
            {
                levelRatios[i] = stepped;
                const auto level = wavetable::levelFor (copies.steps[i] * static_cast<double> (levelRatios[i]), rate);
                levelsChanged = levelsChanged || level != copies.levels[i];
                copies.levels[i] = level;
            }
        }

        return levelsChanged;
    }

    // The part of the bend that depends on the cycles (Bend::base).
    static void setBases (Copies& copies, size_t count) noexcept
    {
        for (size_t i = 0; i < count; ++i)
        {
            if (copies.shape == PhaseShape::pulse)
                copies.bases[i] = wavetable::read (copies.frames[i], 0.0) * (1.0f - 1.0f / copies.ratios[i]);
            else if (copies.shape == PhaseShape::resonant)
                copies.bases[i] = wavetable::read (copies.frames[i], resonantStart);
        }
    }

    // A copy's value at phase `t`, before Fold.
    [[nodiscard]] static forcedinline double throughBend (const wavetable::Frames& frames, const Bend<double>& bend,
                                                          double t) noexcept
    {
        const auto read = [&frames] (double at) { return static_cast<double> (wavetable::read (frames, at)); };
        return bend.shape == PhaseShape::saw ? read (distort (t, bend.knee)) : throughShape (bend, t, read);
    }

    // What the copies add up to at a subsample.
    struct Stereo
    {
        float left = 0.0f;
        float right = 0.0f;
    };

    // The step a restart makes, `fraction` of the way from the last subsample to this one, which reads at `phase`: what
    // the copy would have read at that instant, against what it reads there from its start.
    [[nodiscard]] static double restartJump (const wavetable::Frames& frames, double fraction, double phase,
                                             double start, double step, double offset,
                                             const Bend<double>& bend) noexcept
    {
        const auto at = [&] (double p) { return throughBend (frames, bend, wrap (p + offset)); };
        return at (start) - at (phase + (fraction - 1.0) * step);
    }

    // The first half of the polyBLEP that rounds a restart's step off, which belongs to the subsample before it. Sync is
    // followed a base-rate sample late, so that a restart is known by then, also across the end of a block.
    [[nodiscard]] static Stereo beforeRestart (const Copies& copies, const Unison& unison,
                                               const std::array<double, maxUnison>& starts, double fraction,
                                               const Depths& depths, double fmOffset) noexcept
    {
        Stereo sum;
        const auto y = 1.0 - fraction; // 1 less the subsamples left until the step

        for (size_t i = 0; i < unison.count; ++i)
        {
            const auto jump = restartJump (copies.frames[i], fraction, copies.phases[i], starts[i], copies.steps[i],
                                           fmOffset + depths.feedback * copies.feedback[i], copies.bendOf (i));
            const auto early = static_cast<float> (jump / 2.0 * y * y);
            sum.left += early * unison.gains[i][0];
            sum.right += early * unison.gains[i][1];
        }

        return sum;
    }

    // Every copy restarted by Sync in this subsample.
    [[nodiscard]] static forcedinline Stereo playRestarted (Copies& copies, const Unison& unison,
                                                            const std::array<double, maxUnison>& starts,
                                                            double fraction, const Depths& depths,
                                                            double fmOffset) noexcept
    {
        Stereo sum;

        for (size_t i = 0; i < unison.count; ++i)
        {
            const auto value =
                restart (copies.frames[i], fraction, copies.phases[i], starts[i], copies.steps[i],
                         fmOffset + depths.feedback * copies.feedback[i], copies.bendOf (i), depths.fold);
            copies.feedback[i] = static_cast<float> (0.5 * (value + copies.lastValues[i]));
            copies.lastValues[i] = static_cast<float> (value);
            sum.left += static_cast<float> (value) * unison.gains[i][0];
            sum.right += static_cast<float> (value) * unison.gains[i][1];
        }

        return sum;
    }

    // One copy fills one lane of four: the scalar route is quicker.
    [[nodiscard]] static forcedinline Stereo playOne (Copies& copies, const Unison& unison, const Depths& depths,
                                                      double fmOffset) noexcept
    {
        const auto value = copyAt (copies.frames[0], copies.phases[0], fmOffset + depths.feedback * copies.feedback[0],
                                   copies.bendOf (0), depths.fold);
        copies.phases[0] = wrap (copies.phases[0] + copies.steps[0]);
        copies.feedback[0] = static_cast<float> (0.5 * (value + copies.lastValues[0]));
        copies.lastValues[0] = static_cast<float> (value);
        return { static_cast<float> (value) * unison.gains[0][0], static_cast<float> (value) * unison.gains[0][1] };
    }

    [[nodiscard]] static forcedinline Stereo playLanes (Copies& copies, size_t count, const Depths& depths,
                                                        double fmOffset) noexcept
    {
        auto lefts = splat (0.0f);
        auto rights = splat (0.0f);

        for (size_t first = 0; first < count; first += laneCount)
        {
            const auto phase = advance (copies.phases.data() + first, copies.steps.data() + first);
            const auto value = copiesAt (copies, phase, Lanes::fromRawArray (copies.feedback.data() + first),
                                         static_cast<float> (fmOffset), static_cast<float> (depths.feedback),
                                         depths.fold, first, std::min (laneCount, count - first));
            const auto last = Lanes::fromRawArray (copies.lastValues.data() + first);
            (splat (0.5f) * (value + last)).copyToRawArray (copies.feedback.data() + first);
            value.copyToRawArray (copies.lastValues.data() + first);
            lefts += value * Lanes::fromRawArray (copies.leftGains.data() + first);
            rights += value * Lanes::fromRawArray (copies.rightGains.data() + first);
        }

        return { lefts.sum(), rights.sum() };
    }

    // The copies with FM, Feedback, Sync or shaping, `factor` subsamples a sample, into `render`. `inputs` are the FM
    // and Sync inputs, or nullptr.
    void renderFull (int numSamples, int factor, double rate, const Unison& unison, Shape shape, const Signals& signals,
                     const Fixed& fixed, const std::array<const float*, 2>& inputs,
                     const std::array<float*, 2>& render) noexcept
    {
        const auto [fm, sync] = inputs;
        Copies copies;
        copies.phases = m_phases;
        copies.feedback = m_feedback;
        copies.lastValues = m_lastValues;

        for (size_t i = 0; i < unison.count; ++i)
        {
            copies.leftGains[i] = unison.gains[i][0];
            copies.rightGains[i] = unison.gains[i][1];
        }

        const auto starts = m_starts;
        auto lastFm = m_lastFm;

        // The pitch usually holds still for many samples (a note's pitch): its exponential, and the copies' phase steps
        // and table levels, are worked out again only when it changes; their frames when the level or the position does.
        Recent pitch;
        auto framesPosition = -1.0;

        // How the cycles are read, worked out again when the pitch or the Phase distortion changes.
        copies.shape = phaseShape();
        Recent bend;
        CopyFloats levelRatios {};
        auto bendStale = false;

        const auto feedbackFollows = params().get (feedbackLevelParam) >= toggleThreshold;
        Recent level;
        auto levelGain = 1.0;

        for (int s = 0; s < numSamples; ++s)
        {
            const auto pitchValue = valueAt (signals.pitch, s, fixed.pitch);
            const auto fineValue = valueAt (signals.fine, s, fixed.fine);

            if (pitch.changed (pitchValue, fineValue))
            {
                tuneCopies (copies, unison, frequencyOf (pitchValue, fineValue), rate);
                framesPosition = -1.0;
                levelRatios = {};
                bendStale = true;
            }

            auto depths = depthsAt (signals, fixed, s);
            auto basesStale = false;

            if (copies.shape == PhaseShape::saw)
            {
                copies.knee = 0.5 - kneeRange * depths.distortion;
            }
            else if (bend.changed (static_cast<float> (depths.distortion), 0.0f) || bendStale)
            {
                if (bendCopies (copies, unison.count, depths.distortion, rate, levelRatios))
                    framesPosition = -1.0;

                bendStale = false;
                basesStale = true;
            }

            shape.position =
                std::clamp (static_cast<double> (valueAt (signals.position, s, fixed.position)) / 100.0, 0.0, 1.0);

            if (! juce::exactlyEqual (shape.position, framesPosition))
            {
                framesPosition = shape.position;

                for (size_t i = 0; i < unison.count; ++i)
                    copies.frames[i] = framesOf (shape, copies.levels[i]);

                basesStale = true;
            }

            if (basesStale)
                setBases (copies, unison.count);

            if (feedbackFollows)
            {
                const auto levelDb = valueAt (signals.level, s, fixed.level);

                if (level.changed (levelDb, 0.0f))
                    levelGain = static_cast<double> (dbToGain (levelDb));

                depths.feedback *= levelGain;
            }

            // The FM input, at this rate: a straight line from the last base-rate sample to this one.
            const auto fmFrom = lastFm;
            const auto fmTo = valueAt (fm, s, 0.0f);
            lastFm = fmTo;

            // The rising zero crossing on Sync that this sample follows, one late (beforeRestart), and the next one.
            const auto reset = resetAt (m_crossing, factor);
            m_crossing = syncCrossing (valueAt (sync, s, 0.0f));
            const auto next = resetAt (m_crossing, factor);

            for (int j = 0; j < factor; ++j)
            {
                const auto fmValue = static_cast<double> (
                    fmFrom + (fmTo - fmFrom) * static_cast<float> (j + 1) / static_cast<float> (factor));
                const auto fmOffset = depths.fm * fmValue;
                const auto index = static_cast<size_t> (s) * static_cast<size_t> (factor) + static_cast<size_t> (j);
                Stereo sum;

                if (reset.has_value() && reset->first == j)
                    sum = playRestarted (copies, unison, starts, reset->second, depths, fmOffset);
                else if (unison.count == 1)
                    sum = playOne (copies, unison, depths, fmOffset);
                else
                    sum = playLanes (copies, unison.count, depths, fmOffset);

                const auto& upcoming = j + 1 < factor ? reset : next;

                if (upcoming.has_value() && upcoming->first == (j + 1) % factor)
                {
                    const auto early = beforeRestart (copies, unison, starts, upcoming->second, depths, fmOffset);
                    sum.left += early.left;
                    sum.right += early.right;
                }

                render[0][index] = sum.left;
                render[1][index] = sum.right;
            }
        }

        m_phases = copies.phases;
        m_feedback = copies.feedback;
        m_lastValues = copies.lastValues;
        m_lastFm = lastFm;
    }

    // The level, after the decimation, at the base rate. An unmodulated level is worked out once.
    // Settled within a millionth, it snaps to its gain, and the block is one multiplication.
    void applyLevel (const std::array<float*, 2>& out, int numSamples, const float* signal, float own) noexcept
    {
        if (signal == nullptr)
        {
            m_levelGain = dbToGain (own);

            if (std::abs (m_level - m_levelGain) <= 1.0e-6f * m_levelGain)
            {
                m_level = m_levelGain;
                juce::FloatVectorOperations::multiply (out[0], m_level, numSamples);
                juce::FloatVectorOperations::multiply (out[1], m_level, numSamples);
                return;
            }
        }

        // Kept local: a member could be overwritten by the stores to the output, as far as the compiler knows.
        Recent level;
        auto current = m_level;
        auto gain = m_levelGain;

        for (int s = 0; s < numSamples; ++s)
        {
            const auto levelDb = valueAt (signal, s, own);

            if (level.changed (levelDb, 0.0f))
                gain = dbToGain (levelDb);

            current += (gain - current) * m_levelCoefficient;
            out[0][s] *= current;
            out[1][s] *= current;
        }

        m_level = current;
        m_levelGain = gain;
    }

    // Four copies' values at one subsample of the full path, `count` of them real: each read at its phase moved by the
    // FM and its feedback, bent by Phase distortion, then folded. The phases move in the lanes; the table is read for
    // one copy at a time.
    [[nodiscard]] static Lanes copiesAt (const Copies& copies, Lanes phase, Lanes feedback, float fmOffset,
                                         float feedbackDepth, double foldAmount, size_t first, size_t count) noexcept
    {
        const auto readAll = [&] (Lanes at)
        {
            alignas (16) std::array<float, laneCount> points {};
            alignas (16) std::array<float, laneCount> values {};
            at.copyToRawArray (points.data());

            for (size_t k = 0; k < count; ++k)
                values[k] = wavetable::read (copies.frames[first + k], static_cast<double> (points[k]));

            return Lanes::fromRawArray (values.data());
        };

        auto t = wrap (phase + splat (fmOffset) + feedback * feedbackDepth);
        auto value = splat (0.0f);

        if (copies.shape != PhaseShape::saw)
        {
            const Bend<Lanes> bend { copies.shape, copies.knee, copies.wet,
                                     Lanes::fromRawArray (copies.ratios.data() + first),
                                     Lanes::fromRawArray (copies.bases.data() + first) };
            value = throughShape (bend, t, readAll);
        }
        else
        {
            if (copies.knee < 0.5)
            {
                const auto k = static_cast<float> (copies.knee);
                const auto half = splat (0.5f);
                t = select (Lanes::lessThan (t, splat (k)), t * (0.5f / k),
                            half + (t - splat (k)) * (0.5f / (1.0f - k)));
            }

            value = readAll (t);
        }

        if (foldAmount > 0.0)
        {
            const auto drive = static_cast<float> (1.0 + foldGainRange * foldAmount);
            const auto wet = static_cast<float> (std::min (1.0, foldWetRate * foldAmount));
            value = value + (sineOfCycles (value * (0.25f * drive)) - value) * wet;
        }

        return value;
    }

    // copiesAt() for one copy, in double: its folded value.
    [[nodiscard]] static double copyAt (const wavetable::Frames& frames, double phase, double offset,
                                        const Bend<double>& bend, double foldAmount) noexcept
    {
        return fold (throughBend (frames, bend, wrap (phase + offset)), foldAmount);
    }

    // A copy at the subsample Sync restarts it in: its naive value carries on from the start, and polyBLEP rounds the
    // step off, here and in the subsample before (beforeRestart). Returns the folded value; moves the phase on.
    [[nodiscard]] static double restart (const wavetable::Frames& frames, double fraction, double& phase, double start,
                                         double step, double offset, const Bend<double>& bend,
                                         double foldAmount) noexcept
    {
        const auto jump = restartJump (frames, fraction, phase, start, step, offset, bend);
        phase = wrap (start + (1.0 - fraction) * step);
        const auto x = 1.0 - fraction; // samples since the step
        const auto value = throughBend (frames, bend, wrap (phase + offset)) + jump / 2.0 * (x + x - x * x - 1.0);
        phase = wrap (phase + step);
        return fold (value, foldAmount);
    }

    // Picks the table the Table choice and a file ask for: a built-in at once, kept for good; or the drawn cycle or the
    // file from the builder, which is asked only for a new recipe. Message thread.
    void requestTable()
    {
        const auto choice = std::clamp (static_cast<int> (std::lround (params().get (tableParam))), 0,
                                        static_cast<int> (tableChoices.size()) - 1);

        if (! m_hasFile && choice != drawnTable)
        {
            m_builtin.store (wavetable::builtinTable (builtinOf (choice)));
            return;
        }

        m_builtin.store (nullptr);
        wavetable::Recipe recipe;

        if (m_hasFile)
        {
            recipe.kind = wavetable::Kind::file;
            recipe.source = m_source;
            const auto size = static_cast<size_t> (std::max (std::lround (params().get (frameSizeParam)), 0L));
            recipe.fileFrameLength =
                size < wavetable::fileFrameLengths.size() ? wavetable::fileFrameLengths[size] : wavetable::eachCycle;
        }
        else
        {
            recipe.kind = wavetable::Kind::curve;
            recipe.curve = m_curve;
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
        // Spread evenly from -1 to 1 across the copies.
        const auto position = [&result] (size_t i)
        {
            return result.count > 1 ? 2.0 * static_cast<double> (i) / static_cast<double> (result.count - 1) - 1.0
                                    : 0.0;
        };

        for (size_t i = 0; i < result.count; ++i)
        {
            // Detuned by half the detune each way, and panned by the spread.
            result.ratios[i] = std::exp2 (position (i) * detune / 2.0 / 1200.0);
            const auto pan = panGains (static_cast<float> (position (unisonPlace (i, result.count))) * spread);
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
    // With a Random phase, every copy starts somewhere in that share of a cycle around the phase parameter instead,
    // differently for every note, so unison copies don't phase the same way at every attack; the golden ratio then only
    // moves them within the range. Free-running copies start at random phases. The random values come from the
    // node's seed (docs/design/voice-instrument-roadmap.md, A3): a note gets the same ones on every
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

        for (size_t i = 0; i < m_phases.size(); ++i)
        {
            const auto value = static_cast<double> (phases.unit());
            const auto offset = golden * static_cast<double> (i);
            const auto around = wrap (offset + value + 0.5) - 0.5; // -0.5..0.5
            const auto placed = wrap (start + (randomness > 0.0 ? randomness * around : offset));
            m_phases[i] = free ? value : placed;
            m_starts[i] = m_phases[i];
        }
    }

    // The frames a copy reads at a band-limited level and the shape's position; none before there is a table.
    [[nodiscard]] static wavetable::Frames framesOf (const Shape& shape, int level) noexcept
    {
        return shape.table != nullptr ? wavetable::framesAt (*shape.table, level, shape.position)
                                      : wavetable::Frames {};
    }

    double m_sampleRate = 48000.0;
    std::array<double, maxUnison> m_phases {};
    std::array<double, maxUnison> m_starts {}; // where each copy started, which Sync restarts it at (C3)
    // Per copy, in float for the full path's lanes: its feedback signal (its last two outputs' average) and its last
    // output.
    CopyFloats m_feedback {};
    CopyFloats m_lastValues {};
    std::vector<double> m_frequencies; // the plain copies' frequency at each sample of a block
    float m_lastFm = 0.0f;             // the FM input's last base-rate sample
    float m_lastSync = 0.0f;           // and the Sync input's
    std::optional<double> m_crossing;  // where Sync crossed zero before that sample, if it did (syncCrossing)
    bool m_modulated = false;          // FM, Feedback, Sync or shaping has been in use since the last reset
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

    // The tables (A7). The audio thread reads m_builtin and m_tables->exchange and has m_lastBuiltin; the rest is the
    // message thread's.
    std::atomic<const wavetable::Table*> m_builtin { nullptr }; // a built-in table, which lives as long as the program
    const wavetable::Table* m_lastBuiltin = nullptr;            // the last one played; the audio thread's
    std::shared_ptr<wavetable::Inbox> m_tables = std::make_shared<wavetable::Inbox>();
    std::optional<wavetable::Recipe> m_requested;
    std::shared_ptr<const AudioSource> m_source;
    Curve m_curve;
    bool m_hasFile = false;
};
} // namespace

juce::var oscillatorTable (const std::map<juce::String, double>& params)
{
    // 64 harmonics on 128 values.
    constexpr int level = 3;
    constexpr int stride = 16;
    static_assert (wavetable::topHarmonics >> level == wavetable::frameLength / stride / 2);

    const auto found = params.find ("table");
    const auto choice = found == params.end() ? 0
                                              : std::clamp (static_cast<int> (std::lround (found->second)), 0,
                                                            static_cast<int> (tableChoices.size()) - 1);

    if (choice == drawnTable)
        return {};

    const auto& table = *wavetable::builtinTable (builtinOf (choice));
    juce::Array<juce::var> positions;
    juce::Array<juce::var> cycles;
    positions.ensureStorageAllocated (table.frames);
    cycles.ensureStorageAllocated (table.frames * wavetable::frameLength / stride);

    for (int frame = 0; frame < table.frames; ++frame)
    {
        positions.add (100.0 * frame / std::max (table.frames - 1, 1));
        const auto* cycle = table.cycle (frame, level);

        // Three decimals are all a picture can show.
        for (int i = 0; i < wavetable::frameLength; i += stride)
            cycles.add (std::round (1000.0 * static_cast<double> (cycle[i])) / 1000.0);
    }

    return makeObject ({ { "x", positions }, { "y", cycles } });
}

void registerOscillator (NodeRegistry& registry)
{
    registry.add (oscillatorDescriptor, [] { return std::make_unique<OscillatorNode>(); });
}

} // namespace dawg
