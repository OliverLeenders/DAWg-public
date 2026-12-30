#include "ShiftLoop.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/Svf.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

// Pitch Shifter (docs/design/sound-nodes.md, ND19): reads what was just played faster or slower than it came in, so every
// overtone is multiplied by the same number.
//
// The reading place runs away from what it should play, towards the present or into the past, so every now and then it has to
// jump back. Where it lands decides the sound: a jump to just anywhere cuts into the wave, and the note warbles. Here it looks for
// the place where the wave looks most like what it is playing, and fades over to it. For a single note that is a whole number of
// cycles away, and nothing is heard of it.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> input { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr std::array<PortInfo, 1> output { { { PortType::audio, "Audio" } } };
constexpr auto inputs = withModulationInputs (input);
constexpr int updateInterval = 16;

using Lanes = juce::dsp::SIMDRegister<float>;

constexpr std::array<ParamInfo, 8> pitchShifterParams { {
    { "shift", "Shift", -24.0f, 24.0f, 12.0f, ParamKind::integer, "st" },
    { "bend", "Bend", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "st" }, // the same, but smooth, for what modulates it
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "spread", "Spread", 0.0f, 50.0f, 0.0f, ParamKind::continuous, "ct" }, // up on the left, down on the right
    { "sizeMs", "Size", 20.0f, 300.0f, 80.0f, ParamKind::continuous, "ms", 80.0f },
    { "delayMs", "Delay", 0.0f, 1000.0f, 0.0f, ParamKind::continuous, "ms", 250.0f },
    { "feedback", "Feedback", 0.0f, 90.0f, 0.0f, ParamKind::continuous, "%" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum PitchShifterParam : size_t
{
    shiftParam,
    bendParam,
    fineParam,
    spreadParam,
    sizeParam,
    delayParam,
    feedbackParam,
    mixParam,
};

const NodeDescriptor pitchShifterDescriptor {
    nodetype::pitchShifter, "Pitch Shifter", inputs, output, pitchShifterParams, true, NodeCategory::effect
};

constexpr double furthestShift = 24.0; // semitones, all of them together
constexpr double closest = 4.0;        // samples: what the cubic needs ahead of it
constexpr double fadeShare = 0.9;      // of a piece's length is spent fading over to the next
constexpr double shortestLook = 0.02;  // seconds: how far it looks for a place to go on, at least a cycle of 50 Hz
constexpr double longestLook = 0.1;
constexpr double longestMatch = 0.04; // seconds that are compared

// Every how many samples it looks at first, before it looks at each of the nearest.
constexpr int coarse = 8;

/**
    The last seconds of a sound, both sides, and a thinned-out sum of them to search in.
*/
class Past
{
public:
    void prepare (size_t samples)
    {
        m_length = (samples / coarse + 1) * coarse;

        m_frames.assign (2 * (m_length + frameCount - 1), 0.0f);
        m_thin.assign (m_length / coarse, 0.0f);
        reset();
    }

    // Only counts from anew: clearing it would take long, and what is older than it has heard reads as silence.
    void reset() noexcept
    {
        m_next = 0;
        m_heard = 0;
        m_sum = 0.0f;
    }

    void write (float left, float right) noexcept
    {
        m_frames[2 * m_next] = left;
        m_frames[2 * m_next + 1] = right;

        // The first few again behind the last, so that a read never has to turn round.
        if (m_next < frameCount - 1)
        {
            m_frames[2 * (m_length + m_next)] = left;
            m_frames[2 * (m_length + m_next) + 1] = right;
        }

        // Not quite the same share of both, or what is opposite on the two sides would be gone.
        m_sum += left + 0.7f * right;

        if (m_next % coarse == coarse - 1)
        {
            m_thin[m_next / coarse] = m_sum;
            m_sum = 0.0f;
        }

        m_next = m_next + 1 == m_length ? 0 : m_next + 1;
        m_heard = std::min (m_heard + 1, m_length);
    }

    // The samples there are.
    [[nodiscard]] int heard() const noexcept { return static_cast<int> (m_heard); }

    // Both sides, `delay` samples before the last one, through a cubic. At least 2 samples.
    [[nodiscard]] std::array<float, 2> read (double delay) const noexcept
    {
        const auto whole = static_cast<size_t> (static_cast<int> (delay));

        if (whole + 3 > m_heard)
            return {};

        const auto t = static_cast<float> (delay - static_cast<double> (whole));
        const auto* oldest = m_frames.data() + 2 * before (whole + 2);
        const auto square = t * t;
        const auto cube = square * t;
        const auto a = 0.5f * (cube - square);
        const auto b = 0.5f * (t + 4.0f * square - 3.0f * cube);
        const auto c = 1.0f + 0.5f * (3.0f * cube - 5.0f * square);
        const auto d = 0.5f * (2.0f * square - t - cube);
        return { a * oldest[0] + b * oldest[2] + c * oldest[4] + d * oldest[6],
                 a * oldest[1] + b * oldest[3] + c * oldest[5] + d * oldest[7] };
    }

    // The sum of both sides from `delay` samples before the last one on.
    void copy (int delay, int count, float* to) const noexcept
    {
        auto from = before (static_cast<size_t> (delay));

        for (int i = 0; i < count; ++i)
        {
            to[i] = m_frames[2 * from] + 0.7f * m_frames[2 * from + 1];
            from = from + 1 == m_length ? 0 : from + 1;
        }
    }

    // The thin sum, from `places` before its last full one on.
    void copyThin (int places, int count, float* to) const noexcept
    {
        const auto length = m_thin.size();
        auto from = (m_next / coarse + 2 * length - 1 - static_cast<size_t> (places)) % length;

        for (int i = 0; i < count; ++i)
        {
            to[i] = m_thin[from];
            from = from + 1 == length ? 0 : from + 1;
        }
    }

private:
    [[nodiscard]] size_t before (size_t delay) const noexcept
    {
        const auto last = m_next + m_length - 1;
        const auto at = last - delay;
        return at >= m_length ? at - m_length : at;
    }

    static constexpr size_t frameCount = 4; // the cubic goes through

    std::vector<float> m_frames; // left and right in turn
    std::vector<float> m_thin;
    size_t m_length = 0;
    size_t m_next = 0;
    size_t m_heard = 0;
    float m_sum = 0.0f;
};

// The sum of the products of two runs. A whole number of lanes long.
[[nodiscard]] float productOf (const float* a, const float* b, int count) noexcept
{
    constexpr int laneCount = static_cast<int> (Lanes::size());
    auto early = Lanes::expand (0.0f);
    auto late = Lanes::expand (0.0f);
    alignas (sizeof (Lanes)) std::array<float, 2 * Lanes::size()> x {};
    alignas (sizeof (Lanes)) std::array<float, 2 * Lanes::size()> y {};

    for (int i = 0; i + 2 * laneCount <= count; i += 2 * laneCount)
    {
        std::copy_n (a + i, 2 * laneCount, x.begin());
        std::copy_n (b + i, 2 * laneCount, y.begin());
        early += Lanes::fromRawArray (x.data()) * Lanes::fromRawArray (y.data());
        late += Lanes::fromRawArray (x.data() + laneCount) * Lanes::fromRawArray (y.data() + laneCount);
    }

    return (early + late).sum();
}

// How alike two runs are, for a first one that is the same every time: only for comparing.
[[nodiscard]] float scoreOf (float product, double power) noexcept
{
    return product > 0.0f ? product / std::sqrt (static_cast<float> (power) + 1.0e-12f) : 0.0f;
}

// What a reading place goes by, the same until the next update.
struct Going
{
    double ratio = 1.0;
    double life = 0.0;  // samples between two jumps
    double fade = 0.0;  // of which it fades over
    double look = 0.0;  // samples in which it looks for a place to go on
    double match = 0.0; // samples that are compared
    double delay = 0.0; // the Delay

    // The least distance from the present that a piece can start at, without the Delay.
    [[nodiscard]] double nearest() const noexcept { return closest + std::max (ratio - 1.0, 0.0) * (life + fade); }

    // And the distance past which it has gone too far.
    [[nodiscard]] double furthest() const noexcept
    {
        return closest + look + std::abs (ratio - 1.0) * (life + (ratio > 1.0 ? fade : 0.0)) + 1.0;
    }
};

// Room to compare in, for one jump at a time.
struct Workspace
{
    std::vector<float> played;
    std::vector<float> places;

    void prepare (size_t samples)
    {
        played.assign (samples, 0.0f);
        places.assign (samples, 0.0f);
    }
};

// Finds the place to go on at, up to going.look samples further back than `nearest`, for one that has read to `place`. `alike` is
// how much the two look like each other there: 1 for the same, 0 for nothing in common.
[[nodiscard]] double findPlace (const Past& past, Workspace& room, const Going& going, double place, double nearest,
                                float& alike) noexcept
{
    alike = 0.0f;
    const auto match = static_cast<int> (going.match) / coarse / 8 * 8; // a whole number of lanes
    const auto look =
        std::min (static_cast<int> (going.look), past.heard() - static_cast<int> (nearest + going.match) - 4 * coarse)
        / coarse;

    if (match < 8 || look < 1 || static_cast<int> (place + going.match) + 4 * coarse > past.heard())
        return nearest;

    // In the thin sum first. Both runs end where the later of the two reaches the present, or half way round the place.
    const auto lead = std::min (static_cast<int> (std::min (place, nearest)) / coarse - 1, match / 2);
    const auto played = static_cast<int> (std::lround (place / coarse));
    const auto start = static_cast<int> (std::ceil (nearest / coarse));
    const auto behind = match - std::max (lead, 0);
    past.copyThin (played + behind, match, room.played.data());
    past.copyThin (start + look + behind, match + look, room.places.data());
    auto best = 0;
    auto bestScore = -1.0f;

    const auto square = [] (float v) { return static_cast<double> (v) * static_cast<double> (v); };
    const auto* places = room.places.data();
    auto power = 0.0;

    for (int i = 0; i < match; ++i)
        power += square (places[look + i]);

    // From the nearest on, so that of two that are the same it takes the nearer.
    for (int i = 0; i < look; ++i)
    {
        const auto score = scoreOf (productOf (room.played.data(), places + look - i, match), power);
        power += square (places[look - i - 1]) - square (places[look - i - 1 + match]);

        if (score > bestScore * 1.0001f)
        {
            bestScore = score;
            best = i;
        }
    }

    if (bestScore <= 0.0f)
        return nearest;

    // Then every sample around it.
    constexpr int around = coarse + 2;
    const auto rounded = static_cast<int> (std::lround (place));
    const auto middle = std::max ((start + best) * coarse, static_cast<int> (nearest) + around);
    const auto ahead = std::clamp (std::min (rounded, middle - around) - 2, 0, match * coarse / 2);
    const auto length = match * coarse;
    past.copy (rounded + length - ahead, length, room.played.data());
    past.copy (middle + around + length - ahead, length + 2 * around, room.places.data());
    std::array<float, 2 * around + 1> scores {};
    const auto scoreAt = [&] (int i)
    {
        const auto* run = room.places.data() + (2 * around - i);
        scores[static_cast<size_t> (i)] =
            scoreOf (productOf (room.played.data(), run, length), static_cast<double> (productOf (run, run, length)));
    };

    // Every other one, and then the best one's neighbours.
    for (int i = 0; i <= 2 * around; i += 2)
        scoreAt (i);

    const auto rough = static_cast<int> (std::ranges::max_element (scores) - scores.begin());

    for (const auto i : { rough - 1, rough + 1 })
        if (i > 0 && i < 2 * around)
            scoreAt (i);

    const auto top = static_cast<size_t> (std::ranges::max_element (scores) - scores.begin());
    auto part = 0.0f;

    // Between two samples: the top of a parabola through the best and its neighbours.
    if (top > 0 && top + 1 < scores.size())
    {
        const auto bend = scores[top - 1] - 2.0f * scores[top] + scores[top + 1];

        if (bend < 0.0f)
            part = std::clamp (0.5f * (scores[top - 1] - scores[top + 1]) / bend, -0.5f, 0.5f);
    }

    const auto playedPower = productOf (room.played.data(), room.played.data(), length);
    alike = playedPower > 1.0e-12f ? std::clamp (scores[top] / std::sqrt (playedPower), 0.0f, 1.0f) : 0.0f;

    // What the reading place was rounded by goes on top.
    const auto found = static_cast<double> (middle - around) + static_cast<double> (top) + static_cast<double> (part)
                       + place - static_cast<double> (rounded);
    return std::max (found, nearest);
}

// A reading place, and the one it fades over to.
struct Reader
{
    struct Place
    {
        double at = closest; // samples before the last one
        double delay = 0.0;  // of which the Delay
    };

    Place now;
    Place next;
    int fading = -1; // samples into the fade, -1 outside one
    int fade = 1;
    float alike = 0.0f;

    // Whether it has to jump: it has gone as far as it can, or the Delay is another one.
    [[nodiscard]] bool isDue (const Going& going) const noexcept
    {
        if (fading >= 0)
            return false;

        const auto gone = now.at - now.delay;
        return gone - closest < (going.ratio - 1.0) * going.fade || gone > going.furthest()
               || std::abs (going.delay - now.delay) > 0.5;
    }

    void jump (const Past& past, Workspace& room, const Going& going) noexcept
    {
        next.delay = going.delay;
        next.at = findPlace (past, room, going, now.at, going.delay + going.nearest(), alike);
        fading = 0;

        // It may be called too late, after the shift was turned up: then the fade is as long as there is left.
        const auto left = going.ratio > 1.0 ? (now.at - closest) / (going.ratio - 1.0) : going.fade;
        fade = std::max (static_cast<int> (std::min (going.fade, left)), 32);
    }

    [[nodiscard]] std::array<float, 2> read (const Past& past, double ratio) noexcept
    {
        auto value = past.read (now.at);

        if (fading >= 0)
        {
            // As loud all the way over, however alike the two are.
            const auto t = (static_cast<float> (fading) + 0.5f) / static_cast<float> (fade);
            const auto in = t * t * (3.0f - 2.0f * t);
            const auto out = 1.0f - in;
            const auto level = 1.0f / std::sqrt (in * in + out * out + 2.0f * alike * in * out);
            const auto coming = past.read (next.at);

            for (size_t side = 0; side < value.size(); ++side)
                value[side] = level * (out * value[side] + in * coming[side]);

            next.at = std::max (next.at + 1.0 - ratio, closest);

            if (++fading >= fade)
            {
                now = next;
                fading = -1;
                return value;
            }
        }

        now.at = std::max (now.at + 1.0 - ratio, closest);
        return value;
    }
};

// The low-pass in front, both sides at once: a Butterworth of the eighth order.
class LowPass
{
public:
    void reset() noexcept { m_past = {}; }

    // The cutoff as a share of the sample rate.
    void setCutoff (double share) noexcept
    {
        const auto g = static_cast<float> (std::tan (std::numbers::pi * share));

        for (size_t i = 0; i < m_stages.size(); ++i)
        {
            const auto angle = std::numbers::pi * (2.0 * static_cast<double> (i) + 1.0) / 16.0;
            auto stage = SvfCoefficients::weights (SvfMode::lowPass, 2.0 * std::cos (angle));
            stage.setGain (g);
            m_stages[i] = { Lanes::expand (stage.a1), Lanes::expand (stage.a2), Lanes::expand (stage.a3) };
        }
    }

    [[nodiscard]] std::array<float, 2> process (float left, float right) noexcept
    {
        alignas (sizeof (Lanes)) std::array<float, Lanes::size()> values { left, right };
        auto x = Lanes::fromRawArray (values.data());

        for (size_t i = 0; i < m_stages.size(); ++i)
        {
            const auto& stage = m_stages[i];
            auto& past = m_past[i];
            const auto v3 = x - past.second;
            const auto v1 = stage.a1 * past.first + stage.a2 * v3;
            x = past.second + stage.a2 * past.first + stage.a3 * v3;
            past.first = v1 + v1 - past.first;
            past.second = x + x - past.second;
        }

        x.copyToRawArray (values.data());
        return { values[0], values[1] };
    }

private:
    struct Stage
    {
        Lanes a1 = Lanes::expand (0.0f);
        Lanes a2 = Lanes::expand (0.0f);
        Lanes a3 = Lanes::expand (0.0f);
    };

    struct State
    {
        Lanes first = Lanes::expand (0.0f);
        Lanes second = Lanes::expand (0.0f);
    };

    std::array<Stage, 4> m_stages;
    std::array<State, 4> m_past;
};

class PitchShifterNode final : public Node
{
public:
    PitchShifterNode()
        : Node (pitchShifterDescriptor),
          m_ramps { ParamRamp { ParamRamp::Follow::exact },
                    ParamRamp {},
                    ParamRamp {},
                    ParamRamp {},
                    ParamRamp {},
                    ParamRamp {},
                    ParamRamp {},
                    ParamRamp {} }
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;

        // The furthest any piece can be from the present, and what is compared behind it.
        const auto longest = static_cast<double> (pitchShifterParams[sizeParam].maxValue) / 1000.0;
        const auto seconds = static_cast<double> (pitchShifterParams[delayParam].maxValue) / 1000.0
                             + (2.0 + fadeShare) * longest + longestLook + 2.0 * longestMatch;
        m_past.prepare (static_cast<size_t> (seconds * spec.sampleRate) + 64);
        m_room.prepare (static_cast<size_t> ((longestLook + 2.0 * longestMatch) * spec.sampleRate) + 64);

        for (auto& loop : m_loops)
            loop.prepare (spec.sampleRate, 40.0);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        m_past.reset();
        m_lowPass.reset();

        for (auto& loop : m_loops)
            loop.reset();

        for (auto& ramp : m_ramps)
            ramp.reset();

        m_untilUpdate = 0;
        m_started = false;
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < 2; ++ch)
                if (in[ch] != out[ch])
                    juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);

            return;
        }

        for (size_t i = 0; i < m_ramps.size(); ++i)
            m_ramps[i].begin (params().get (i), context.modulatedValues (i));

        for (int s = 0; s < context.numSamples;)
        {
            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = updateInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            m_untilUpdate -= count;
            Values now {};

            for (size_t i = 0; i < now.size(); ++i)
                now[i] = m_ramps[i].advance (s, count);

            // On every 16 samples, wherever a block ends.
            if (starts)
                update (now);

            render (in, out, s, count);
            s += count;
        }
    }

