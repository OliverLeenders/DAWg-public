#include "WindNode.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

// Lips (docs/design/sound-nodes.md, ND16): a trumpet or a trombone.
//
// The breath pushes a pair of lips open, which spring back: a mass on a spring, tuned a little below the note. How much air gets
// through depends on how far they are open and on the pressure on either side, as in Reed, and what comes back from the bell keeps
// them swinging. A bell sends the lows back and lets the highs out, so the pipe is a delay line of one period with a low-pass at its
// end, and what the low-pass holds back is what one hears.
//
// A loud wave gets steeper on its way through a long narrow pipe, as its peaks travel faster than its troughs. That is what makes
// brass blare. Those numbers and the instrument's own resonances were fitted to recordings of every note at three strengths.

namespace dawg
{

namespace
{
using namespace wind;

constexpr std::array<PortInfo, 1> audioIn { { { PortType::audio, "Audio", 1 } } };
constexpr auto inputs = withModulationInputs (audioIn);
constexpr std::array<PortInfo, 1> audioOut { { { PortType::audio, "Audio", 1 } } };

constexpr std::array<const char*, 2> hornChoices { "Trumpet", "Trombone" };

constexpr std::array<ParamInfo, 8> lipsParams { {
    { "horn", "Horn", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, hornChoices },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "breath", "Breath", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },
    { "press", "Press", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "tone", "Tone", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "blare", "Blare", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "air", "Air", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
} };

enum LipsParam : size_t
{
    pressParam = breathParam + 1,
    toneParam,
    blareParam,
};

const NodeDescriptor lipsDescriptor {
    nodetype::lips, "Lips", inputs, audioOut, lipsParams, true, NodeCategory::effect
};

// A resonance of the instrument: how much louder it is at half strength, and how much that grows with the strength.
struct Resonance
{
    double frequency;
    double q;
    double level;
    double levelPerStrength;
};

// An instrument.
struct Horn
{
    double ratio; // the lips' own frequency, of the note's
    double q;
    double open;  // how far they are open without breath
    double yield; // how much the breath opens them
    double width; // how much air they let through, at C4
    double widthPerOctave;
    double narrowing; // how much less from an octave and a half above it on, per octave
    double help;      // how much wider they are while a note gets going
    double softest;   // the breath's pressure at the softest note, of the loudest's
    double curve;     // how it grows from there
    double cutoff;    // of what the bell sends back
    double loss;
    double steepening; // in seconds at full pressure, at C4
    double steepeningPerOctave;

    double bellCutoff; // of what gets out of it
    double bellQ;
    Resonance low;
    Resonance high;
    double lowPass;            // at full strength
    double lowPassPerStrength; // in octaves

