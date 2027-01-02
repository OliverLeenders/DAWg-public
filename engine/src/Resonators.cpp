#include "dawg/BuiltinNodes.h"
#include "dawg/FastMath.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

// Resonators (docs/design/sound-nodes.md, ND4, ND5): a bank of up to 64 partials that its input strikes, each with a pitch, a
// level and a decay of its own.
//
// Each partial is a pair of values that turns by its frequency's angle and shrinks a little at every sample: z = r e^(jw) z + x,
// of which the output takes the imaginary part, so a click starts it at zero. Unlike a two-pole filter it keeps its level while
// the angle moves, and it can't blow up as long as r is below 1. The real part's factor is kept as r cos w - 1: at 20 Hz and a
// decay of a minute r is within 3e-6 of 1, which a float holds too coarsely.
//
// What a model rings at, and how strongly for a strike anywhere on it, comes from the theory of the thing it is named after,
// worked out once into a table that every instance shares.

namespace dawg
{

namespace
{
using Lanes = juce::dsp::SIMDRegister<float>;
constexpr size_t laneCount = Lanes::size();
static_assert (laneCount == 4);

constexpr size_t maxPartials = 64;
constexpr size_t batch = 16; // partials worked on at once: enough that no lane waits for its own last result
constexpr int coefficientInterval = 16;

using Partials = std::array<float, maxPartials>;

// ---------------------------------------------------------------------------------------------------------
// The models.

constexpr std::array<const char*, 7> modelChoices { "String", "Bar", "Tube", "Bell", "Membrane", "Plate", "Semitones" };

enum class Model
{
    string,
    bar,
    tube,
    bell,
    membrane,
    plate,
    semitones,
};

constexpr size_t strikePoints = 129; // from the edge to the middle, close enough for the 64th partial of a string
constexpr double pi = juce::MathConstants<double>::pi;

// One partial of a model: its frequency as octaves from the one that is heard as the note, and its level at each point.
struct Mode
{
    double octaves = 0.0;
    std::array<float, strikePoints> levels {};
};

struct ModelTable
{
    Partials octaves {};
    std::array<Partials, strikePoints> levels {}; // by strike point, then partial; signed
};

// The partials of a model from its lowest: `ratio` to the note, and `level (position)` for a strike from 0 (the edge) to 0.5
// (the middle).
template <typename Level>
[[nodiscard]] Mode modeAt (double ratio, const Level& level)
{
    // At the very edge a string or a skin can't be struck at all; this near to it, it is as if at the edge.
    constexpr double nearestTheEdge = 0.002;
    Mode mode;
    mode.octaves = std::log2 (ratio);

    for (size_t i = 0; i < strikePoints; ++i)
        mode.levels[i] = static_cast<float> (
            level (std::max (nearestTheEdge, 0.5 * static_cast<double> (i) / static_cast<double> (strikePoints - 1))));

    return mode;
}

// A bar that is free at both ends, as a marimba's or a glockenspiel's: cosh (b) cos (b) = 1.
[[nodiscard]] std::vector<Mode> barModes()
{
    constexpr std::array<double, 3> firstRoots { 4.730040744862704, 7.853204624095838, 10.995607838001671 };
    std::vector<Mode> modes;

    for (size_t n = 0; n < maxPartials; ++n)
    {
        const auto b = n < firstRoots.size() ? firstRoots[n] : (static_cast<double> (n) + 1.5) * pi;
        modes.push_back (modeAt (juce::square (b / firstRoots[0]),
                                 [b] (double x)
                                 {
                                     // Far from the other end only this end's part is left, and cosh (b) would drown it.
                                     constexpr double farEnd = 12.0;

                                     if (b > farEnd)
                                         return std::exp (-b * x) + std::cos (b * x) - std::sin (b * x);

                                     const auto sigma = (std::cosh (b) - std::cos (b)) / (std::sinh (b) - std::sin (b));
                                     return std::cosh (b * x) + std::cos (b * x)
                                            - sigma * (std::sinh (b * x) + std::sin (b * x));
                                 }));
    }

    return modes;
}

// A Bessel function of the first kind, as the mean of a cosine over half a turn, which converges at once.
[[nodiscard]] double bessel (int order, double x)
{
    constexpr int points = 64;
    auto sum = 0.5 * (1.0 + (order % 2 == 0 ? 1.0 : -1.0));

    for (int i = 1; i < points; ++i)
    {
        const auto t = pi * i / points;
        sum += std::cos (order * t - x * std::sin (t));
    }

    return sum / points;
}

// A round skin held at its rim: the zeros of the Bessel functions. Struck in the middle only the round modes sound.
[[nodiscard]] std::vector<Mode> membraneModes()
{
    constexpr double firstZero = 2.404825557695773;
    constexpr int orders = 24;
    constexpr double highestZero = 27.0; // there are more than 64 below it
    constexpr double step = 0.25;        // the zeros of one order lie about pi apart
    std::vector<Mode> modes;

    for (int order = 0; order < orders; ++order)
    {
        const auto first = std::max (1.0, static_cast<double> (order)); // none lie below
        const auto steps = static_cast<int> (std::ceil ((highestZero - first) / step));

        for (int part = 0; part < steps; ++part)
        {
            auto low = first + part * step;
            auto high = low + step;

            if (bessel (order, low) * bessel (order, high) >= 0.0)
                continue;

            for (int i = 0; i < 40; ++i)
            {
                const auto middle = 0.5 * (low + high);
                (bessel (order, low) * bessel (order, middle) <= 0.0 ? high : low) = middle;
            }

            // Every mode vibrates with the same energy for the same push: the mean of J² over the disc is this one squared.
            const auto size =
                std::abs (bessel (order + 1, low)) * (order == 0 ? 1.0 : juce::MathConstants<double>::sqrt2 / 2.0);
            modes.push_back (modeAt (low / firstZero, [order, low, size] (double x)
                                     { return bessel (order, low * (1.0 - 2.0 * x)) / size; }));
        }
    }

    return modes;
}

// A plate hinged at its edges, half again as long as it is wide or nearly so, that no two modes agree. The strike moves in
// from a corner.
[[nodiscard]] std::vector<Mode> plateModes()
{
    constexpr double sides = 1.3427;
    constexpr int most = 24;
    std::vector<Mode> modes;

    for (int m = 1; m <= most; ++m)
        for (int n = 1; n <= most; ++n)
            modes.push_back (modeAt ((m * m + n * n / (sides * sides)) / (1.0 + 1.0 / (sides * sides)),
                                     [m, n] (double x)
                                     { return std::sin (m * pi * x) * std::sin (n * pi * (0.09 + 0.82 * x)); }));

    return modes;
}

// A church bell, whose lower partials founders tune: the hum an octave below the note, the prime at it, a minor third (tierce),
// a fifth (quint) and the nominal an octave above; over those the rim's, ever further apart. A cast bell is never quite round,
// so most come in pairs that beat slowly. The levels are those of a clapper at the lip, and higher up the waist the rim's go.
[[nodiscard]] std::vector<Mode> bellModes()
{
    struct Partial
    {
        double ratio;
        double level;
        double nodes; // how many times over it changes sign from the lip to the shoulder
        double split; // how far apart its pair is, as a share of the frequency; 0 is one alone
    };

    std::vector<Partial> partials { { 0.5, 0.8, 0.0, 0.0011 },  { 1.0, 0.55, 0.5, 0.0009 }, { 1.2, 1.0, 0.5, 0.0013 },
                                    { 1.5, 0.3, 1.0, 0.0 },     { 2.0, 1.0, 1.0, 0.0008 },  { 2.52, 0.25, 1.5, 0.0 },
                                    { 2.67, 0.35, 1.5, 0.0007 } };

    constexpr int rimPartials = 16; // with the pairs, enough for a full bank

    for (int j = 1; j <= rimPartials; ++j)
    {
        // 3.0, 4.1, 5.4, 6.7 ... times the note, as measured on many bells, and weaker ones between.
        const auto rim = 2.0 * (1.0 + 0.47 * j + 0.03 * j * j);
        partials.push_back ({ rim, 0.8 / std::sqrt (j), 1.0 + 0.5 * j, j < 6 ? 0.0006 : 0.0 });
        partials.push_back ({ rim * 1.127, 0.25 / std::sqrt (j), 1.5 + 0.5 * j, 0.0 });
        partials.push_back ({ rim * 1.261, 0.17 / std::sqrt (j), 2.0 + 0.5 * j, 0.0 });
    }

    std::vector<Mode> modes;

    for (const auto& partial : partials)
    {
        const auto level = [&partial] (double x) { return partial.level * std::cos (partial.nodes * pi * x); };
        modes.push_back (modeAt (partial.ratio, level));

        if (partial.split > 0.0)
            modes.push_back (
                modeAt (partial.ratio * (1.0 + partial.split), [&level] (double x) { return 0.6 * level (x); }));
    }

    return modes;
}

[[nodiscard]] std::vector<Mode> modesOf (Model model)
{
    std::vector<Mode> modes;

    switch (model)
    {
        case Model::string:
            for (size_t n = 1; n <= maxPartials; ++n)
                modes.push_back (modeAt (static_cast<double> (n),
                                         [n] (double x) { return std::sin (static_cast<double> (n) * pi * x); }));
            break;

        case Model::bar:
            modes = barModes();
            break;

        // A pipe closed at one end, where it is driven from: the odd multiples.
        case Model::tube:
            for (size_t n = 0; n < maxPartials; ++n)
                modes.push_back (modeAt (static_cast<double> (2 * n + 1), [n] (double x)
                                         { return std::cos (static_cast<double> (2 * n + 1) * 0.5 * pi * x); }));
            break;

        case Model::bell:
            modes = bellModes();
            break;
        case Model::membrane:
            modes = membraneModes();
            break;
        case Model::plate:
            modes = plateModes();
            break;

        case Model::semitones:
            for (size_t n = 0; n < maxPartials; ++n)
                modes.push_back (modeAt (std::exp2 (static_cast<double> (n) / 12.0), [] (double) { return 1.0; }));
            break;
    }

    std::ranges::sort (modes, {}, &Mode::octaves);
    return modes;
}

[[nodiscard]] ModelTable tableOf (Model model)
{
    const auto modes = modesOf (model);
    jassert (modes.size() >= maxPartials);
    ModelTable table;

    for (size_t k = 0; k < maxPartials; ++k)
    {
        table.octaves[k] = static_cast<float> (modes[k].octaves);

        for (size_t i = 0; i < strikePoints; ++i)
            table.levels[i][k] = modes[k].levels[i];
    }

    return table;
}

using ModelTables = std::array<ModelTable, modelChoices.size()>;

// Built when the first node is, on the message thread, and shared by all of them.
[[nodiscard]] const ModelTables& modelTables()
{
    static const auto tables = []
    {
        auto built = std::make_unique<ModelTables>();

        for (size_t i = 0; i < built->size(); ++i)
            (*built)[i] = tableOf (static_cast<Model> (i));

        return built;
    }();
    return *tables;
}

// ---------------------------------------------------------------------------------------------------------
// Four lanes of what a bank needs.

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE splat (float value) noexcept
{
    return Lanes::expand (value);
}

[[nodiscard]] forcedinline Lanes JUCE_VECTOR_CALLTYPE load (const float* values) noexcept
{
    return Lanes::fromRawArray (values);
}

// ---------------------------------------------------------------------------------------------------------
// The node.

constexpr std::array<PortInfo, 1> audioIn { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr auto inputs = withModulationInputs (audioIn);
constexpr std::array<PortInfo, 1> audioOut { { { PortType::audio, "Audio" } } }; // stereo, as it spreads the partials

constexpr std::array<ParamInfo, 12> resonatorsParams { {
    { "model", "Model", 0.0f, static_cast<float> (modelChoices.size() - 1), 1.0f, ParamKind::choice, "", 0.0f,
      modelChoices },
    { "partials",
      "Partials",
      4.0f,
      static_cast<float> (maxPartials),
      16.0f,
      ParamKind::integer,
      "",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "stretch", "Stretch", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "decayMs", "Decay", 10.0f, 60000.0f, 2000.0f, ParamKind::continuous, "ms", 1263.5f },
    { "damping", "Damping", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "position", "Position", 0.0f, 50.0f, 20.0f, ParamKind::continuous, "%" },
    { "tone", "Tone", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "width", "Width", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
    { "level", "Level", -48.0f, 48.0f, 0.0f, ParamKind::continuous, "dB" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum ResonatorsParam : size_t
{
    modelParam,
    partialsParam,
    pitchParam,
    fineParam,
    stretchParam,
    decayParam,
    dampingParam,
    positionParam,
    toneParam,
    widthParam,
    levelParam,
    mixParam,
};

const NodeDescriptor resonatorsDescriptor {
    nodetype::resonators, "Resonators", inputs, audioOut, resonatorsParams, true, NodeCategory::effect
};

constexpr float highestPartial = 20000.0f;  // Hz
constexpr float fadeFrom = 0.85f;           // of the highest: from there up a partial fades
constexpr float secondsTo60Db = 6.9077553f; // decays by e^-1 that make 60 dB
constexpr float msPerSecond = 1000.0f;

// At Damping 100 % a partial two octaves up dies 16 times as fast.
constexpr float mostDamping = 2.0f;
constexpr float mostTilt = 1.5f; // octaves of level per octave at Tone 100 %: 9 dB

// The tilt levels off this far up, or Tone would leave nothing but the top.
constexpr float tiltOctaves = 4.0f;

// At Stretch 100 % a partial lies 2^1 times as many octaves from the note.
constexpr float mostStretch = 1.0f;

// A click rings at one level whatever the Decay, so a steady sound grows with it: noise comes out about as loud as it went in at
// the default one, and a single short click needs Level.
constexpr float bankGain = 1.0f / 16.0f;

// What the partials are made of, apart from their pitch.
struct Character
{
    int model = 0;
    int partials = 0;
    float stretch = 0.0f;
    float decayMs = 0.0f;
    float damping = 0.0f;
    float position = 0.0f;
    float tone = 0.0f;
    float width = 0.0f;

    [[nodiscard]] bool operator== (const Character& other) const noexcept
    {
        return model == other.model && partials == other.partials && juce::exactlyEqual (stretch, other.stretch)
               && juce::exactlyEqual (decayMs, other.decayMs) && juce::exactlyEqual (damping, other.damping)
               && juce::exactlyEqual (position, other.position) && juce::exactlyEqual (tone, other.tone)
               && juce::exactlyEqual (width, other.width);
    }
};

// A bank's partials: how far each lies from the note, how fast it dies and how loud it is on each side.
struct Bank
{
    alignas (16) Partials ratios {};
    alignas (16) Partials shrink {}; // r - 1, per sample
    alignas (16) Partials left {};
    alignas (16) Partials right {};
    Partials level {}; // before they are spread
    size_t count = 0;
};

[[nodiscard]] double noteFrequency (float pitch, float fine) noexcept
{
    const auto semitones = pitchSignalCentre + static_cast<double> (pitch) + static_cast<double> (fine) / 100.0;
    return 440.0 * std::exp2 ((semitones - 69.0) / 12.0);
}

// Where partial k sits between left (-1) and right (1) at full Width: spread evenly whatever their count, and the one heard as
// the note in the middle.
[[nodiscard]] float placeOf (size_t k, float octaves) noexcept
{
    constexpr float goldenRatio = 0.6180340f;

    if (std::abs (octaves) < 0.01f)
        return 0.0f;

    const auto turns = goldenRatio * static_cast<float> (k);
    return 2.0f * (turns - std::floor (turns)) - 1.0f;
}

// The partials' state, and what turns them. In order of frequency, padded to batches.
struct Turning
{
    alignas (16) Partials re {};
    alignas (16) Partials im {};
    alignas (16) Partials turnRe {}; // r cos w - 1
    alignas (16) Partials turnIm {}; // r sin w
    alignas (16) Partials left {};
    alignas (16) Partials right {};
};

void shape (Bank& bank, const ModelTables& tables, const Character& c, float sampleRate) noexcept
{
    const auto& table = tables[static_cast<size_t> (c.model)];
    bank.count = static_cast<size_t> (c.partials);

    const auto exponent = fastExp2 (mostStretch * std::clamp (c.stretch, -100.0f, 100.0f) / 100.0f);
    const auto damping = mostDamping * std::clamp (c.damping, 0.0f, 100.0f) / 100.0f;
    const auto tilt = mostTilt * std::clamp (c.tone, -100.0f, 100.0f) / 100.0f;
    const auto width = std::clamp (c.width, 0.0f, 100.0f) / 100.0f;
    const auto rate = secondsTo60Db * msPerSecond / (std::max (c.decayMs, 1.0f) * sampleRate);

    const auto at = std::clamp (c.position, 0.0f, 50.0f) / 50.0f * static_cast<float> (strikePoints - 1);
    const auto first = std::min (static_cast<size_t> (at), strikePoints - 2);
    const auto fraction = at - static_cast<float> (first);
    const auto& before = table.levels[first];
    const auto& after = table.levels[first + 1];
    auto power = 0.0f;

    for (size_t k = 0; k < bank.count; ++k)
    {
        const auto octaves = table.octaves[k] * exponent;
        bank.ratios[k] = fastExp2 (octaves);

        // e^-x - 1, which is within 1e-7 of x for the longest decays.
        const auto x = std::min (rate * fastExp2 (octaves * damping), 4.0f);
        bank.shrink[k] = -x / (1.0f + x * (0.5f + x / 12.0f));

        const auto level =
            (before[k] + (after[k] - before[k]) * fraction) * fastExp2 (std::min (octaves, tiltOctaves) * tilt);
        bank.level[k] = level;
        power += level * level;
    }

    // As loud with any number of partials, struck anywhere, at any Tone.
    const auto scale = power > 1.0e-12f ? 1.0f / std::sqrt (power) : 0.0f;

    for (size_t k = 0; k < maxPartials; ++k)
    {
        if (k >= bank.count)
        {
            bank.level[k] = bank.left[k] = bank.right[k] = 0.0f;
            continue;
        }

        bank.level[k] *= scale;
        const auto pan = width * placeOf (k, table.octaves[k]);
        bank.left[k] = bank.level[k] * std::sqrt (1.0f - pan);
        bank.right[k] = bank.level[k] * std::sqrt (1.0f + pan);
    }
}

class ResonatorsNode final : public Node
{
public:
    ResonatorsNode()
        : Node (resonatorsDescriptor),
          m_tables (modelTables())
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = static_cast<float> (spec.sampleRate);
        m_highest = std::min (highestPartial, 0.45f * m_sampleRate);

        for (auto* ramp : ramps())
            ramp->prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto* ramp : ramps())
            ramp->reset();

        silence();
        m_character = {};
        m_untilUpdate = 0;
        m_levelDb = std::nanf ("");
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const std::array<const float*, 2> dry { in[0], context.channels > 1 && in[1] != nullptr ? in[1] : in[0] };

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < 2; ++ch)
                if (out[ch] != dry[ch])
                    juce::FloatVectorOperations::copy (out[ch], dry[ch], context.numSamples);

            return;
        }

        const std::array<size_t, 10> indices { pitchParam,    fineParam, stretchParam, decayParam, dampingParam,
                                               positionParam, toneParam, widthParam,   levelParam, mixParam };
        const auto all = ramps();

        for (size_t i = 0; i < indices.size(); ++i)
            all[i]->begin (params().get (indices[i]), context.modulatedValues (indices[i]));

        for (int s = 0; s < context.numSamples;)
        {
            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = coefficientInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            m_untilUpdate -= count;

            // The partials move every 16 samples, wherever a block ends.
            Character now;
            const auto pitch = m_pitch.advance (s, count);
            const auto fine = m_fine.advance (s, count);
            now.model = juce::jlimit (0, static_cast<int> (modelChoices.size()) - 1,
                                      juce::roundToInt (params().get (modelParam)));
            now.partials =
                juce::jlimit (1, static_cast<int> (maxPartials), juce::roundToInt (params().get (partialsParam)));
            now.stretch = m_stretch.advance (s, count);
            now.decayMs = m_decay.advance (s, count);
            now.damping = m_damping.advance (s, count);
            now.position = m_position.advance (s, count);
            now.tone = m_tone.advance (s, count);
            now.width = m_width.advance (s, count);

            if (starts)
                update (now, pitch, fine);

            render (dry, out, s, count);
            s += count;
        }
    }

private:
    [[nodiscard]] std::array<ParamRamp*, 10> ramps() noexcept
    {
        return {
            &m_pitch, &m_fine, &m_stretch, &m_decay, &m_damping, &m_position, &m_tone, &m_width, &m_level, &m_mix
        };
    }

    void silence() noexcept
    {
        m_turning.re = {};
        m_turning.im = {};
        m_ringing = false;
    }

    void update (const Character& now, float pitch, float fine) noexcept
    {
        const auto changed = ! (now == m_character);

        if (changed)
        {
            m_character = now;
            shape (m_bank, m_tables, now, m_sampleRate);
        }

        if (! changed && juce::exactlyEqual (pitch, m_tunedPitch) && juce::exactlyEqual (fine, m_tunedFine))
            return;

        m_tunedPitch = pitch;
        m_tunedFine = fine;
        tune (static_cast<float> (noteFrequency (pitch, fine)));
    }

    // The angles for a note, and how much of each partial is left near the top. Those above it are left out: the ratios rise, so
    // they are the last ones.
    void tune (float frequency) noexcept
    {
        const auto fadeLength = 1.0f / (m_highest * (1.0f - fadeFrom));
        m_batches = 0;

        for (size_t k = 0; k < maxPartials; k += laneCount)
        {
            alignas (16) std::array<float, laneCount> fades {};
            auto sounds = false;

            for (size_t lane = 0; lane < laneCount; ++lane)
            {
                const auto f = frequency * m_bank.ratios[k + lane];
                fades[lane] = k + lane < m_bank.count ? std::clamp ((m_highest - f) * fadeLength, 0.0f, 1.0f) : 0.0f;
                sounds = sounds || fades[lane] > 0.0f;
            }

            if (sounds)
                m_batches = k / batch + 1;

            // Half the angle, x, up to a quarter turn: its sine and cosine by series, brought back to a length of exactly 1,
            // since what is over or missing would lengthen or shorten the decay.
            const auto x = Lanes::min (load (m_bank.ratios.data() + k)
                                           * (frequency * juce::MathConstants<float>::pi / m_sampleRate),
                                       splat (juce::MathConstants<float>::halfPi * 0.98f));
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
            const auto correction = splat (1.5f) - (sine * sine + cosine * cosine) * splat (0.5f);
            sine = sine * correction;
            cosine = cosine * correction;

            // r cos w - 1 and r sin w, from the halves.
            const auto shrink = load (m_bank.shrink.data() + k);
            const auto r = splat (1.0f) + shrink;
            (shrink - r * splat (2.0f) * sine * sine).copyToRawArray (m_turning.turnRe.data() + k);
            (r * splat (2.0f) * sine * cosine).copyToRawArray (m_turning.turnIm.data() + k);
            (load (m_bank.left.data() + k) * load (fades.data())).copyToRawArray (m_turning.left.data() + k);
            (load (m_bank.right.data() + k) * load (fades.data())).copyToRawArray (m_turning.right.data() + k);
        }

        // What isn't worked on would come back as it was left.
        for (auto k = m_batches * batch; k < maxPartials; ++k)
            m_turning.re[k] = m_turning.im[k] = 0.0f;
    }

    // Up to 16 samples with the same coefficients.
    void render (const std::array<const float*, 2>& dry, const AudioOutput& out, int start, int count) noexcept
    {
        std::array<float, coefficientInterval> strike {};
        auto heard = m_ringing;

        for (int i = 0; i < count; ++i)
        {
            const auto x = 0.5f * bankGain * (dry[0][start + i] + dry[1][start + i]);
            strike[static_cast<size_t> (i)] = x;
            heard = heard || std::abs (x) > 0.0f;
        }

        std::array<float, coefficientInterval> left {};
        std::array<float, coefficientInterval> right {};

        if (heard)
            ring (strike, left, right, static_cast<size_t> (count));

        for (int i = 0; i < count; ++i)
        {
            const auto levelDb = m_level.next (start + i);

            if (! juce::exactlyEqual (levelDb, m_levelDb))
            {
                m_levelDb = levelDb;
                m_gain = std::pow (10.0f, levelDb / 20.0f);
            }

            const auto mix = std::clamp (m_mix.next (start + i) / 100.0f, 0.0f, 1.0f);
            const auto x = dry[0][start + i];
            const auto y = dry[1][start + i];
            const auto index = static_cast<size_t> (i);
            out[0][start + i] = x + (softLimit (left[index] * m_gain) - x) * mix;
            out[1][start + i] = y + (softLimit (right[index] * m_gain) - y) * mix;
        }
    }

    void ring (const std::array<float, coefficientInterval>& strike, std::array<float, coefficientInterval>& left,
               std::array<float, coefficientInterval>& right, size_t count) noexcept
    {
        std::array<Lanes, coefficientInterval> lefts;
        std::array<Lanes, coefficientInterval> rights;
        lefts.fill (splat (0.0f));
        rights.fill (splat (0.0f));
        auto most = splat (0.0f);

        // 16 partials at a time, which is four registers: each sample needs the one before, so fewer would leave the processor
        // waiting.
        for (size_t b = 0; b < m_batches; ++b)
        {
            const auto at = [b] (const Partials& values, size_t lane)
            { return load (values.data() + b * batch + lane * laneCount); };
            auto re0 = at (m_turning.re, 0);
            auto re1 = at (m_turning.re, 1);
            auto re2 = at (m_turning.re, 2);
            auto re3 = at (m_turning.re, 3);
            auto im0 = at (m_turning.im, 0);
            auto im1 = at (m_turning.im, 1);
            auto im2 = at (m_turning.im, 2);
            auto im3 = at (m_turning.im, 3);
            const std::array<Lanes, 4> cs { at (m_turning.turnRe, 0), at (m_turning.turnRe, 1),
                                            at (m_turning.turnRe, 2), at (m_turning.turnRe, 3) };
            const std::array<Lanes, 4> ss { at (m_turning.turnIm, 0), at (m_turning.turnIm, 1),
                                            at (m_turning.turnIm, 2), at (m_turning.turnIm, 3) };
            const std::array<Lanes, 4> ls { at (m_turning.left, 0), at (m_turning.left, 1), at (m_turning.left, 2),
                                            at (m_turning.left, 3) };
            const std::array<Lanes, 4> rs { at (m_turning.right, 0), at (m_turning.right, 1), at (m_turning.right, 2),
                                            at (m_turning.right, 3) };

            for (size_t i = 0; i < count; ++i)
            {
                const auto x = splat (strike[i]);
                const auto turn = [&x, &cs, &ss] (Lanes& re, Lanes& im, size_t lane)
                {
                    const auto turned = re + (re * cs[lane] - im * ss[lane]) + x;
                    im = im + (im * cs[lane] + re * ss[lane]);
                    re = turned;
                };
                turn (re0, im0, 0);
                turn (re1, im1, 1);
                turn (re2, im2, 2);
                turn (re3, im3, 3);
                lefts[i] += (im0 * ls[0] + im1 * ls[1]) + (im2 * ls[2] + im3 * ls[3]);
                rights[i] += (im0 * rs[0] + im1 * rs[1]) + (im2 * rs[2] + im3 * rs[3]);
            }

            const auto keep = [b] (Partials& values, size_t lane, Lanes lanes)
            { lanes.copyToRawArray (values.data() + b * batch + lane * laneCount); };
            keep (m_turning.re, 0, re0);
            keep (m_turning.re, 1, re1);
            keep (m_turning.re, 2, re2);
            keep (m_turning.re, 3, re3);
            keep (m_turning.im, 0, im0);
            keep (m_turning.im, 1, im1);
            keep (m_turning.im, 2, im2);
            keep (m_turning.im, 3, im3);
            most += Lanes::abs (re0) + Lanes::abs (im0) + Lanes::abs (re1) + Lanes::abs (im1) + Lanes::abs (re2)
                    + Lanes::abs (im2) + Lanes::abs (re3) + Lanes::abs (im3);
        }

        for (size_t i = 0; i < count; ++i)
        {
            left[i] = lefts[i].sum();
            right[i] = rights[i].sum();
        }

        // Died away, below any level Level could bring back: it stops until something strikes it again. An invalid input is
        // passed on, so the track's check finds it and resets the node (S1).
        constexpr float inaudible = 1.0e-9f;
        const auto total = most.sum();
        m_ringing = ! (total < inaudible);

        if (! m_ringing)
            silence();
    }

    const ModelTables& m_tables;
    float m_sampleRate = 48000.0f;
    float m_highest = highestPartial;

    Turning m_turning;
    size_t m_batches = 0;
    bool m_ringing = false;

    Bank m_bank;
    Character m_character; // what the bank was made for, and tuned to
    float m_tunedPitch = 0.0f;
    float m_tunedFine = 0.0f;
    int m_untilUpdate = 0;
    float m_levelDb = 0.0f;
    float m_gain = 1.0f;

    // The pitch glides to a new setting, and follows a note's exactly.
    ParamRamp m_pitch { ParamRamp::Follow::exact };
    ParamRamp m_fine { ParamRamp::Follow::exact };
    ParamRamp m_stretch;
    ParamRamp m_decay;
    ParamRamp m_damping;
    ParamRamp m_position;
    ParamRamp m_tone;
    ParamRamp m_width;
    ParamRamp m_level;
    ParamRamp m_mix;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerResonators (NodeRegistry& registry)
{
    registry.add (resonatorsDescriptor, [] { return std::make_unique<ResonatorsNode>(); });
}

ResonatorSlopes resonatorSlopes()
{
    return { static_cast<double> (mostTilt) * 20.0 * std::log10 (2.0), static_cast<double> (tiltOctaves),
             static_cast<double> (mostDamping), static_cast<double> (mostStretch) };
}

std::vector<ResonatorPartial> resonatorPartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto value = [&params] (size_t index)
    {
        const auto found = params.find (resonatorsParams[index].id);
        return found != params.end() ? static_cast<float> (found->second) : resonatorsParams[index].defaultValue;
    };
    Character c;
    c.model = juce::jlimit (0, static_cast<int> (modelChoices.size()) - 1, juce::roundToInt (value (modelParam)));
    c.partials = juce::jlimit (1, static_cast<int> (maxPartials), juce::roundToInt (value (partialsParam)));
    c.stretch = value (stretchParam);
    c.decayMs = value (decayParam);
    c.damping = value (dampingParam);
    c.position = value (positionParam);
    c.tone = value (toneParam);
    c.width = value (widthParam);
    Bank bank;
    shape (bank, modelTables(), c, static_cast<float> (sampleRate));

    const auto note = noteFrequency (value (pitchParam), value (fineParam));
    const auto highest = std::min (static_cast<double> (highestPartial), 0.45 * sampleRate);
    std::vector<ResonatorPartial> partials;

    for (size_t k = 0; k < bank.count; ++k)
    {
        const auto frequency = note * static_cast<double> (bank.ratios[k]);

        if (frequency >= highest)
            break;

        const auto shrink = -std::log1p (static_cast<double> (bank.shrink[k]));
        partials.push_back ({ frequency,
                              20.0 * std::log10 (std::max (std::abs (static_cast<double> (bank.level[k])), 1.0e-6)),
                              static_cast<double> (secondsTo60Db) / (shrink * sampleRate) });
    }

    return partials;
}

} // namespace dawg
