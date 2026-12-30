#include "WindNode.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <memory>
#include <vector>

// Pipe (docs/design/sound-nodes.md, ND12): a flute, a recorder, an organ's flue pipe, a pan flute or a bottle.
//
// Breath makes a jet of air that crosses the pipe's mouth and meets an edge. What comes back up the pipe pushes the jet to one side
// or the other, which it feels only once it has crossed, and the jet pushes what goes down the pipe: as long as the crossing
// takes about half a period, they keep each other going. So it is a loop, a delay line for the pipe and one for the jet, with
// a curve that limits it. How loud each harmonic gets follows from that, and so does how a note starts.
//
// The node works out what its filters and the jet delay at the note, and gives the pipe what is left of the period.

namespace dawg
{

namespace
{
using namespace wind;

constexpr std::array<PortInfo, 1> audioIn { { { PortType::audio, "Audio", 1 } } };
constexpr auto inputs = withModulationInputs (audioIn);
constexpr std::array<PortInfo, 1> audioOut { { { PortType::audio, "Audio", 1 } } };

constexpr std::array<const char*, 2> endChoices { "Open", "Closed" };

constexpr std::array<ParamInfo, 8> pipeParams { {
    { "end", "End", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, endChoices },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "breath", "Breath", 0.0f, 100.0f, 70.0f, ParamKind::continuous, "%" },
    { "overblow", "Overblow", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "aim", "Aim", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "tone", "Tone", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "air", "Air", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
} };

enum PipeParam : size_t
{
    overblowParam = breathParam + 1,
    aimParam,
    toneParam,
};

const NodeDescriptor pipeDescriptor {
    nodetype::pipe, "Pipe", inputs, audioOut, pipeParams, true, NodeCategory::effect
};

constexpr double shortestDelay = 3.0; // what the interpolation around it needs

// The loop. Set by ear and to what was measured on flutes (Fletcher 1975): louder means more overtones, not more of the note.
constexpr double comesBack = 0.7565; // of what goes down the pipe
constexpr double jetSize = 0.3;
constexpr double steering = 4.9;     // how far what comes back pushes the jet, in widths of the edge
constexpr double usualBreath = 0.7;  // for which `steering` holds
constexpr double slowestTurn = 0.05; // of the note: what is slower doesn't go round
constexpr double outputGain = 0.3;
constexpr float puff =
    0.3f; // what of the jet always goes into the pipe: its start is what sets the air in there moving

// What the loop runs on for some settings. The first ones move there over 16 samples.
struct Plan
{
    double pipeDelay = 0.0; // samples
    double jetDelay = 0.0;
    double jet = 0.0;   // how much the jet pushes
    double steer = 0.0; // how much it is pushed
    double aim = 0.0;   // where it points without being pushed
    double air = 0.0;   // the noise in it
    double even = 0.0;