    std::array<double, 16> sharp; // see sharpBy()
    std::array<double, 13> level; // see levelOf()
};

constexpr Horn trumpet { .ratio = 0.901486,
                         .q = 10.4697,
                         .open = -0.045013,
                         .yield = 1.06714,
                         .width = 0.2,
                         .widthPerOctave = 1.0,
                         .narrowing = 0.0,
                         .help = 8.0,
                         .softest = 0.255884,
                         .curve = 0.4,
                         .cutoff = 2102.42,
                         .loss = 0.99,
                         .steepening = 39.79e-6,
                         .steepeningPerOctave = -2.0,
                         .bellCutoff = 1395.08,
                         .bellQ = 2.0,
                         .low = { 400.0, 0.614676, 10.8286, 9.73 },
                         .high = { 3865.79, 0.588516, 2.9761, 12.4178 },
                         .lowPass = 12143.4,
                         .lowPassPerStrength = 3.0,
                         .sharp = { 136.073, 96.858, -6.688, -179.838, 5.22, -9.94, 130.706, -250.899, 555.869, 23.643,
                                    12.32, 4.024, -0.392, 0.196, 1.068, -0.105 },
                         .level = { 3.493, -6.616, 1.648, 0.027, -19.924, 2.865, -1.139, 4.867, 0.249, 7.381, -2.824,
                                    -0.516, 1.839 } };

constexpr Horn trombone { .ratio = 0.857535,
                          .q = 4.25644,
                          .open = 0.00613772,
                          .yield = 1.4004,
                          .width = 0.835557,
                          .widthPerOctave = -0.26261,
                          .narrowing = 1.5,
                          .help = 3.0,
                          .softest = 0.104136,
                          .curve = 1.04197,
                          .cutoff = 946.642,
                          .loss = 0.977876,
                          .steepening = 404.24e-6,
                          .steepeningPerOctave = -0.07015,
                          .bellCutoff = 200.0,
                          .bellQ = 0.504593,
                          .low = { 1132.03, 0.429239, 6.53537, -1.3625 },
                          .high = { 4597.84, 0.4, 2.58425, 14.0 },
                          .lowPass = 4683.19,
                          .lowPassPerStrength = 3.0,
                          .sharp = { 280.249, 204.347, 19.785, -275.697, -36.031, 27.953, -334.316, -345.314, 459.243,
                                     55.086, 7.205, -0.002, 6.899, -4.074, -8.02, 5.319 },
                          .level = { -1.328, -0.519, 1.859, 0.391, -16.265, -2.828, -2.262, 4.418, 2.912, 4.133, -0.208,
                                     -2.475, 1.566 } };

constexpr double shortestDelay = 2.0;
constexpr double softestBreath = 0.15; // the breath up to which no note speaks

// The filters what is heard goes through, one after another.
enum Stage : size_t
{
    bellStage,
    lowStage,
    highStage,
    passStage,
    numStages,
};

// Everything the loop runs on that moves to a new value over 16 samples, so that nothing clicks.
enum Moving : size_t
{
    delayMoving, // samples
    breathMoving,
    widthMoving,
    keptMoving, // how much of the wave the bell and the lips send back
    airMoving,
    outsideMoving, // the air that is heard beside the horn
    steepeningMoving,
    levelMoving,
    stageMoving, // from here on four for each stage
};

constexpr size_t numMoving = stageMoving + Stages::perStage * numStages;

struct Plan
{
    std::array<double, numMoving> moving {};

