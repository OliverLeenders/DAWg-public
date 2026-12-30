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

// Reed (docs/design/sound-nodes.md, ND15): a clarinet or a saxophone.
//
// Breath presses on a reed that leaves a slit open into the mouthpiece. How much air gets through depends on how wide the slit is
// and on the pressure on either side of it, and what comes back up the pipe opens and closes the reed: from some breath on, they
// keep each other going, and with a lot of it the reed shuts at every turn. So it is a loop, a delay line for the pipe and the slit
// at its end. A cone is played as a straight pipe that is open at both ends with the reed a third along it, which has the same
// resonances (Benade's "cylindrical saxophone"); so it has two delay lines.
//
// What one hears is what leaves the open end, some of the pressure at the reed, and the instrument's own resonances, which open up
// with the breath. Those numbers were fitted to recordings of every note at three strengths.

namespace dawg
{

namespace
{
using namespace wind;

constexpr std::array<PortInfo, 1> audioIn { { { PortType::audio, "Audio", 1 } } };
constexpr auto inputs = withModulationInputs (audioIn);
constexpr std::array<PortInfo, 1> audioOut { { { PortType::audio, "Audio", 1 } } };

constexpr std::array<const char*, 2> boreChoices { "Straight", "Cone" };

constexpr std::array<ParamInfo, 8> reedParams { {
    { "bore", "Bore", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, boreChoices },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "breath", "Breath", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },
    { "bite", "Bite", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "tone", "Tone", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "twang", "Twang", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "air", "Air", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
} };

enum ReedParam : size_t
{
    biteParam = breathParam + 1,
    toneParam,
    twangParam,
};

const NodeDescriptor reedDescriptor {
    nodetype::reed, "Reed", inputs, audioOut, reedParams, true, NodeCategory::effect
};

// A resonance of the instrument: how much louder it is at half strength, and how much that grows with the strength.
struct Resonance
{
    double frequency;
    double q;
    double level;
    double levelPerStrength;
};

// An instrument. `...PerStrength` is what is added from the softest note that speaks to the loudest.
struct Instrument
{
    double opening; // of the slit, as how much air it lets through
    double openingPerStrength;
    double pressure; // of the breath, in what it takes to shut the reed
    double pressurePerStrength;
    double cutoff; // of what the open end sends back
    double cutoffPerNote;
    double loss;
    double reedFrequency;
    double reedDamping;
    double turbulence;

    double inside; // how much of the pressure at the reed is heard, at C4
    double insidePerOctave;
    double insideCutoff;
    Resonance low;
    Resonance high;
    double lowPass;            // at full strength
    double lowPassPerStrength; // in octaves
    double level;              // dB
    double levelPerStrength;
    double levelPerKey; // above the middle of the keyboard, where soft notes would fade