    // One-pole low-passes, each by how much of the way it goes in a sample.
    double pipeLoss = 0.0;
    double slow = 0.0;
    double jetSpread = 0.0;
    double radiated = 0.0;
    double tone = 0.0;
    double gain = 0.0;
};

[[nodiscard]] bool isClosed (const Values& values) noexcept
{
    return std::lround (values[choiceParam]) == 1;
}

[[nodiscard]] Plan planFor (const Values& values, double sampleRate) noexcept
{
    const auto frequency = frequencyOf (values, sampleRate);
    const auto period = sampleRate / frequency;
    const auto w = twoPi / period;
    const auto breath = shareOf (values[breathParam]);
    const auto overblow = shareOf (values[overblowParam]);
    const auto aim = shareOf (values[aimParam]);
    const auto tone = shareOf (values[toneParam]);

    // How long the jet takes to cross, in periods. In the lower half of Overblow the note stands, thinner as it goes up. In the
    // upper half the jet is so fast that the pipe's next resonance suits it: the octave, and with a closed end the twelfth. In
    // between lie times at which a pipe can't decide, which are left out.
    const auto closed = isClosed (values);
    const auto over = overblow >= 0.5;
    const auto twelfth = over && closed;
    const auto octave = over && ! closed;
    auto harmonic = 1.0;
    auto crossing = 0.44 - 0.16 * overblow;

    if (octave)
    {
        harmonic = 2.0;
        crossing = 0.265 - 0.05 * (overblow - 0.5);
    }
    else if (twelfth)
    {
        harmonic = 3.0;
        crossing = 0.185 - 0.05 * (overblow - 0.5);
    }

    Plan plan;
    plan.pipeLoss = onePole (3800.0 + 3.15 * frequency, sampleRate);
    plan.slow = onePole (slowestTurn * frequency, sampleRate);

    // A jet that takes longer spreads more, and answers fast pushes less.
    const auto spread = 0.41 / crossing * std::max (0.6, std::exp2 (3.0 * (tone - 0.3667))) * (over ? 1.3 : 1.0);
    plan.jetSpread = onePole (spread * frequency, sampleRate);
    const auto jetLag = -std::arg (responseOf (plan.jetSpread, w)) / w;
    plan.jetDelay = std::max (1.0, crossing * period - jetLag);

    // At the harmonic h that sounds, one trip through the loop has to give back what went in. The jet gives as much as that takes,
    // since its curve flattens until it does, and what the trip turns the phase by is then known: the pipe is what is missing.
    const auto h = harmonic * w;
    const auto back = responseOf (plan.pipeLoss, h) * (1.0 - responseOf (plan.slow, h));
    const auto jet = -responseOf (plan.jetSpread, h) * std::polar (1.0, -h * plan.jetDelay);
    const auto wanted = 1.0 / std::norm (back);
    const auto a = std::norm (jet);
    const auto b = comesBack * jet.real();
    const auto given = (-b + std::sqrt (std::max (0.0, b * b - a * (comesBack * comesBack - wanted)))) / a;
    const auto turned = std::arg (back * (comesBack + given * jet));

    // The overtones pull the note up by a few cents, on every key alike.
    const auto pulled = std::exp2 ((closed ? 5.5 : 3.0) / (over ? 2.0 : 1.0) / 1200.0);
    const auto turns = harmonic * (closed ? pi : twoPi);
    plan.pipeDelay = std::max (shortestDelay, (turns + turned) / h * pulled);

    // Soft breath steers more easily, so that it still speaks.
    constexpr double softest = 0.07;
    plan.jet = jetSize * std::sqrt (breath);
    plan.steer = steering * std::pow (usualBreath / std::max (softest, breath), 0.35);
    plan.aim = 0.9 * aim;
    plan.even = 1.4 * aim;
    // From a trace of air to more air than note.
    constexpr double mostAir = 3.3;
    plan.air = mostAir * shareOf (values[airParam]) * shareOf (values[airParam]) * breath;

    // A pipe radiates its high partials better.
    plan.radiated = onePole (1.5 * frequency, sampleRate);
    plan.tone = onePole (3.0 * frequency * std::exp2 (4.2 * tone), sampleRate);
    plan.gain = outputGain / std::abs (1.0 - responseOf (plan.radiated, w));
    return plan;
}

// The pipe itself: the loop, which the node and its panel's picture run.
class Loop
{
public:
    void prepare (double sampleRate)
    {
        m_sampleRate = sampleRate;
        m_pipe.prepare (sampleRate);
        m_steered.prepare (sampleRate);

        // The noise of a jet: broad, without rumble.
        m_hiss = static_cast<float> (onePole (6000.0, sampleRate));
        m_rumble = static_cast<float> (onePole (300.0, sampleRate));
        m_dirty = false;
        silence();
    }

    void seed (juce::uint64 value) noexcept { m_random.seed (value); }

    void silence() noexcept
    {
        if (m_dirty)
        {
            m_pipe.clear();
            m_steered.clear();
        }

        m_dirty = false;
        m_state = {};
        m_rest.begin();
    }

    [[nodiscard]] bool rests() const noexcept { return ! m_dirty; }

    // Every 16 samples: where the loop has to be 16 samples on. False if there is no breath and nothing left in the pipe.
    [[nodiscard]] bool update (const Values& now) noexcept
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

        if (fresh || now != m_values)
        {
            m_values = now;
            m_plan = planFor (now, m_sampleRate);
        }