    double loss = 0.0;   // the bell's low-pass, by how much of the way it goes in a sample
    double steady = 0.0; // the same of the high-pass in the loop
    double turn = 0.0;   // of the lips, in a sample
    double help = 0.0;   // how much wider the lips are while a note gets going
    double follow = 0.0; // how fast the loop hears how loud it is
};

[[nodiscard]] const Horn& hornOf (const Values& values) noexcept
{
    return std::lround (values[choiceParam]) == 1 ? trombone : trumpet;
}

// The note, up to C7, above which these horns don't play.
[[nodiscard]] double noteOf (const Values& values, double sampleRate) noexcept
{
    constexpr double highestNote = 2093.005;
    return std::min (frequencyOf (values, sampleRate), highestNote);
}

// About the higher of two, with a round corner.
[[nodiscard]] double higherOf (double a, double b) noexcept
{
    return std::sqrt (std::hypot (a * a, b * b));
}

[[nodiscard]] double square (double x) noexcept
{
    return x * x;
}

// By how many cents a note comes out sharper than the pipe is long. The lips swing above their own frequency, which takes the pipe
// ahead by an angle: the less of the wave the bell sends back, the more. `leak` is that much, (1 - r^2) / 2r. How far the angle is
// depends on how the lips are blown and pressed, for which there is no sum: the weights were fitted until every note was in tune.
[[nodiscard]] double sharpBy (const std::array<double, 16>& a, double leak, double octaves, double push,
                              double press) noexcept
{
    return leak
               * (a[0] + push * (a[1] + push * a[2]) + press * (a[3] + push * a[4] + press * a[5])
                  + leak * (a[6] + push * a[7] + press * a[8]))
           + a[9] + octaves * (a[10] + octaves * a[11]) + push * (a[12] + octaves * a[13])
           + press * (a[14] + octaves * a[15]);
}

// How many decibels a note is turned up by, so that a scale is even: fitted as well.
[[nodiscard]] double levelOf (const std::array<double, 13>& a, double octaves, double push, double press) noexcept
{
    const auto x = octaves;
    return a[0] + x * (a[1] + x * (a[2] + x * a[3])) + push * (a[4] + x * (a[5] + x * a[6]))
           + push * push * (a[7] + x * a[8]) + press * (a[9] + x * a[10] + push * a[11] + press * a[12]);
}

[[nodiscard]] Plan planFor (const Values& values, double sampleRate) noexcept
{
    const auto& with = hornOf (values);
    const auto note = noteOf (values, sampleRate);
    const auto octaves = std::log2 (note / 261.6255653);

    // Up to the softest note the breath only gets as strong as it takes; from there on it also plays louder.
    const auto breath = shareOf (values[breathParam]);
    const auto blown = std::min (1.0, breath / softestBreath);
    const auto strength = std::max (0.0, (breath - softestBreath) / (1.0 - softestBreath));
    constexpr double rounded = 0.03;
    const auto from = std::pow (rounded, with.curve);
    const auto push =
        (std::pow (strength + rounded, with.curve) - from) / (std::pow (1.0 + rounded, with.curve) - from);
    const auto pressure = std::pow (with.softest, 1.0 - push);
    const auto press = shareOf (values[pressParam]) - 0.5;

    // The horn and the lips are both tuned down by as much as the note would come out sharp.
    Plan plan;
    plan.loss =
        onePole (higherOf (with.cutoff, note * (1.35 + 1.3 * std::clamp (octaves - 1.0, 0.0, 1.0))), sampleRate);
    const auto sentBack = with.loss * std::norm (responseOf (plan.loss, twoPi * note / sampleRate));
    const auto leak = (1.0 - sentBack * sentBack) / (2.0 * sentBack);
    const auto frequency = note * std::exp2 (-sharpBy (with.sharp, leak, octaves, push, press) / 1200.0);
    const auto period = sampleRate / frequency;
    const auto w = twoPi / period;

    auto& moving = plan.moving;
    plan.steady = -std::expm1 (-0.03 * w);
    plan.turn = 2.0 * std::tan (0.5 * w * with.ratio);
    plan.help = with.help * std::exp2 (1.5 * std::max (0.0, -1.0 - octaves));
    plan.follow = -std::expm1 (-0.08 * w);

    // The lips were fitted to a pipe that is a little shorter than the note.
    constexpr double early = 1.0 / 48000.0;
    moving[delayMoving] = std::max (shortestDelay, period - 2.0 * lagOf (plan.loss, w) - early * sampleRate);
    moving[breathMoving] = blown * pressure;

    // Without breath the lips lie open on the mouthpiece and let the note die away.
    moving[keptMoving] = with.loss * (0.75 + 0.25 * blown);
    moving[widthMoving] = with.width
                          * std::exp2 (with.widthPerOctave * std::clamp (octaves, -1.2, 2.2) - 2.0 * press
                                       - with.narrowing * std::max (0.0, octaves - 1.8));

    // At 30 % the air is what the recordings have.
    const auto air = shareOf (values[airParam]) / 0.3;
    moving[airMoving] = 0.05 * air * air;
    moving[outsideMoving] = blown * air * air * gainOf (12.0 * strength - 50.0);

    // Up to 50 % Blare is what the instrument does by itself, and beyond that more, as if it were blown too hard.
    const auto blare = 2.0 * shareOf (values[blareParam]);
    constexpr double most = 0.45e-3;
    const auto steepening = with.steepening * std::exp2 (with.steepeningPerOctave * octaves) * std::min (1.0, blare)
                            + most * std::exp2 (-0.8 * octaves) * square (std::max (0.0, blare - 1.0));

    // The peaks can't get ahead of the troughs by much more than makes the wave a sawtooth.
    const auto sawtooth = 0.22 * period / sampleRate;
    moving[steepeningMoving] = sampleRate * steepening / higherOf (1.0, steepening / sawtooth);

    const auto coefficients = [&] (Stage stage) { return moving.data() + stageMoving + Stages::perStage * stage; };
    const auto bell = [&] (Stage stage, const Resonance& r)
    {
        Stages::bell (coefficients (stage), r.frequency, r.q, r.level + r.levelPerStrength * (strength - 0.5),
                      sampleRate);
    };
    Stages::pass (coefficients (bellStage), with.bellCutoff, with.bellQ, sampleRate);
    bell (lowStage, with.low);

    // The tone tips over at the upper resonance and moves the low-pass. Without Blare the resonance opens up less with the breath.
    const auto tone = shareOf (values[toneParam]) - 0.5;
    auto high = with.high;
    high.level += 14.0 * tone - 0.7 * strength * high.levelPerStrength * std::max (0.0, 1.0 - blare);
    bell (highStage, high);
    const auto lowPass = with.lowPass * std::exp2 (with.lowPassPerStrength * (strength - 1.0));
    Stages::pass (coefficients (passStage), lowPass * std::exp2 (4.0 * tone), 0.5, sampleRate);
    moving[levelMoving] = gainOf (levelOf (with.level, octaves, push, press));
    return plan;
}

// The horn and its player's lips: the loop, which the node and its panel's picture run.
class Loop
{
public:
    void prepare (double sampleRate)
    {
        m_sampleRate = sampleRate;
        m_pipe.prepare (sampleRate);

        // The noise of the air: broad, without rumble.
        m_hiss = static_cast<float> (onePole (5000.0, sampleRate));
        m_rumble = static_cast<float> (onePole (500.0, sampleRate));

        constexpr double slurSeconds = 0.006;
        m_slur.prepare (slurSeconds, sampleRate);
        m_dirty = false;
        silence();
    }

