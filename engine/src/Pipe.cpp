#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Random.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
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
constexpr int coefficientInterval = 16;
constexpr double pi = juce::MathConstants<double>::pi;
constexpr double twoPi = juce::MathConstants<double>::twoPi;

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
    endParam,
    pitchParam,
    fineParam,
    breathParam,
    overblowParam,
    aimParam,
    toneParam,
    airParam,
};

const NodeDescriptor pipeDescriptor {
    nodetype::pipe, "Pipe", inputs, audioOut, pipeParams, true, NodeCategory::effect
};

constexpr double lowestFrequency = 20.0;
constexpr double highestFrequency = 1.0 / 8.0; // of the sample rate
constexpr double shortestDelay = 3.0;          // what the interpolation around it needs

// The loop. Set by ear and to what was measured on flutes (Fletcher 1975): louder means more overtones, not more of the note.
constexpr double comesBack = 0.7565; // of what goes down the pipe
constexpr double jetSize = 0.3;
constexpr double steering = 4.9;     // how far what comes back pushes the jet, in widths of the edge
constexpr double usualBreath = 0.7;  // for which `steering` holds
constexpr double slowestTurn = 0.05; // of the note: what is slower doesn't go round
constexpr double outputGain = 0.3;
constexpr float puff =
    0.3f; // what of the jet always goes into the pipe: its start is what sets the air in there moving

struct Settings
{
    float pitch = 0.0f;
    float fine = 0.0f;
    float breath = 0.0f;
    float overblow = 0.0f;
    float aim = 0.0f;
    float tone = 0.0f;
    float air = 0.0f;
    bool closed = false;

    [[nodiscard]] bool operator== (const Settings& other) const noexcept
    {
        return juce::exactlyEqual (pitch, other.pitch) && juce::exactlyEqual (fine, other.fine)
               && juce::exactlyEqual (breath, other.breath) && juce::exactlyEqual (overblow, other.overblow)
               && juce::exactlyEqual (aim, other.aim) && juce::exactlyEqual (tone, other.tone)
               && juce::exactlyEqual (air, other.air) && closed == other.closed;
    }
};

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

[[nodiscard]] double frequencyOf (const Settings& settings, double sampleRate) noexcept
{
    const auto semitones =
        pitchSignalCentre + static_cast<double> (settings.pitch) + static_cast<double> (settings.fine) / 100.0;
    return std::clamp (440.0 * std::exp2 ((semitones - 69.0) / 12.0), lowestFrequency, highestFrequency * sampleRate);
}

[[nodiscard]] double onePole (double cutoff, double sampleRate) noexcept
{
    constexpr double highest = 0.4;
    return -std::expm1 (-twoPi * std::min (cutoff, highest * sampleRate) / sampleRate);
}

// What a one-pole low-pass does to a sine of w radians a sample.
[[nodiscard]] std::complex<double> responseOf (double coefficient, double w) noexcept
{
    return coefficient / (1.0 - (1.0 - coefficient) * std::polar (1.0, -w));
}

[[nodiscard]] double shareOf (float percent) noexcept
{
    return std::clamp (static_cast<double> (percent) / 100.0, 0.0, 1.0);
}