    std::array<double, 12> heldBack; // see heldBackBy()
};

constexpr Instrument clarinet { .opening = 0.2826,
                                .openingPerStrength = 0.2515,
                                .pressure = 0.4082,
                                .pressurePerStrength = 0.2097,
                                .cutoff = 2009.0,
                                .cutoffPerNote = 1.3104,
                                .loss = 0.9196,
                                .reedFrequency = 2686.0,
                                .reedDamping = 0.3849,
                                .turbulence = 0.02,
                                .inside = -0.4604,
                                .insidePerOctave = -0.2903,
                                .insideCutoff = 9000.0,
                                .low = { 859.0, 0.5, 6.0884, 14.0 },
                                .high = { 3366.0, 1.5778, 14.2172, -10.0 },
                                .lowPass = 5007.0,
                                .lowPassPerStrength = 4.0,
                                .level = -10.0,
                                .levelPerStrength = 0.5,
                                .levelPerKey = 0.0,
                                .heldBack = { -1.0938, 3.8643, 0.0446, 1.3916, -2.8393, 0.2944, -0.4942, 0.0243,
                                              -0.2795, -0.4741, -0.5274, 0.3055 } };

constexpr Instrument saxophone { .opening = 0.9402,
                                 .openingPerStrength = 0.0604,
                                 .pressure = 0.4593,
                                 .pressurePerStrength = 0.1542,
                                 .cutoff = 1911.0,
                                 .cutoffPerNote = 3.9707,
                                 .loss = 0.99,
                                 .reedFrequency = 4114.0,
                                 .reedDamping = 1.408,
                                 .turbulence = 0.035,
                                 .inside = 0.0531,
                                 .insidePerOctave = 1.3422,
                                 .insideCutoff = 294.0,
                                 .low = { 899.0, 1.0431, -14.0, 13.9824 },
                                 .high = { 1800.0, 1.1431, -9.8707, 4.8466 },
                                 .lowPass = 7073.0,
                                 .lowPassPerStrength = 3.6693,
                                 .level = 3.3,
                                 .levelPerStrength = 8.2,
                                 .levelPerKey = 1.0,
                                 .heldBack = { -9.2998, 9.9223, 1.4324, 4.1471, -3.9399, 0.1224, -0.0148, 0.1599,
                                               -0.1991, -1.0227, 0.1418, 0.1261 } };

constexpr double tipCutoff = 1402.0; // of what a cone's missing tip sends back
constexpr double shortestDelay = 2.0;
constexpr double softest = 0.15; // the breath up to which no note speaks

// The filters what is heard goes through: the resonances, the low-pass and the twang, one after another.
enum Stage : size_t
{
    lowStage,
    highStage,
    passStage,
    twangStage,
    numStages,
};

// Everything the loop runs on that moves to a new value over 16 samples, so that nothing clicks.
enum Moving : size_t
{
    delayMoving, // samples
    tipDelayMoving,
    breathMoving,
    openingMoving,
    airMoving,
    insideMoving,
    levelMoving,
    outsideMoving, // the air that is heard beside the pipe
    stageMoving,   // from here on four for each stage
};

constexpr size_t numMoving = stageMoving + Stages::perStage * numStages;

struct Plan
{
    std::array<double, numMoving> moving {};