    void seed (juce::uint64 value) noexcept { m_random.seed (value); }

    void silence() noexcept
    {
        if (m_dirty)
            m_pipe.clear();

        m_dirty = false;
        m_state = {};
        m_rest.begin();
    }

    [[nodiscard]] bool rests() const noexcept { return ! m_dirty; }

    // Every 16 samples: where the loop has to be 16 samples on. False if there is no breath and nothing left in the pipe.
    [[nodiscard]] bool update (Values now) noexcept
    {
        if (! std::isfinite (m_rest.peak()))
            silence();

        if (m_dirty && m_rest.reached (now[breathParam] > 0.0f, m_pipe.size()))
        {
            silence();
            return false;
        }

        const auto fresh = ! m_dirty;
        m_dirty = true;
        now[pitchParam] = m_slur.next (now[pitchParam], fresh);

        if (fresh || now != m_values)
        {
            m_values = now;
            m_plan = planFor (now, m_sampleRate);
            m_plan.moving[delayMoving] = std::min (m_plan.moving[delayMoving], m_pipe.longest());
        }

        m_moving.moveTo (m_plan.moving, fresh);

        // The breath starts from nothing, however sudden it is.
        if (fresh)
            m_moving.startAt (breathMoving, 0.0f);

        return true;
    }