[[nodiscard]] Plan planFor (const Settings& settings, double sampleRate) noexcept
{
    const auto frequency = frequencyOf (settings, sampleRate);
    const auto period = sampleRate / frequency;
    const auto w = twoPi / period;
    const auto breath = shareOf (settings.breath);
    const auto overblow = shareOf (settings.overblow);
    const auto aim = shareOf (settings.aim);
    const auto tone = shareOf (settings.tone);

    // How long the jet takes to cross, in periods. In the lower half of Overblow the note stands, thinner as it goes up. In the
    // upper half the jet is so fast that the pipe's next resonance suits it: the octave, and with a closed end the twelfth. In
    // between lie times at which a pipe can't decide, which are left out.
    const auto over = overblow >= 0.5;
    const auto twelfth = over && settings.closed;
    const auto octave = over && ! settings.closed;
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
    const auto pulled = std::exp2 ((settings.closed ? 5.5 : 3.0) / (over ? 2.0 : 1.0) / 1200.0);
    const auto turns = harmonic * (settings.closed ? pi : twoPi);
    plan.pipeDelay = std::max (shortestDelay, (turns + turned) / h * pulled);

    // Soft breath steers more easily, so that it still speaks.
    constexpr double softest = 0.07;
    plan.jet = jetSize * std::sqrt (breath);
    plan.steer = steering * std::pow (usualBreath / std::max (softest, breath), 0.35);
    plan.aim = 0.9 * aim;
    plan.even = 1.4 * aim;
    // From a trace of air to more air than note.
    constexpr double mostAir = 3.3;
    plan.air = mostAir * shareOf (settings.air) * shareOf (settings.air) * breath;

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
        constexpr size_t spare = 8;
        m_size = std::bit_ceil (static_cast<size_t> (std::ceil (sampleRate / lowestFrequency)) + spare);
        m_pipe.assign (m_size, 0.0f);
        m_steered.assign (m_size, 0.0f);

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
            std::fill (m_pipe.begin(), m_pipe.end(), 0.0f);
            std::fill (m_steered.begin(), m_steered.end(), 0.0f);
        }

        m_dirty = false;
        m_state = {};
        m_quiet = 0;
        m_peak = 0.0f;
    }

    [[nodiscard]] bool rests() const noexcept { return ! m_dirty; }

    // Every 16 samples: where the loop has to be 16 samples on. False if there is no breath and nothing left in the pipe.
    [[nodiscard]] bool update (const Settings& now) noexcept
    {
        constexpr float inaudible = 1.0e-7f;

        if (! std::isfinite (m_peak))
            silence();

        m_quiet = m_dirty && m_peak < inaudible && now.breath <= 0.0f ? m_quiet + coefficientInterval : 0;
        m_peak = 0.0f;

        if (m_quiet > static_cast<int> (m_size))
        {
            silence();
            return false;
        }

        const auto fresh = ! m_dirty;
        m_dirty = true;

        if (fresh || ! (now == m_settings))
        {
            m_settings = now;
            m_plan = planFor (now, m_sampleRate);
        }

        const auto longest = static_cast<double> (m_size - 4);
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
        const auto mask = m_size - 1;
        const auto pipeLoss = static_cast<float> (m_plan.pipeLoss);
        const auto slow = static_cast<float> (m_plan.slow);
        const auto jetSpread = static_cast<float> (m_plan.jetSpread);
        const auto radiated = static_cast<float> (m_plan.radiated);
        const auto tone = static_cast<float> (m_plan.tone);
        const auto end = m_settings.closed ? -1.0f : 1.0f; // a closed end turns the wave over
        auto state = m_state;
        auto most = m_peak;

        for (int s = 0; s < count; ++s)
        {
            state.lost += pipeLoss * (end * read (m_pipe, m_pipeDelay.next()) - state.lost);
            state.slow += slow * (state.lost - state.slow);
            const auto back = state.lost - state.slow;

            m_steered[m_write] = back;
            state.spread += jetSpread * (read (m_steered, m_jetDelay.next()) - state.spread);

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
            m_pipe[m_write] = wave;
            m_write = (m_write + 1) & mask;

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
        m_peak = most;
    }

private:
    // A value that gets to a new target in 16 samples.
    struct Glide
    {
        void moveTo (double newTarget, bool atOnce) noexcept
        {
            value = atOnce ? static_cast<float> (newTarget) : target;
            target = static_cast<float> (newTarget);
            step = (target - value) / static_cast<float> (coefficientInterval);
        }

        [[nodiscard]] float next() noexcept
        {
            const auto now = value;
            value += step;
            return now;
        }

        float value = 0.0f;
        float target = 0.0f;
        float step = 0.0f;
    };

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

    // What was written `delay` samples ago, at least 1, between four samples.
    [[nodiscard]] float read (const std::vector<float>& line, float delay) const noexcept
    {
        const auto whole = static_cast<size_t> (delay);
        const auto f = delay - static_cast<float> (whole);
        const auto at = [&] (size_t back) { return line[(m_write + m_size - back) & (m_size - 1)]; };
        const auto a = at (whole - 1);
        const auto b = at (whole);
        const auto c = at (whole + 1);
        const auto d = at (whole + 2);
        return b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - d + f * (3.0f * (b - c) + d - a)));
    }

    double m_sampleRate = 48000.0;
    size_t m_size = 0; // the lines' length, a power of two
    size_t m_write = 0;
    std::vector<float> m_pipe;    // what goes down it
    std::vector<float> m_steered; // what came back, on its way across the mouth with the jet
    float m_hiss = 0.0f;
    float m_rumble = 0.0f;
    Random m_random;

    Settings m_settings; // what the plan was made for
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
    int m_quiet = 0; // for how many samples nothing was left
    float m_peak = 0.0f;
};

class PipeNode final : public Node
{
public:
    PipeNode()
        : Node (pipeDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_loop.prepare (spec.sampleRate);

        for (auto* ramp : ramps())
            ramp->prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto* ramp : ramps())
            ramp->reset();

        m_loop.silence();
        m_untilUpdate = 0;
        m_seeded = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto* in = context.audioInputs[0][0];
        auto* out = context.audioOutputs[0][0];

        if (m_bypassed.load())
        {
            if (in != out)
                juce::FloatVectorOperations::copy (out, in, context.numSamples);

            return;
        }

        if (! m_seeded)
        {
            m_loop.seed (randomSeed (0));
            m_seeded = true;
        }

        constexpr std::array<size_t, 7> indices { pitchParam, fineParam, breathParam, overblowParam,
                                                  aimParam,   toneParam, airParam };
        const auto all = ramps();

        for (size_t i = 0; i < indices.size(); ++i)
            all[i]->begin (params().get (indices[i]), context.modulatedValues (indices[i]));