    // One-pole low-passes, each by how much of the way it goes in a sample.
    double loss = 0.0;
    double tipLoss = 0.0;
    double inside = 0.0;
    double spring = 0.0; // of the reed
    double damping = 0.0;
};

[[nodiscard]] bool isCone (const Values& values) noexcept
{
    return std::lround (values[choiceParam]) == 1;
}

// The note, up to C7, above which these pipes don't play.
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

// By how many samples the reed holds a note back, which the pipe has to be shorter by. It follows the pressure late, by its own
// frequency and damping, and how much of that ends up in the pitch depends on how it is blown and held. There is no sum for that: the
// weights were fitted until every note from C2 to C7 was in tune, at three sample rates, any breath and any bite.
[[nodiscard]] double heldBackBy (const Instrument& with, double frequency, double reedFrequency, double strength,
                                 double bite, double sampleRate) noexcept
{
    const auto z = frequency / reedFrequency;
    const auto lag = std::atan2 (with.reedDamping * z, 1.0 - z * z) / twoPi * sampleRate / frequency;
    const auto rate = sampleRate / 48000.0;
    const auto high = std::max (0.0, frequency / 523.25 - 1.0);
    const auto& weights = with.heldBack;
    const auto steady = weights[0] + weights[1] * strength + weights[2] * bite;
    const auto perLag = weights[3] + weights[4] * strength + high * (weights[5] + weights[6] * strength)
                        + high * high * (weights[7] + weights[8] * strength)
                        + bite * (weights[9] + weights[10] * strength + weights[11] * bite);
    return rate * steady + lag * perLag;
}

[[nodiscard]] Plan planFor (const Values& values, double sampleRate) noexcept
{
    const auto cone = isCone (values);
    const auto& with = cone ? saxophone : clarinet;
    const auto frequency = noteOf (values, sampleRate);
    const auto period = sampleRate / frequency;
    const auto w = twoPi / period;
    const auto octaves = std::log2 (frequency / 261.6255653);
    const auto key = 60.0 + 12.0 * octaves;

    // Up to the softest note the breath only gets as strong as it takes; from there on it also plays louder.
    const auto breath = shareOf (values[breathParam]);
    const auto blown = std::min (1.0, breath / softest);
    const auto strength = std::max (0.0, (breath - softest) / (1.0 - softest));

    Plan plan;
    auto& moving = plan.moving;
    plan.loss = onePole (with.cutoff + with.cutoffPerNote * frequency, sampleRate);
    plan.tipLoss = onePole (higherOf (tipCutoff, 1.6 * frequency), sampleRate);
    plan.inside = onePole (with.insideCutoff, sampleRate);

    // The reed stays well above the note.
    const auto reed = higherOf (with.reedFrequency, 3.0 * frequency);
    const auto turn = twoPi * std::min (0.15, reed / sampleRate);
    plan.spring = turn * turn;
    plan.damping = turn * with.reedDamping;
    const auto bite = shareOf (values[biteParam]) - 0.5;
    const auto held = heldBackBy (with, frequency, reed, strength, bite, sampleRate);

    if (cone)
    {
        // How far along the pipe the reed stands. At a quarter the octave takes over, so low notes are on the other side of it.
        const auto share = key > 46.5 ? 0.3161 : 0.22;
        moving[delayMoving] = (1.0 - share) * period - lagOf (plan.loss, w) - held;
        moving[tipDelayMoving] = share * period - lagOf (plan.tipLoss, w);
    }
    else
    {
        moving[delayMoving] = 0.5 * period - 2.0 * lagOf (plan.loss, w) - held;
        moving[tipDelayMoving] = 0.5 * period;
    }

    for (const auto delay : { delayMoving, tipDelayMoving })
        moving[delay] = std::max (shortestDelay, moving[delay]);

    // High soft notes on a straight pipe need more breath to speak.
    const auto more = (1.0 - strength)
                      * ((cone ? 0.02 * std::max (0.0, key - 86.0) : 0.012 * std::max (0.0, key - 64.0))
                         + 0.08 * std::max (0.0, bite));
    moving[breathMoving] = blown * (with.pressure + with.pressurePerStrength * strength + more);
    moving[openingMoving] = (with.opening + with.openingPerStrength * strength) * std::exp2 (-bite);

    // At 30 % the air is what the recordings have.
    const auto air = shareOf (values[airParam]) / 0.3;
    moving[airMoving] = with.turbulence * air * air;
    moving[outsideMoving] = blown * air * air * gainOf (12.0 * strength - 47.0);

    const auto coefficients = [&] (Stage stage) { return moving.data() + stageMoving + Stages::perStage * stage; };
    const auto bell = [&] (Stage stage, const Resonance& r)
    {
        Stages::bell (coefficients (stage), r.frequency, r.q, r.level + r.levelPerStrength * (strength - 0.5),
                      sampleRate);
    };
    bell (lowStage, with.low);
    bell (highStage, with.high);
    const auto lowPass = with.lowPass * std::exp2 (with.lowPassPerStrength * (strength - 1.0));
    constexpr double butterworth = 0.7071067812;
    Stages::pass (coefficients (passStage), lowPass * std::exp2 (4.0 * (shareOf (values[toneParam]) - 0.5)),
                  butterworth, sampleRate);
    Stages::bell (coefficients (twangStage), 1500.0, 1.1, 18.0 * shareOf (values[twangParam]), sampleRate);

    // Soft high notes would lose their own fundamental to the low-pass, and get it back here.
    const auto over = std::min (frequency, 1046.5) / lowPass;
    const auto lost = 10.0 * std::log10 (1.0 + over * over * over * over)
                      + with.levelPerKey * std::clamp (key - 68.0, 0.0, 16.0) * (1.0 - 0.5 * strength);
    moving[levelMoving] = gainOf (with.level + with.levelPerStrength * strength + lost);
    moving[insideMoving] = with.inside * std::exp2 (with.insidePerOctave * octaves);
    return plan;
}

// The pipe and its reed: the loop, which the node and its panel's picture run.
class Loop
{
public:
    void prepare (double sampleRate)
    {
        m_sampleRate = sampleRate;
        m_pipe.prepare (sampleRate);
        m_tip.prepare (sampleRate);

        // The noise of the air: broad, without rumble.
        m_hiss = static_cast<float> (onePole (5000.0, sampleRate));
        m_rumble = static_cast<float> (onePole (500.0, sampleRate));
        m_steady = static_cast<float> (onePole (8.0, sampleRate));

        constexpr double slurSeconds = 0.004;
        m_slur.prepare (slurSeconds, sampleRate);
        m_dirty = false;
        silence();
    }