    // Up to 16 samples.
    void run (const float* in, float* out, int count) noexcept
    {
        const auto& with = hornOf (m_values);
        const auto loss = static_cast<float> (m_plan.loss);
        const auto steady = static_cast<float> (m_plan.steady);
        const auto turn = static_cast<float> (m_plan.turn);
        const auto damping = static_cast<float> (m_plan.turn / with.q);
        const auto follow = static_cast<float> (m_plan.follow);
        const auto open = static_cast<float> (with.open);
        const auto yield = static_cast<float> (with.yield);
        const auto helpWide = static_cast<float> (m_plan.help);
        const auto longest = static_cast<float> (m_pipe.longest());
        auto state = m_state;
        auto now = m_moving.now;
        auto most = m_rest.peak();

        for (int s = 0; s < count; ++s)
        {
            state.hiss += m_hiss * (m_random.bipolar() - state.hiss);
            state.rumble += m_rumble * (state.hiss - state.rumble);
            const auto hiss = state.hiss - state.rumble;
            state.outside += m_hiss * (hiss - state.outside);
            const auto blown = now[breathMoving] * (1.0f + now[airMoving] * hiss) + in[s];

            const auto delay = now[delayMoving];
            const auto far = m_pipe.read (delay);
            state.lost += loss * (far - state.lost);
            state.lostAgain += loss * (state.lost - state.lostAgain);
            state.steady += steady * (state.lostAgain - state.steady);
            const auto back = now[keptMoving] * (state.lostAgain - state.steady);

            // A player helps a note to get going: the lips swing more freely, and wider, for as long as there is little of it.
            state.still += follow * (state.pressure - state.still);
            state.loud += follow * (std::abs (state.pressure - state.still) - state.loud);
            const auto help = std::max (0.0f, 1.0f - helpUntil * state.loud / (std::abs (blown) + nothing));
            state.speed += turn * turn * (yield * (blown - state.pressure) - state.lips)
                           - damping * (1.0f - helpFree * help) * state.speed;
            state.lips += state.speed;
            const auto slit = now[widthMoving] * (1.0f + helpWide * help) * std::max (0.0f, open + state.lips);
            state.pressure = through (slit, blown, 2.0f * back, 1.0f);
            m_pipe.write (state.pressure - back);

            // The peaks come out early and the troughs late, each by where the wave is when it gets there.
            const auto early = [&] (float wave)
            { return m_pipe.read (std::clamp (delay + 1.0f - now[steepeningMoving] * wave, 2.0f, longest)); };
            state.out = early (0.5f * (state.out + early (state.out)));

            state.outLost += loss * (state.out - state.outLost);
            state.outLostAgain += loss * (state.outLost - state.outLostAgain);
            auto heard = state.out - state.outLostAgain;

            const auto filter = [&] (size_t stage)
            {
                const auto* c = now.data() + stageMoving + Stages::perStage * stage;
                auto split = Stages::run (c, state.stages.data() + 2 * stage, heard);
                split.band *= c[3];
                return split;
            };

            const auto lost = filter (bellStage);
            heard -= lost.band + lost.low;
            heard += filter (lowStage).band;
            heard += filter (highStage).band;
            heard = filter (passStage).low;

            out[s] = heard * now[levelMoving] + state.outside * now[outsideMoving];
            most = std::max (most, std::max (std::abs (state.pressure), std::abs (out[s])));

            if (! std::isfinite (state.pressure))
                most = state.pressure;

            for (size_t i = 0; i < numMoving; ++i)
                now[i] += m_moving.step[i];
        }

        m_state = state;
        m_moving.now = now;
        m_rest.note (most);
    }

private:
    struct State
    {
        float lost = 0.0f;
        float lostAgain = 0.0f;
        float steady = 0.0f;
        float pressure = 0.0f; // in the mouthpiece
        float lips = 0.0f;     // how far they are open
        float speed = 0.0f;
        float still = 0.0f; // the pressure without its swings
        float loud = 0.0f;  // how large those are
        float hiss = 0.0f;
        float rumble = 0.0f;
        float outside = 0.0f; // what of it is heard beside the horn, which is softer
        float out = 0.0f;     // at the bell
        float outLost = 0.0f;
        float outLostAgain = 0.0f;
        std::array<float, 2 * numStages> stages {};
    };

    static constexpr float nothing = 1.0e-6f;
    static constexpr float helpUntil = 2.5f; // the breath's pressure over how loud the note is when the help ends
    static constexpr float helpFree = 0.6f;  // how much of the lips' damping it takes away

    double m_sampleRate = 48000.0;
    DelayLine m_pipe;
    float m_hiss = 0.0f;
    float m_rumble = 0.0f;
    Slur m_slur;
    Random m_random;

    Values m_values {}; // what the plan was made for
    Plan m_plan;
    Ramps<numMoving> m_moving;

    State m_state;
    bool m_dirty = false;
    Rest m_rest;
};

} // namespace

void registerLips (NodeRegistry& registry)
{
    registry.add (lipsDescriptor, [] { return std::make_unique<WindNode<Loop>> (lipsDescriptor); });
}

std::vector<ResonatorPartial> lipsPartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto values = valuesFrom (params, lipsDescriptor);
    return harmonicsOf<Loop> (values, noteOf (values, sampleRate), sampleRate);
}

} // namespace dawg