        for (int s = 0; s < context.numSamples;)
        {
            // It rests until there is breath or something comes in, and starts at that very sample, wherever a block began.
            if (m_loop.rests())
            {
                const auto now = valuesAt (s, 1);

                if (! (now.breath > 0.0f) && ! (std::abs (in[s]) > 0.0f))
                {
                    out[s++] = 0.0f;
                    continue;
                }

                std::ignore = m_loop.update (now);
                m_loop.run (in + s, out + s, 1);
                m_untilUpdate = coefficientInterval - 1;
                ++s;
                continue;
            }

            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = coefficientInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            const auto now = valuesAt (s, count);

            if (starts && ! m_loop.update (now))
            {
                m_untilUpdate = 0;
                std::fill (out + s, out + s + count, 0.0f);
                s += count;
                continue;
            }

            m_untilUpdate -= count;
            m_loop.run (in + s, out + s, count);
            s += count;
        }
    }

private:
    [[nodiscard]] std::array<ParamRamp*, 7> ramps() noexcept
    {
        return { &m_pitch, &m_fine, &m_breath, &m_overblow, &m_aim, &m_tone, &m_air };
    }

    [[nodiscard]] Settings valuesAt (int sample, int count) noexcept
    {
        Settings now;
        now.pitch = m_pitch.advance (sample, count);
        now.fine = m_fine.advance (sample, count);
        now.breath = m_breath.advance (sample, count);
        now.overblow = m_overblow.advance (sample, count);
        now.aim = m_aim.advance (sample, count);
        now.tone = m_tone.advance (sample, count);
        now.air = m_air.advance (sample, count);
        now.closed = std::lround (params().get (endParam)) == 1;
        return now;
    }

    Loop m_loop;
    int m_untilUpdate = 0;
    bool m_seeded = false;

    // The pitch glides to a new setting, and follows a note's exactly.
    ParamRamp m_pitch { ParamRamp::Follow::exact };
    ParamRamp m_fine { ParamRamp::Follow::exact };
    ParamRamp m_breath;
    ParamRamp m_overblow;
    ParamRamp m_aim;
    ParamRamp m_tone;
    ParamRamp m_air;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerPipe (NodeRegistry& registry)
{
    registry.add (pipeDescriptor, [] { return std::make_unique<PipeNode>(); });
}

std::vector<ResonatorPartial> pipePartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto value = [&params] (size_t index)
    {
        const auto found = params.find (pipeParams[index].id);
        return found != params.end() ? static_cast<float> (found->second) : pipeParams[index].defaultValue;
    };
    Settings settings;
    settings.closed = std::lround (value (endParam)) == 1;
    settings.pitch = value (pitchParam);
    settings.fine = value (fineParam);
    settings.breath = value (breathParam);
    settings.overblow = value (overblowParam);
    settings.aim = value (aimParam);
    settings.tone = value (toneParam);

    // In a voice an envelope blows, and the knob is at 0.
    if (settings.breath <= 0.0f)
        settings.breath = pipeParams[breathParam].defaultValue;

    // There is no sum for what the jet does to the overtones: it is played, until it stands, and then looked at for some periods.
    Loop loop;
    loop.prepare (sampleRate);
    const auto frequency = frequencyOf (settings, sampleRate);
    constexpr double periodsToStand = 60.0;
    constexpr double periodsSeen = 16.0;
    const auto seen = static_cast<size_t> (std::lround (periodsSeen * sampleRate / frequency));
    const auto before = static_cast<size_t> (periodsToStand * sampleRate / frequency);
    std::vector<float> out (before + seen + static_cast<size_t> (coefficientInterval), 0.0f);
    const std::vector<float> nothing (static_cast<size_t> (coefficientInterval), 0.0f);

    for (size_t at = 0; at + static_cast<size_t> (coefficientInterval) <= out.size();
         at += static_cast<size_t> (coefficientInterval))
    {
        std::ignore = loop.update (settings);
        loop.run (nothing.data(), out.data() + at, coefficientInterval);
    }

    constexpr size_t mostPartials = 24;
    constexpr double quietest = 1.0e-4;
    std::vector<ResonatorPartial> partials;

    for (size_t n = 1; n <= mostPartials; ++n)
    {
        const auto partial = static_cast<double> (n) * frequency;

        if (partial > std::min (20000.0, 0.45 * sampleRate))
            break;

        std::complex<double> sum;

        for (size_t i = 0; i < seen; ++i)
        {
            const auto window = 1.0 - std::cos (twoPi * static_cast<double> (i) / static_cast<double> (seen));
            sum += window * static_cast<double> (out[before + i])
                   * std::polar (1.0, -twoPi * partial * static_cast<double> (i) / sampleRate);
        }

        const auto level = 2.0 * std::abs (sum) / static_cast<double> (seen);

        if (level > quietest)
            partials.push_back ({ partial, 20.0 * std::log10 (level), 0.0 });
    }

    return partials;
}

} // namespace dawg