        const auto longest = m_pipe.longest();
        m_pipeDelay.moveTo (std::min (m_plan.pipeDelay, longest), fresh);
        m_jetDelay.moveTo (std::min (m_plan.jetDelay, longest), fresh);
        m_steer.moveTo (m_plan.steer, fresh);
        m_aim.moveTo (m_plan.aim, fresh);
        m_air.moveTo (m_plan.air, fresh);
        m_even.moveTo (m_plan.even, fresh);
        m_gain.moveTo (m_plan.gain, fresh);

        // The breath starts from nothing, however sudden it is.
        if (fresh)
            m_jet.moveTo (0.0, true);

        m_jet.moveTo (m_plan.jet, false);
        return true;
    }

    // Up to 16 samples.
    void run (const float* in, float* out, int count) noexcept
    {
        const auto pipeLoss = static_cast<float> (m_plan.pipeLoss);
        const auto slow = static_cast<float> (m_plan.slow);
        const auto jetSpread = static_cast<float> (m_plan.jetSpread);
        const auto radiated = static_cast<float> (m_plan.radiated);
        const auto tone = static_cast<float> (m_plan.tone);
        const auto end = isClosed (m_values) ? -1.0f : 1.0f; // a closed end turns the wave over
        auto state = m_state;
        auto most = m_rest.peak();

        for (int s = 0; s < count; ++s)
        {
            state.lost += pipeLoss * (end * m_pipe.read (m_pipeDelay.next()) - state.lost);
            state.slow += slow * (state.lost - state.slow);
            const auto back = state.lost - state.slow;

            m_steered.write (back);
            state.spread += jetSpread * (m_steered.read (1.0f + m_jetDelay.next()) - state.spread);

            state.hiss += m_hiss * (m_random.bipolar() - state.hiss);
            state.rumble += m_rumble * (state.hiss - state.rumble);
            constexpr float airInTheJet = 0.4f;
            constexpr float airOutside = 0.12f;
            constexpr float moreOutside = 0.08f; // a lot of air is mostly heard beside the pipe
            const auto amount = m_air.next();
            const auto hiss = state.hiss - state.rumble;
            const auto air = amount * hiss;

            const auto pushed = m_aim.next() - m_steer.next() * state.spread + airInTheJet * air;
            const auto wave =
                static_cast<float> (comesBack) * back + m_jet.next() * (puff + std::tanh (pushed)) + in[s];
            m_pipe.write (wave);

            // An edge that isn't in the jet's middle gives the even harmonics.
            const auto heard = wave - m_even.next() * wave * wave + (airOutside + moreOutside * amount) * air;
            state.radiated += radiated * (heard - state.radiated);
            state.tone += tone * ((heard - state.radiated) * m_gain.next() - state.tone);
            out[s] = state.tone;
            most = std::max (most, std::abs (wave));

            if (! std::isfinite (wave))
                most = wave;
        }

        m_state = state;
        m_rest.note (most);
    }

private:
    struct State
    {
        float lost = 0.0f;
        float slow = 0.0f;
        float spread = 0.0f;
        float hiss = 0.0f;
        float rumble = 0.0f;
        float radiated = 0.0f;
        float tone = 0.0f;
    };

    double m_sampleRate = 48000.0;
    DelayLine m_pipe;    // what goes down it
    DelayLine m_steered; // what came back, on its way across the mouth with the jet
    float m_hiss = 0.0f;
    float m_rumble = 0.0f;
    Random m_random;

    Values m_values {}; // what the plan was made for
    Plan m_plan;
    Glide m_pipeDelay;
    Glide m_jetDelay;
    Glide m_jet;
    Glide m_steer;
    Glide m_aim;
    Glide m_air;
    Glide m_even;
    Glide m_gain;

    State m_state;
    bool m_dirty = false;
    Rest m_rest;
};

} // namespace

void registerPipe (NodeRegistry& registry)
{
    registry.add (pipeDescriptor, [] { return std::make_unique<WindNode<Loop>> (pipeDescriptor); });
}

std::vector<ResonatorPartial> pipePartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto values = valuesFrom (params, pipeDescriptor);
    return harmonicsOf<Loop> (values, frequencyOf (values, sampleRate), sampleRate);
}

} // namespace dawg