private:
    using Values = std::array<float, pitchShifterParams.size()>;

    enum class Sides
    {
        together, // the left one's reading place is both sides'
        apart,    // each has its own
        lasting,  // each still has, until they can meet
        meeting   // both fade over to the same place
    };

    // A value that moves evenly between two updates.
    struct Glide
    {
        double value = 0.0;
        double step = 0.0;
    };

    void update (const Values& now) noexcept
    {
        const auto shift = static_cast<double> (now[shiftParam]) + static_cast<double> (now[bendParam])
                           + static_cast<double> (now[fineParam]) / 100.0;
        const auto spread = static_cast<double> (now[spreadParam]) / 100.0;
        const auto size = std::clamp (static_cast<double> (now[sizeParam]), 20.0, 300.0) / 1000.0;

        if (! m_started)
            m_sides = Sides::together;

        if (spread > 0.0)
        {
            // The right side goes its own way from where they are.
            if (m_sides == Sides::together)
                m_readers[1] = m_readers[0];

            m_sides = Sides::apart;
        }
        else if (m_sides == Sides::apart)
        {
            m_sides = Sides::lasting;
        }

        for (size_t side = 0; side < 2; ++side)
        {
            auto& going = m_going[side];
            const auto semitones = shift + (side == 0 ? spread : -spread);
            going.ratio = std::exp2 (std::clamp (semitones, -furthestShift, furthestShift) / 12.0);

            // Going up, a piece holds as many cycles of the sound in less time.
            going.life = size * m_sampleRate / std::max (going.ratio, 1.0);
            going.fade = fadeShare * going.life;
            going.look = std::clamp (0.5 * size, shortestLook, longestLook) * m_sampleRate;
            going.match = std::min (longestMatch * m_sampleRate, going.look);
            going.delay = std::clamp (static_cast<double> (now[delayParam]), 0.0, 1000.0) / 1000.0 * m_sampleRate;
        }

        if (! m_started)
            for (size_t side = 0; side < 2; ++side)
            {
                m_readers[side] = {};
                m_readers[side].now = { m_going[side].delay + m_going[side].nearest(), m_going[side].delay };
            }

        // What would end up above half the sample rate is taken out before: it would come back down.
        const auto highest = std::max (m_going[0].ratio, m_going[1].ratio);

        if (! juce::exactlyEqual (highest, m_filteredFor))
        {
            m_filteredFor = highest;
            const auto up = std::max (highest, 1.0);
            const auto share = std::max (0.36, 0.46 - 0.25 * (up - 1.0)) / up;

            m_lowPass.setCutoff (share);
        }

        glideTo (m_feedback, static_cast<double> (now[feedbackParam]) / 100.0);
        glideTo (m_mix, static_cast<double> (now[mixParam]) / 100.0);
        m_started = true;
    }

    void glideTo (Glide& glide, double target) const noexcept
    {
        if (! m_started)
            glide.value = target;

        glide.step = (target - glide.value) / updateInterval;
    }

    // Jumps where it is time to. Without Spread both sides are read at the same place, so that the sound stays where it is between
    // them; when Spread has just gone, they meet at a jump of the left side.
    void jump() noexcept
    {
        auto& [left, right] = m_readers;

        if (left.isDue (m_going[0]))
        {
            left.jump (m_past, m_room, m_going[0]);

            if (m_sides == Sides::lasting && right.fading < 0)
            {
                right.next = left.next;
                right.fading = 0;
                right.fade = left.fade;
                right.alike = left.alike;
                m_sides = Sides::meeting;
            }
        }

        if ((m_sides == Sides::apart || m_sides == Sides::lasting) && right.isDue (m_going[1]))
            right.jump (m_past, m_room, m_going[1]);

        if (m_sides == Sides::meeting && left.fading < 0)
            m_sides = Sides::together;
    }

    [[nodiscard]] std::array<float, 2> read() noexcept
    {
        auto wet = m_readers[0].read (m_past, m_going[0].ratio);

        if (m_sides != Sides::together)
            wet[1] = m_readers[1].read (m_past, m_going[1].ratio)[1];

        return wet;
    }

    // Up to 16 samples, until the next update.
    void render (const AudioInput& in, const AudioOutput& out, int start, int count) noexcept
    {
        const auto feedsBack = m_feedback.value > 0.0 || m_feedback.step > 0.0;

        for (int i = start; i < start + count; ++i)
        {
            const std::array dry { in[0][i], in[1][i] };
            auto going = dry;

            if (feedsBack)
                for (size_t ch = 0; ch < 2; ++ch)
                    going[ch] += static_cast<float> (m_feedback.value * m_loops[ch].last());

            const auto low = m_lowPass.process (going[0], going[1]);
            m_past.write (low[0], low[1]);
            jump();
            const auto wet = read();

            for (size_t ch = 0; ch < 2; ++ch)
            {
                if (feedsBack)
                    m_loops[ch].process (static_cast<double> (wet[ch]));

                out[ch][i] = dry[ch] + static_cast<float> (m_mix.value) * (wet[ch] - dry[ch]);
            }

            m_feedback.value += m_feedback.step;
            m_mix.value += m_mix.step;
        }
    }

    double m_sampleRate = 48000.0;

    // Audio thread.
    std::array<ParamRamp, pitchShifterParams.size()> m_ramps;
    Past m_past;
    Workspace m_room;
    std::array<Going, 2> m_going;
    std::array<Reader, 2> m_readers;
    LowPass m_lowPass;
    double m_filteredFor = 0.0; // the ratio its cutoff was worked out for
    std::array<ShiftLoop, 2> m_loops;
    Glide m_feedback;
    Glide m_mix;
    int m_untilUpdate = 0;
    Sides m_sides = Sides::together;
    bool m_started = false;

    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerPitchShifter (NodeRegistry& registry)
{
    registry.add (pitchShifterDescriptor, [] { return std::make_unique<PitchShifterNode>(); });
}

} // namespace dawg