    void seed (juce::uint64 value) noexcept { m_random.seed (value); }

    void silence() noexcept
    {
        if (m_dirty)
        {
            m_pipe.clear();
            m_tip.clear();
        }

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
            m_cone = isCone (now);
            m_plan = planFor (now, m_sampleRate);

            for (const auto delay : { delayMoving, tipDelayMoving })
                m_plan.moving[delay] = std::min (m_plan.moving[delay], m_pipe.longest());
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
        if (m_cone)
            play<true> (in, out, count);
        else
            play<false> (in, out, count);
    }

private:
    struct State
    {
        float lost = 0.0f;
        float lostAgain = 0.0f;
        float tip = 0.0f;
        float pressure = 0.0f; // in the mouthpiece
        float reed = 0.0f;     // where its tip is
        float speed = 0.0f;
        float hiss = 0.0f;
        float rumble = 0.0f;
        float outside = 0.0f; // what of it is heard beside the pipe, which is softer
        float inside = 0.0f;
        float insideAgain = 0.0f;
        float steady = 0.0f;
        std::array<float, 2 * numStages> stages {};
    };

    template <bool Conical>
    void play (const float* in, float* out, int count) noexcept
    {
        const auto loss = static_cast<float> (m_plan.loss);
        const auto tipLoss = static_cast<float> (m_plan.tipLoss);
        const auto inside = static_cast<float> (m_plan.inside);
        const auto spring = static_cast<float> (m_plan.spring);
        const auto damping = static_cast<float> (m_plan.damping);
        const auto kept =
            -static_cast<float> ((Conical ? saxophone : clarinet).loss); // an open end turns the wave over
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
            state.speed += spring * (state.pressure - state.reed) - damping * state.speed;
            state.reed += state.speed;
            const auto slit = now[openingMoving] * std::max (0.0f, 1.0f - blown + state.reed);

            const auto far = m_pipe.read (now[delayMoving]);
            state.lost += loss * (far - state.lost);
            float near = state.lost;

            if constexpr (Conical)
            {
                const auto back = kept * near;
                state.tip += tipLoss * (m_tip.read (now[tipDelayMoving]) - state.tip);
                const auto backFromTip = kept * state.tip;
                state.pressure = through (slit, blown, back + backFromTip, 0.5f);
                m_pipe.write (state.pressure - back);
                m_tip.write (state.pressure - backFromTip);
            }
            else
            {
                state.lostAgain += loss * (near - state.lostAgain);
                near = state.lostAgain;
                const auto back = kept * near;
                state.pressure = through (slit, blown, 2.0f * back, 1.0f);
                m_pipe.write (state.pressure - back);
            }

            state.inside += inside * (state.pressure - state.inside);
            state.insideAgain += inside * (state.inside - state.insideAgain);
            auto heard = far - near + now[insideMoving] * state.insideAgain;

            for (size_t stage = 0; stage < numStages; ++stage)
            {
                const auto* c = now.data() + stageMoving + Stages::perStage * stage;
                const auto split = Stages::run (c, state.stages.data() + 2 * stage, heard);
                heard = stage == passStage ? split.low : heard + c[3] * split.band;
            }

            state.steady += m_steady * (heard - state.steady);
            out[s] = (heard - state.steady) * now[levelMoving] + state.outside * now[outsideMoving];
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

    double m_sampleRate = 48000.0;
    DelayLine m_pipe; // what goes down it
    DelayLine m_tip;  // what goes the other way, in a cone
    float m_hiss = 0.0f;
    float m_rumble = 0.0f;
    float m_steady = 0.0f;
    Slur m_slur;
    bool m_cone = false;
    Random m_random;

    Values m_values {}; // what the plan was made for
    Plan m_plan;
    Ramps<numMoving> m_moving;

    State m_state;
    bool m_dirty = false;
    Rest m_rest;
};

} // namespace

void registerReed (NodeRegistry& registry)
{
    registry.add (reedDescriptor, [] { return std::make_unique<WindNode<Loop>> (reedDescriptor); });
}

std::vector<ResonatorPartial> reedPartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto values = valuesFrom (params, reedDescriptor);
    return harmonicsOf<Loop> (values, noteOf (values, sampleRate), sampleRate);
}

} // namespace dawg
