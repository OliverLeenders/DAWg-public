#include "dawg/BuiltinNodes.h"
#include "dawg/FastMath.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Random.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <vector>

// Partials (docs/design/sound-nodes.md, ND18): an oscillator made of up to 64 sines, each with a pitch, a level and a place of
// its own. A few controls shape them all, so nothing is drawn: a tilt, the even ones against the odd, a stretch, a comb across
// them. What no table can hold is what moves in time: the upper ones come in later and die sooner, and each wanders by itself.
//
// Each sine is a pair of values turned by its frequency's angle at every sample, which is a few multiplications and never jumps
// when the pitch moves. Every 32 samples the angles and levels are worked out again; between, the levels move in a straight line.

namespace dawg
{

namespace
{
using Lanes = juce::dsp::SIMDRegister<float>;
constexpr size_t laneCount = Lanes::size();
static_assert (laneCount == 4);

constexpr size_t maxPartials = 64;
constexpr size_t batch = 2 * laneCount; // partials worked on at once: enough that none waits for its own last result
constexpr int updateInterval = 32;
constexpr float toggleThreshold = 0.5f;

using Values = std::array<float, maxPartials>;

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE splat (float value) noexcept
{
    return Lanes::expand (value);
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE load (const float* values) noexcept
{
    return Lanes::fromRawArray (values);
}

constexpr std::array<ParamInfo, 19> partialsParams { {
    { "partials",
      "Partials",
      1.0f,
      static_cast<float> (maxPartials),
      32.0f,
      ParamKind::integer,
      "",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "level", "Level", -60.0f, 0.0f, -12.0f, ParamKind::continuous, "dB" },
    { "tilt", "Tilt", -24.0f, 6.0f, -6.0f, ParamKind::continuous, "dB/oct" },
    { "oddEven", "Odd/Even", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "stretch", "Stretch", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "comb", "Comb", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "combSpacing", "Spacing", 2.0f, 32.0f, 8.0f, ParamKind::continuous, "" },
    { "combShift", "Shift", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "riseMs", "Rise", 0.0f, 20000.0f, 0.0f, ParamKind::continuous, "ms", 1000.0f },
    { "fall", "Fall", 0.0f, 200.0f, 0.0f, ParamKind::continuous, "dB/s", 12.0f },
    { "levelDrift", "Level drift", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "pitchDrift", "Pitch drift", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "ct", 15.0f },
    { "driftRate", "Drift rate", 0.01f, 20.0f, 0.5f, ParamKind::continuous, "Hz", 0.5f },
    { "width", "Width", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
    { "randomPhase", "Random phase", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum PartialsParam : size_t
{
    partialsParam,
    pitchParam,
    fineParam,
    levelParam,
    tiltParam,
    oddEvenParam,
    stretchParam,
    combParam,
    combSpacingParam,
    combShiftParam,
    riseParam,
    fallParam,
    levelDriftParam,
    pitchDriftParam,
    driftRateParam,
    widthParam,
    randomPhaseParam,
    seedParam,
    newPerPlayParam,
};

constexpr std::array<PortInfo, 0> noBaseInputs {};
constexpr auto partialsInputs = withModulationInputs (noBaseInputs);
constexpr std::array<PortInfo, 1> stereoOutput { { { PortType::audio, "Audio" } } };

const NodeDescriptor partialsDescriptor { nodetype::partials, "Partials", partialsInputs,       stereoOutput,
                                          partialsParams,     true,       NodeCategory::utility };

constexpr float highestPartial = 20000.0f; // Hz
constexpr float fadeFrom = 0.85f;          // of the highest: from there up a partial fades
constexpr float decibelsPerDoubling = 6.0205999f;
constexpr float naturalLogOf2 = 0.6931472f;
constexpr float riseOctaves = 6.0f; // Rise is the time until the 64th partial has come
constexpr float inaudible = 1.0e-6f;

// What gives the partials their levels and their places, apart from the pitch and whatever moves by itself.
struct Character
{
    int partials = 0;
    float tilt = 0.0f;
    float oddEven = 0.0f;
    float stretch = 0.0f;
    float comb = 0.0f;
    float combSpacing = 0.0f;
    float combShift = 0.0f;
    float width = 0.0f;

    [[nodiscard]] bool operator== (const Character& other) const noexcept
    {
        return partials == other.partials && juce::exactlyEqual (tilt, other.tilt)
               && juce::exactlyEqual (oddEven, other.oddEven) && juce::exactlyEqual (stretch, other.stretch)
               && juce::exactlyEqual (comb, other.comb) && juce::exactlyEqual (combSpacing, other.combSpacing)
               && juce::exactlyEqual (combShift, other.combShift) && juce::exactlyEqual (width, other.width);
    }
};

// Where the partials lie and how loud each is, worked out step by step: only what a control changes is done again.
struct Spectrum
{
    Character made; // what it was made for
    size_t count = 0;
    Values ratios {};
    Values tilted {}; // without the comb
    Values level {};  // the power of all together is 1
    Values panLeft {};
    Values panRight {};
};

// What never changes: how far each partial of a plain note lies above the first, and its place at full Width: spread evenly whatever
// their count, the first in the middle.
struct Numbers
{
    Values octaves {};
    Values places {};
};

[[nodiscard]] const Numbers& numbers()
{
    static const auto made = []
    {
        constexpr double goldenRatio = 0.6180339887;
        Numbers n;

        for (size_t k = 1; k < maxPartials; ++k)
        {
            n.octaves[k] = static_cast<float> (std::log2 (static_cast<double> (k + 1)));
            const auto turns = goldenRatio * static_cast<double> (k);
            n.places[k] = static_cast<float> (2.0 * (turns - std::floor (turns)) - 1.0);
        }

        return n;
    }();
    return made;
}

[[nodiscard]] double noteFrequency (float pitch, float fine) noexcept
{
    const auto semitones = pitchSignalCentre + static_cast<double> (pitch) + static_cast<double> (fine) / 100.0;
    return 440.0 * std::exp2 ((semitones - 69.0) / 12.0);
}

// Brings a spectrum up to date. True if anything had changed.
bool shape (Spectrum& spectrum, const Numbers& n, const Character& c) noexcept
{
    const auto was = spectrum.made;

    if (c == was)
        return false;

    const auto recount = c.partials != was.partials;
    spectrum.made = c;
    spectrum.count = static_cast<size_t> (c.partials);

    if (recount || ! juce::exactlyEqual (c.stretch, was.stretch))
    {
        const auto exponent = fastExp2 (std::clamp (c.stretch, -100.0f, 100.0f) / 100.0f);

        for (size_t k = 0; k < (recount ? maxPartials : spectrum.count); ++k)
            spectrum.ratios[k] = fastExp2 (n.octaves[k] * exponent);
    }

    // By the partials' numbers and not their pitch, so Stretch moves them and leaves their levels.
    if (recount || ! juce::exactlyEqual (c.tilt, was.tilt) || ! juce::exactlyEqual (c.oddEven, was.oddEven))
    {
        const auto tilt = std::clamp (c.tilt, -24.0f, 6.0f) / decibelsPerDoubling;
        const auto oddEven = std::clamp (c.oddEven, -100.0f, 100.0f) / 100.0f;
        const auto odd = 1.0f - std::max (oddEven, 0.0f);
        const auto even = 1.0f + std::min (oddEven, 0.0f);
        spectrum.tilted.fill (0.0f);
        spectrum.tilted[0] = 1.0f;

        for (size_t k = 1; k < spectrum.count; ++k)
            spectrum.tilted[k] = fastExp2 (n.octaves[k] * tilt) * (k % 2 == 1 ? even : odd);
    }

    spectrum.level = spectrum.tilted;

    if (c.comb > 0.0f)
    {
        // A cosine across the partials, turned from each to the next.
        constexpr auto twoPi = juce::MathConstants<float>::twoPi;
        const auto depth = 0.5f * std::min (c.comb, 100.0f) / 100.0f;
        const auto step = twoPi / std::max (c.combSpacing, 2.0f);
        const auto stepCosine = std::cos (step);
        const auto stepSine = std::sin (step);
        const auto start = -twoPi * std::clamp (c.combShift, -100.0f, 100.0f) / 100.0f;
        auto cosine = std::cos (start);
        auto sine = std::sin (start);

        for (size_t k = 0; k < spectrum.count; ++k)
        {
            spectrum.level[k] *= std::max (1.0f - depth + depth * cosine, 0.0f);
            const auto turned = cosine * stepCosine - sine * stepSine;
            sine = sine * stepCosine + cosine * stepSine;
            cosine = turned;
        }
    }

    // As loud with any number of partials, however they are shaped.
    auto power = 0.0f;

    for (const auto level : spectrum.level)
        power += level * level;

    const auto scale = power > 1.0e-12f ? 1.0f / std::sqrt (power) : 0.0f;

    for (auto& level : spectrum.level)
        level *= scale;

    if (recount || ! juce::exactlyEqual (c.width, was.width))
    {
        const auto width = std::clamp (c.width, 0.0f, 100.0f) / 100.0f;

        for (size_t k = 0; k < maxPartials; ++k)
        {
            spectrum.panLeft[k] = std::sqrt (1.0f - width * n.places[k]);
            spectrum.panRight[k] = std::sqrt (1.0f + width * n.places[k]);
        }
    }

    return true;
}

// A value for each partial that goes to one random place after another, between -1 and 1, each at a speed of its own.
struct Wander
{
    Values from {};
    Values to {};
    Values at {}; // 0 to 1 of the way
    Values speed {};

    void start (Random& random) noexcept
    {
        for (size_t k = 0; k < maxPartials; ++k)
        {
            from[k] = random.bipolar();
            to[k] = random.bipolar();
            at[k] = random.unit();
            speed[k] = 0.7f + 0.6f * random.unit();
        }
    }

    // Moves the first ones on by some ways, and returns where they are.
    [[nodiscard]] Values move (size_t used, float ways, Random& random) noexcept
    {
        auto furthest = 0.0f;

        for (size_t k = 0; k < used; ++k)
        {
            at[k] += ways * speed[k];
            furthest = std::max (furthest, at[k]);
        }

        if (furthest >= 1.0f)
        {
            for (size_t k = 0; k < used; ++k)
            {
                if (at[k] < 1.0f)
                    continue;

                at[k] -= std::floor (at[k]);
                from[k] = to[k];
                to[k] = random.bipolar();
            }
        }

        Values places {};

        for (size_t k = 0; k < used; ++k)
            places[k] = from[k] + (to[k] - from[k]) * (at[k] * at[k] * (3.0f - 2.0f * at[k]));

        return places;
    }
};

// The sines, and what turns them. In the order of their numbers, padded to batches.
struct Sines
{
    alignas (16) Values re {};
    alignas (16) Values im {};
    alignas (16) Values cosine {};
    alignas (16) Values sine {};
    alignas (16) Values level {}; // now, and how much more with each sample
    alignas (16) Values levelStep {};
    alignas (16) Values left {}; // how much of it goes to each side, and how that moves
    alignas (16) Values right {};
    alignas (16) Values leftStep {};
    alignas (16) Values rightStep {};
};

class PartialsNode final : public Node
{
public:
    PartialsNode()
        : Node (partialsDescriptor),
          m_numbers (numbers())
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = static_cast<float> (spec.sampleRate);
        m_highest = std::min (highestPartial, 0.45f * m_sampleRate);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto& ramp : m_ramps)
            ramp.reset();

        m_started = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            juce::FloatVectorOperations::clear (out[0], context.numSamples);
            juce::FloatVectorOperations::clear (out[1], context.numSamples);
            return;
        }

        // The parameters are applied after prepare(), so what is random is drawn on the first block.
        if (! m_started)
            start();

        for (size_t i = 0; i < m_ramps.size(); ++i)
            m_ramps[i].begin (params().get (pitchParam + i), context.modulatedValues (pitchParam + i));

        for (int s = 0; s < context.numSamples;)
        {
            // Every 32 samples, wherever a block ends.
            const auto updates = m_untilUpdate == 0;

            if (updates)
                m_untilUpdate = updateInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            m_untilUpdate -= count;
            std::array<float, rampCount> now {};

            for (size_t i = 0; i < m_ramps.size(); ++i)
                now[i] = m_ramps[i].advance (s, count);

            if (updates)
                update (now);

            render (out[0] + s, out[1] + s, static_cast<size_t> (count));
            s += count;
        }
    }

private:
    // Every parameter from Pitch to Width can move.
    static constexpr size_t rampCount = widthParam - pitchParam + 1;
    using Now = std::array<float, rampCount>;

    [[nodiscard]] static std::array<ParamRamp, rampCount> makeRamps() noexcept
    {
        std::array<ParamRamp, rampCount> ramps;

        // The pitch follows a note's exactly.
        ramps[pitchParam - pitchParam] = ParamRamp { ParamRamp::Follow::exact };
        ramps[fineParam - pitchParam] = ParamRamp { ParamRamp::Follow::exact };
        return ramps;
    }

    void start() noexcept
    {
        const auto own = params().get (newPerPlayParam) >= toggleThreshold
                             ? freshSeed()
                             : static_cast<juce::uint64> (params().get (seedParam));
        m_random.seed (randomSeed (own));
        const auto scatter = std::clamp (params().get (randomPhaseParam), 0.0f, 100.0f) / 100.0f;

        for (size_t k = 0; k < maxPartials; ++k)
        {
            const auto angle = juce::MathConstants<float>::twoPi * scatter * m_random.unit();
            m_sines.re[k] = std::cos (angle);
            m_sines.im[k] = std::sin (angle);
        }

        m_levels.start (m_random);
        m_pitches.start (m_random);
        m_frequency = 0.0f;
        m_risen = 0.0f;
        m_left.fill (1.0f);
        m_untilUpdate = 0;
        m_snap = true;
        m_started = true;
    }

    void update (const Now& now) noexcept
    {
        const auto value = [&now] (size_t param) { return now[param - pitchParam]; };
        Character c;
        c.partials = juce::jlimit (1, static_cast<int> (maxPartials), juce::roundToInt (params().get (partialsParam)));
        c.tilt = value (tiltParam);
        c.oddEven = value (oddEvenParam);
        c.stretch = value (stretchParam);
        c.comb = value (combParam);
        c.combSpacing = value (combSpacingParam);
        c.combShift = value (combShiftParam);
        c.width = value (widthParam);
        const auto reshaped = shape (m_spectrum, m_numbers, c);

        // Whole batches, and those that are still fading out after Partials went down.
        m_used = (m_spectrum.count + batch - 1) / batch * batch;

        for (size_t b = 0; b < m_sounds.size(); ++b)
            if (m_sounds[b])
                m_used = std::max (m_used, (b + 1) * batch);
        constexpr auto length = static_cast<float> (updateInterval);
        const auto seconds = length / m_sampleRate;
        const auto ways = std::clamp (value (driftRateParam), 0.0f, 20.0f) * seconds;
        const auto pitchDrift = std::clamp (value (pitchDriftParam), 0.0f, 100.0f) / 1200.0f;
        const auto levelDrift = std::clamp (value (levelDriftParam), 0.0f, 100.0f) / 100.0f;
        const auto frequency = static_cast<float> (noteFrequency (value (pitchParam), value (fineParam)));

        auto moves = reshaped;

        if (reshaped || pitchDrift > 0.0f || ! juce::exactlyEqual (pitchDrift, m_pitchDrift)
            || ! juce::exactlyEqual (frequency, m_frequency))
        {
            m_frequency = frequency;
            m_pitchDrift = pitchDrift;
            tune (pitchDrift, ways);
            moves = true;
        }

        const auto levelDb = value (levelParam);

        if (! juce::exactlyEqual (levelDb, m_levelDb))
        {
            m_levelDb = levelDb;
            m_gain = std::pow (10.0f, levelDb / 20.0f);
            moves = true;
        }

        // The partials come in from the lowest up, and what each has lost grows with the time and with its octaves above the
        // first.
        const auto rise = std::max (value (riseParam), 0.0f) / 1000.0f;
        const auto rises = m_risen < riseOctaves;

        if (rises)
            m_risen = rise > seconds ? std::min (m_risen + riseOctaves * seconds / rise, riseOctaves) : riseOctaves;

        const auto falls = fall (std::max (value (fallParam), 0.0f) * seconds / decibelsPerDoubling);

        // Once nothing changes any more, the levels are set one last time to stand still.
        moves = moves || rises || falls || levelDrift > 0.0f;

        if (moves || m_moves)
            setLevels (rises, levelDrift, ways);

        const auto spreads = ! m_snap && ! juce::exactlyEqual (c.width, m_width);

        if (spreads || m_spreads || m_snap)
            setPlaces (spreads);

        m_width = c.width;
        m_moves = moves;
        m_spreads = spreads;
        m_snap = false;
        straighten();
    }

    // Lets the partials lose this many doublings for each octave above the first. True if any is lost.
    [[nodiscard]] bool fall (float doublings) noexcept
    {
        if (! (doublings > 0.0f))
            return false;

        if (! juce::exactlyEqual (doublings, m_falling))
        {
            m_falling = doublings;

            for (size_t k = 0; k < maxPartials; ++k)
                m_keeps[k] = fastExp2 (-doublings * m_numbers.octaves[k]);
        }

        for (size_t k = 0; k < maxPartials; ++k)
            m_left[k] *= m_keeps[k];

        return true;
    }

    // How far each sine turns in a sample, and how much of it is left near the top.
    void tune (float pitchDrift, float ways) noexcept
    {
        alignas (16) Values halves {};
        const auto toHalf = juce::MathConstants<float>::pi / m_sampleRate;
        const auto fadeLength = 1.0f / (m_highest * (1.0f - fadeFrom));

        Values frequencies {};

        for (size_t k = 0; k < m_used; ++k)
            frequencies[k] = m_frequency * m_spectrum.ratios[k];

        if (pitchDrift > 0.0f)
        {
            const auto drifts = m_pitches.move (m_used, ways, m_random);

            // e^x for a twelfth of an octave at most, by series. The first stays, so the note is in tune.
            for (size_t k = 1; k < m_used; ++k)
            {
                const auto x = pitchDrift * naturalLogOf2 * drifts[k];
                frequencies[k] *= 1.0f + x * (1.0f + x * (0.5f + x / 6.0f));
            }
        }

        for (size_t k = 0; k < m_used; ++k)
        {
            m_fades[k] = std::clamp ((m_highest - frequencies[k]) * fadeLength, 0.0f, 1.0f);
            halves[k] = std::min (frequencies[k] * toHalf, juce::MathConstants<float>::halfPi * 0.95f);
        }

        for (size_t k = 0; k < m_spectrum.count; k += laneCount)
        {
            // The sine and the cosine of half the angle by series, up to a quarter turn, then of the whole.
            const auto x = load (halves.data() + k);
            const auto x2 = x * x;
            auto sine = splat (2.7557319e-6f);
            sine = sine * x2 + splat (-1.9841270e-4f);
            sine = sine * x2 + splat (8.3333333e-3f);
            sine = sine * x2 + splat (-1.6666667e-1f);
            sine = x + x * x2 * sine;
            auto cosine = splat (-2.7557319e-7f);
            cosine = cosine * x2 + splat (2.4801587e-5f);
            cosine = cosine * x2 + splat (-1.3888889e-3f);
            cosine = cosine * x2 + splat (4.1666667e-2f);
            cosine = cosine * x2 + splat (-0.5f);
            cosine = splat (1.0f) + cosine * x2;
            (cosine * cosine - sine * sine).copyToRawArray (m_sines.cosine.data() + k);
            (splat (2.0f) * sine * cosine).copyToRawArray (m_sines.sine.data() + k);
        }
    }

    // The levels to reach over the next 32 samples.
    void setLevels (bool rises, float drift, float ways) noexcept
    {
        constexpr auto perSample = 1.0f / static_cast<float> (updateInterval);
        Values level {};

        for (size_t k = 0; k < m_used; ++k)
            level[k] = m_gain * m_fades[k] * m_left[k] * m_spectrum.level[k];

        if (rises)
            for (size_t k = 0; k < m_used; ++k)
                level[k] *= std::clamp (m_risen - m_numbers.octaves[k] + 1.0f, 0.0f, 1.0f);

        if (drift > 0.0f)
        {
            const auto drifts = m_levels.move (m_used, ways, m_random);

            for (size_t k = 0; k < m_used; ++k)
                level[k] *= 1.0f + drift * drifts[k];
        }

        // From where the last ones ended.
        for (size_t k = 0; k < m_used; ++k)
        {
            m_sines.level[k] = m_snap ? level[k] : m_reached[k];
            m_sines.levelStep[k] = (level[k] - m_sines.level[k]) * perSample;
        }

        for (size_t b = 0; b * batch < m_used; ++b)
        {
            auto most = 0.0f;

            for (size_t k = b * batch; k < (b + 1) * batch; ++k)
                most += m_sines.level[k] + level[k];

            m_sounds[b] = most > inaudible;
        }

        m_reached = level;
    }

    // The places to reach over the next 32 samples, or those reached.
    void setPlaces (bool spreads) noexcept
    {
        constexpr auto perSample = 1.0f / static_cast<float> (updateInterval);

        if (! spreads)
        {
            m_sines.left = m_spectrum.panLeft;
            m_sines.right = m_spectrum.panRight;
            return;
        }

        for (size_t k = 0; k < m_used; ++k)
        {
            m_sines.leftStep[k] = (m_spectrum.panLeft[k] - m_sines.left[k]) * perSample;
            m_sines.rightStep[k] = (m_spectrum.panRight[k] - m_sines.right[k]) * perSample;
        }
    }

    // Turning rounds a little each time: back to a length of 1.
    void straighten() noexcept
    {
        for (size_t k = 0; k < m_used; k += laneCount)
        {
            const auto re = load (m_sines.re.data() + k);
            const auto im = load (m_sines.im.data() + k);
            const auto correction = splat (1.5f) - (re * re + im * im) * splat (0.5f);
            (re * correction).copyToRawArray (m_sines.re.data() + k);
            (im * correction).copyToRawArray (m_sines.im.data() + k);
        }
    }

    using Sums = std::array<Lanes, updateInterval>;

    // Up to 32 samples between two updates.
    void render (float* left, float* right, size_t count) noexcept
    {
        Sums lefts;
        Sums rights;
        lefts.fill (splat (0.0f));
        rights.fill (splat (0.0f));

        for (size_t b = 0; b < m_sounds.size(); ++b)
        {
            if (! m_sounds[b])
                continue;

            if (m_spreads)
                turn<true, true> (b * batch, lefts, rights, count);
            else if (m_moves)
                turn<true, false> (b * batch, lefts, rights, count);
            else
                turn<false, false> (b * batch, lefts, rights, count);
        }

        for (size_t i = 0; i < count; ++i)
        {
            left[i] = lefts[i].sum();
            right[i] = rights[i].sum();
        }
    }

    // Turns a batch of sines and adds it up. Each sample needs the one before, so two registers take turns.
    template <bool Moves, bool Spreads>
    void turn (size_t at, Sums& lefts, Sums& rights, size_t count) noexcept
    {
        const auto next = at + laneCount;
        auto re0 = load (m_sines.re.data() + at);
        auto re1 = load (m_sines.re.data() + next);
        auto im0 = load (m_sines.im.data() + at);
        auto im1 = load (m_sines.im.data() + next);
        auto level0 = load (m_sines.level.data() + at);
        auto level1 = load (m_sines.level.data() + next);
        auto left0 = load (m_sines.left.data() + at);
        auto left1 = load (m_sines.left.data() + next);
        auto right0 = load (m_sines.right.data() + at);
        auto right1 = load (m_sines.right.data() + next);
        const auto cosine0 = load (m_sines.cosine.data() + at);
        const auto cosine1 = load (m_sines.cosine.data() + next);
        const auto sine0 = load (m_sines.sine.data() + at);
        const auto sine1 = load (m_sines.sine.data() + next);

        for (size_t i = 0; i < count; ++i)
        {
            const auto out0 = im0 * level0;
            const auto out1 = im1 * level1;
            lefts[i] = lefts[i] + (out0 * left0 + out1 * left1);
            rights[i] = rights[i] + (out0 * right0 + out1 * right1);

            if constexpr (Moves)
            {
                level0 = level0 + load (m_sines.levelStep.data() + at);
                level1 = level1 + load (m_sines.levelStep.data() + next);
            }

            if constexpr (Spreads)
            {
                left0 = left0 + load (m_sines.leftStep.data() + at);
                left1 = left1 + load (m_sines.leftStep.data() + next);
                right0 = right0 + load (m_sines.rightStep.data() + at);
                right1 = right1 + load (m_sines.rightStep.data() + next);
            }

            const auto turned0 = re0 * cosine0 - im0 * sine0;
            const auto turned1 = re1 * cosine1 - im1 * sine1;
            im0 = im0 * cosine0 + re0 * sine0;
            im1 = im1 * cosine1 + re1 * sine1;
            re0 = turned0;
            re1 = turned1;
        }

        re0.copyToRawArray (m_sines.re.data() + at);
        re1.copyToRawArray (m_sines.re.data() + next);
        im0.copyToRawArray (m_sines.im.data() + at);
        im1.copyToRawArray (m_sines.im.data() + next);

        if constexpr (Moves)
        {
            level0.copyToRawArray (m_sines.level.data() + at);
            level1.copyToRawArray (m_sines.level.data() + next);
        }

        if constexpr (Spreads)
        {
            left0.copyToRawArray (m_sines.left.data() + at);
            left1.copyToRawArray (m_sines.left.data() + next);
            right0.copyToRawArray (m_sines.right.data() + at);
            right1.copyToRawArray (m_sines.right.data() + next);
        }
    }

    const Numbers& m_numbers;
    float m_sampleRate = 48000.0f;
    float m_highest = highestPartial;

    Sines m_sines;
    Values m_reached {}; // the levels the last update asked for
    Values m_fades {};
    std::array<bool, maxPartials / batch> m_sounds {}; // whether any partial of the batch is loud enough to hear

    Spectrum m_spectrum;
    Values m_left {};       // of each partial's level after Fall
    Values m_keeps {};      // of that, how much is left after an update
    float m_falling = 0.0f; // the doublings an octave that m_keeps was made for
    float m_frequency = 0.0f;
    float m_pitchDrift = 0.0f;
    float m_risen = 0.0f; // octaves that have come in
    float m_levelDb = std::numeric_limits<float>::max();
    float m_gain = 0.0f;
    size_t m_used = 0; // how many partials are worked on, in whole batches
    float m_width = 0.0f;
    bool m_moves = false;   // whether the levels move until the next update
    bool m_spreads = false; // whether the places do
    int m_untilUpdate = 0;

    Random m_random;
    Wander m_levels;
    Wander m_pitches;
    bool m_started = false; // whether the phases have been drawn
    bool m_snap = true;     // whether the levels jump to where they should be

    std::array<ParamRamp, rampCount> m_ramps = makeRamps(); // from Pitch on, in the order of the parameters
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerPartials (NodeRegistry& registry)
{
    registry.add (partialsDescriptor, [] { return std::make_unique<PartialsNode>(); });
}

std::vector<ResonatorPartial> oscillatorPartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto value = [&params] (size_t index)
    {
        const auto found = params.find (partialsParams[index].id);
        return found != params.end() ? static_cast<float> (found->second) : partialsParams[index].defaultValue;
    };
    Character c;
    c.partials = juce::jlimit (1, static_cast<int> (maxPartials), juce::roundToInt (value (partialsParam)));
    c.tilt = value (tiltParam);
    c.oddEven = value (oddEvenParam);
    c.stretch = value (stretchParam);
    c.comb = value (combParam);
    c.combSpacing = value (combSpacingParam);
    c.combShift = value (combShiftParam);
    c.width = value (widthParam);
    Spectrum spectrum;
    shape (spectrum, numbers(), c);

    constexpr double forever = 1.0e6;
    const auto note = noteFrequency (value (pitchParam), value (fineParam));
    const auto highest = std::min (static_cast<double> (highestPartial), 0.45 * sampleRate);
    const auto fall = static_cast<double> (value (fallParam));
    std::vector<ResonatorPartial> partials;
    partials.reserve (spectrum.count);

    for (size_t k = 0; k < spectrum.count; ++k)
    {
        const auto frequency = note * static_cast<double> (spectrum.ratios[k]);

        if (frequency >= highest)
            break;

        const auto loses = fall * static_cast<double> (numbers().octaves[k]); // dB a second
        partials.push_back ({ frequency, 20.0 * std::log10 (std::max (static_cast<double> (spectrum.level[k]), 1.0e-6)),
                              loses > 60.0 / forever ? 60.0 / loses : forever });
    }

    return partials;
}

} // namespace dawg
