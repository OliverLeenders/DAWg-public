#include "dawg/BuiltinNodes.h"
#include "dawg/Crossover.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/TransparentAdaa.h"
#include "dawg/VarUtils.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

// Rotary (docs/design/sound-nodes.md, ND9): a Leslie cabinet and two microphones. An amplifier, a crossover, a horn for what is
// above it and a drum for what is below, each turning at its own speed and in its own time.
//
// Nothing here is an LFO. The mouth of a rotor goes round a circle, and what a microphone hears of it follows from where the mouth
// is and where it points: how long the sound travels, which bends its pitch, how loud it is, and how bright. The horn is heard a
// second time from the cabinet's back wall, as if from a horn behind it that turns the other way.

namespace dawg
{

namespace
{
constexpr double pi = std::numbers::pi;
constexpr double soundSpeed = 343.0; // m/s
constexpr double crossoverHz = 800.0;

// The cabinet, in metres. A 122 is 74 x 52 cm from outside, so the horn's mouth has to turn within 26 cm of the axis.
constexpr double hornRadius = 0.19;
constexpr double drumRadius = 0.15;
constexpr double backWall = 0.26;      // behind the axis
constexpr double wallReflection = 0.5; // what comes back from it

constexpr double hornSlowRpm = 48.0;
constexpr double hornFastRpm = 400.0;
constexpr double drumSlowRpm = 40.0;
constexpr double drumFastRpm = 340.0;
constexpr double drumRunUp = 5.0; // times the horn's: the drum is that much heavier

constexpr std::array<ParamInfo, 9> rotaryParams { {
    { "speed", "Speed", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" }, // 0 is slow (chorale), 100 fast (tremolo)
    { "brake", "Brake", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "horn", "Horn speed", 25.0f, 200.0f, 100.0f, ParamKind::continuous, "%" },
    { "drum", "Drum speed", 25.0f, 200.0f, 100.0f, ParamKind::continuous, "%" },
    { "runUp", "Run-up", 0.1f, 10.0f, 1.0f, ParamKind::continuous, "s", 1.0f },
    { "distance", "Mic distance", 30.0f, 200.0f, 80.0f, ParamKind::continuous, "cm", 80.0f },
    { "width", "Width", 0.0f, 180.0f, 100.0f, ParamKind::continuous, "\xc2\xb0" },
    { "drive", "Drive", 0.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

enum RotaryParam : size_t
{
    speedParam,
    brakeParam,
    hornParam,
    drumParam,
    runUpParam,
    distanceParam,
    widthParam,
    driveParam,
    mixParam,
};

constexpr std::array<PortInfo, 1> input { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr std::array<PortInfo, 1> output { { { PortType::audio, "Audio" } } };
constexpr auto inputs = withModulationInputs (input);

const NodeDescriptor rotaryDescriptor { nodetype::rotary,    "Rotary", inputs, output, rotaryParams, true,
                                        NodeCategory::effect };

struct Point
{
    double x = 0.0;
    double y = 0.0;
};

[[nodiscard]] Point pointAt (double radius, double angle) noexcept
{
    return { radius * std::cos (angle), radius * std::sin (angle) };
}

/**
    How a rotor's mouth sounds from behind, against 1 from the front: below and above the frequency where it starts to aim.
*/
struct Directivity
{
    double low = 1.0;
    double high = 1.0;
};

// Up to 1.7 kHz or so the horn only gets quieter as it turns away; above, the more so the higher the sound (Smith and others,
// DAFx-02, who measured one). The drum aims its low notes hardly at all.
constexpr double hornAimsFrom = 1700.0;
constexpr double drumAimsFrom = 200.0;
constexpr Directivity hornBehind { 0.5, 0.1 };
constexpr Directivity drumBehind { 0.85, 0.45 };

constexpr int updateInterval = 16;
using Piece = std::array<float, updateInterval>; // up to 16 samples, between two updates

/**
    What a rotor has played lately. A power of two long, so that finding a place in it takes no division.
*/
class Line
{
public:
    /// The shortest delay that can be read: the curve through the samples reaches one past the place.
    static constexpr float shortest = 2.0f;

    /**
        Makes room. Allocates.

        @param longest  The longest delay that will be read, in samples.
    */
    void prepare (double longest)
    {
        const auto size = juce::nextPowerOfTwo (static_cast<int> (std::ceil (longest)) + updateInterval + 4);
        m_samples.assign (static_cast<size_t> (size), 0.0f);
        m_mask = static_cast<unsigned> (size - 1);
        m_at = 0;
    }

    /**
        Forgets everything.
    */
    void reset() noexcept
    {
        std::ranges::fill (m_samples, 0.0f);
        m_at = 0;
    }

    /**
        Puts samples at the end. Those just put there are the ones read() counts from.
    */
    void write (const Piece& piece, int count) noexcept
    {
        for (int i = 0; i < count; ++i)
            m_samples[(m_at + static_cast<unsigned> (i)) & m_mask] = piece[static_cast<size_t> (i)];

        m_at += static_cast<unsigned> (count);
    }

    /**
        A smooth curve through the samples (Catmull-Rom).

        @param back   How many samples before the end.
        @param delay  And how far before that, at least `shortest`.
    */
    [[nodiscard]] float read (int back, float delay) const noexcept
    {
        const auto whole = static_cast<int> (delay);
        const auto t = 1.0f - (delay - static_cast<float> (whole));
        const auto first = m_at - static_cast<unsigned> (back + whole + 2);
        const auto a = m_samples[first & m_mask];
        const auto b = m_samples[(first + 1) & m_mask];
        const auto c = m_samples[(first + 2) & m_mask];
        const auto d = m_samples[(first + 3) & m_mask];
        return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    }

private:
    std::vector<float> m_samples;
    unsigned m_mask = 0;
    unsigned m_at = 0;
};

/**
    A path from a rotor to a microphone: its delay and the levels of what is below and above where the rotor aims, moving in a
    straight line between two updates.
*/
class Path
{
public:
    /**
        Delay in samples, and the two levels.
    */
    struct Aim
    {
        float delay = Line::shortest;
        float low = 0.0f;
        float high = 0.0f;
    };

    /**
        Heads for new values, to be there at the next update; or takes them at once.
    */
    void aim (const Aim& to, bool atOnce) noexcept
    {
        constexpr auto each = 1.0f / static_cast<float> (updateInterval);
        m_now = atOnce ? to : m_target;
        m_target = to;
        m_step = { (to.delay - m_now.delay) * each, (to.low - m_now.low) * each, (to.high - m_now.high) * each };
    }

    /**
        Adds what the microphone hears.

        @param line      The rotor's signal, with this piece at its end.
        @param aimsFrom  The coefficient of the one-pole filter that splits it.
        @param heard     Where to add it.
        @param count     How many samples.
    */
    void add (const Line& line, float aimsFrom, Piece& heard, int count) noexcept
    {
        auto now = m_now;
        auto split = m_split;

        for (int i = 0; i < count; ++i)
        {
            const auto x = line.read (count - 1 - i, now.delay);
            split += (x - split) * aimsFrom;
            heard[static_cast<size_t> (i)] += split * now.low + (x - split) * now.high;
            now.delay += m_step.delay;
            now.low += m_step.low;
            now.high += m_step.high;
        }

        m_now = now;
        m_split = split;
    }

    /**
        Forgets the sound.
    */
    void clear() noexcept { m_split = 0.0f; }

private:
    Aim m_now;
    Aim m_step;
    Aim m_target;
    float m_split = 0.0f;
};

/**
    A horn or a drum: how fast it turns and where it points.
*/
class Rotor
{
public:
    /**
        Takes a speed at once and points to the front.
    */
    void start (double hz) noexcept
    {
        m_hz = hz;
        m_turns = 0.0;
    }

    /**
        Turns on, and gets nearer to a speed.

        @param target   The speed it is driven at, in Hz; 0 brakes it, and it comes to rest pointing to the front.
        @param runUp    How long it takes for a change of speed, to within 5 %.
        @param seconds  The time that passes.
    */
    void turn (double target, double runUp, double seconds) noexcept
    {
        constexpr double creep = 0.25; // Hz, the last of its turning
        constexpr double settling = 2.0;
        m_hz += (target - m_hz) * (1.0 - std::exp (-3.0 * seconds / runUp));

        if (target <= 0.0 && m_hz <= creep)
            m_hz = m_turns > 0.0 ? std::min (creep, (1.0 - m_turns) * settling) : 0.0;

        m_turns += m_hz * seconds;
        m_turns -= std::floor (m_turns);

        if (target <= 0.0 && 1.0 - m_turns < 1.0e-5)
            m_turns = 0.0;
    }

    /// Where it points, in turns from the front.
    [[nodiscard]] double turns() const noexcept { return m_turns; }
    /// How fast it turns.
    [[nodiscard]] double hz() const noexcept { return m_hz; }

private:
    double m_hz = 0.0;
    double m_turns = 0.0;
};

class RotaryNode final : public Node
{
public:
    RotaryNode()
        : Node (rotaryDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_crossover = crossover::Section::at (crossoverHz, spec.sampleRate);
        const auto coefficient = [&spec] (double hz)
        { return static_cast<float> (1.0 - std::exp (-2.0 * pi * hz / spec.sampleRate)); };
        m_hornAims = coefficient (hornAimsFrom);
        m_drumAims = coefficient (drumAimsFrom);

        for (auto* line : { &m_hornLine, &m_drumLine })
            line->prepare (longestPath / soundSpeed * spec.sampleRate + Line::shortest);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        for (auto& ramp : m_ramps)
            ramp.reset();

        m_shaper = {};
        m_bands = {};
        m_hornLine.reset();
        m_drumLine.reset();

        for (auto& ear : m_ears)
            for (auto* path : { &ear.horn, &ear.wall, &ear.drum })
                path->clear();

        m_started = false;
        m_untilUpdate = 0;
        m_driveDb = std::nanf ("");
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    [[nodiscard]] juce::var meters() const override
    {
        return makeObject ({ { "horn", m_hornMeter.load() },
                             { "drum", m_drumMeter.load() },
                             { "hornHz", m_hornHzMeter.load() },
                             { "drumHz", m_drumHzMeter.load() } });
    }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const std::array<const float*, 2> dry { in[0], in[1] };

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < 2; ++ch)
                if (out[ch] != dry[ch])
                    juce::FloatVectorOperations::copy (out[ch], dry[ch], context.numSamples);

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

            // The rotors move on every 16 samples, wherever a block ends.
            std::array<double, mixParam> now {};

            for (size_t i = 0; i < driveParam; ++i)
                now[i] = static_cast<double> (m_ramps[i].advance (s, count));

            if (starts)
                update (now);

            render (dry, out, s, count);

            s += count;
        }

        m_hornMeter.store (static_cast<float> (m_horn.turns()));
        m_drumMeter.store (static_cast<float> (m_drum.turns()));
        m_hornHzMeter.store (static_cast<float> (m_horn.hz()));
        m_drumHzMeter.store (static_cast<float> (m_drum.hz()));
    }

private:
    static constexpr double longestPath = 2.0 * (backWall + hornRadius); // m, over the shortest, whatever the distance

    // What one microphone hears.
    struct Ear
    {
        Path horn;
        Path wall;
        Path drum;
    };

    // The speed between slow and fast in equal ratios, as a dial would have it.
    [[nodiscard]] static double drivenHz (double slowRpm, double fastRpm, double speed, double percent) noexcept
    {
        return slowRpm * std::pow (fastRpm / slowRpm, std::clamp (speed, 0.0, 100.0) / 100.0) * percent / 100.0 / 60.0;
    }

    /**
        A path from a mouth to a microphone.

        @param mouth     Where the mouth is.
        @param towards   Which way it points: a direction of length 1.
        @param ear       Where the microphone is.
        @param distance  The microphone's from the axis, where a level of 1 is.
        @param radius    The mouth's from the axis, so that the shortest path takes no time.
        @param behind    How the mouth sounds from behind.
        @param level     The path's level.
    */
    [[nodiscard]] Path::Aim pathTo (Point mouth, Point towards, Point ear, double distance, double radius,
                                    Directivity behind, double level) const noexcept
    {
        const Point way { ear.x - mouth.x, ear.y - mouth.y };
        const auto length = std::hypot (way.x, way.y);
        const auto facing = 0.5 + 0.5 * (way.x * towards.x + way.y * towards.y) / length; // 1 in front, 0 behind
        const auto gain = level * distance / length;
        const auto late =
            (length - (distance - radius)) / soundSpeed * m_sampleRate; // after the shortest path there is
        return { Line::shortest + static_cast<float> (std::max (late, 0.0)),
                 static_cast<float> (gain * (behind.low + (1.0 - behind.low) * facing)),
                 static_cast<float> (gain * (behind.high + (1.0 - behind.high) * facing * facing)) };
    }

    void update (const std::array<double, mixParam>& now) noexcept
    {
        const auto brake = params().get (brakeParam) >= 0.5f;
        const auto hornHz = brake ? 0.0 : drivenHz (hornSlowRpm, hornFastRpm, now[speedParam], now[hornParam]);
        const auto drumHz = brake ? 0.0 : drivenHz (drumSlowRpm, drumFastRpm, now[speedParam], now[drumParam]);
        const auto fresh = ! m_started;

        if (fresh)
        {
            m_started = true;
            m_horn.start (hornHz);
            m_drum.start (drumHz);
            place (now, true);
        }

        const auto seconds = updateInterval / m_sampleRate;
        const auto runUp = std::max (now[runUpParam], 0.01);
        m_horn.turn (hornHz, runUp, seconds);
        m_drum.turn (drumHz, runUp * drumRunUp, seconds);
        place (now, false);
    }

    // Heads every path for where the rotors now are.
    void place (const std::array<double, mixParam>& now, bool atOnce) noexcept
    {
        const auto distance = std::max (now[distanceParam] / 100.0, hornRadius + 0.05);
        const auto half = std::clamp (now[widthParam], 0.0, 180.0) / 360.0 * pi;
        const auto hornTowards = pointAt (1.0, 2.0 * pi * m_horn.turns());
        const auto drumTowards = pointAt (1.0, -2.0 * pi * m_drum.turns()); // the other way round
        const Point horn { hornRadius * hornTowards.x, hornRadius * hornTowards.y };
        const Point mirrored { -2.0 * backWall - horn.x, horn.y };
        const Point drum { drumRadius * drumTowards.x, drumRadius * drumTowards.y };

        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& ear = m_ears[ch];
            const auto at = pointAt (distance, ch == 0 ? half : -half);
            ear.horn.aim (pathTo (horn, hornTowards, at, distance, hornRadius, hornBehind, hornLevel), atOnce);
            ear.wall.aim (pathTo (mirrored, { -hornTowards.x, hornTowards.y }, at, distance, hornRadius, hornBehind,
                                  hornLevel * wallReflection),
                          atOnce);
            ear.drum.aim (pathTo (drum, drumTowards, at, distance, drumRadius, drumBehind, drumLevel), atOnce);
        }
    }

    // tanh's antiderivative log cosh u, in a form that doesn't overflow.
    [[nodiscard]] static double logCosh (double u) noexcept
    {
        const auto a = std::abs (u);
        return a + std::log1p (std::exp (-2.0 * a)) - std::numbers::ln2;
    }

    // The amplifier: full scale stays full scale at any Drive, and what is below comes up.
    [[nodiscard]] double amplify (double x, float driveDb) noexcept
    {
        if (! juce::exactlyEqual (driveDb, m_driveDb))
        {
            constexpr double straight = 0.01; // as good as a straight line
            m_driveDb = driveDb;
            m_push = std::max (std::pow (10.0, static_cast<double> (driveDb) / 20.0) - 1.0, straight);
            m_pull = 1.0 / std::tanh (m_push);
        }

        constexpr double tolerance = 1.0e-5;
        return m_pull * adaa::step (m_shaper, x * m_push, [] (double u) { return std::tanh (u); }, logCosh, tolerance);
    }

    // Up to 16 samples, until the next update.
    void render (const std::array<const float*, 2>& dry, const AudioOutput& out, int start, int count) noexcept
    {
        Piece lows {};
        Piece highs {};

        for (int i = 0; i < count; ++i)
        {
            const auto both = static_cast<double> (dry[0][start + i]) + static_cast<double> (dry[1][start + i]);
            const auto driven = amplify (0.5 * both, m_ramps[driveParam].next (start + i));
            const auto [low, high] = m_bands.split (m_crossover, static_cast<float> (driven));
            lows[static_cast<size_t> (i)] = low;
            highs[static_cast<size_t> (i)] = high;
        }

        m_hornLine.write (highs, count);
        m_drumLine.write (lows, count);
        std::array<Piece, 2> heard {};

        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& ear = m_ears[ch];
            ear.horn.add (m_hornLine, m_hornAims, heard[ch], count);
            ear.wall.add (m_hornLine, m_hornAims, heard[ch], count);
            ear.drum.add (m_drumLine, m_drumAims, heard[ch], count);
        }

        for (int i = 0; i < count; ++i)
        {
            const auto mix = std::clamp (m_ramps[mixParam].next (start + i) / 100.0f, 0.0f, 1.0f);
            const std::array straight { dry[0][start + i], dry[1][start + i] };

            for (size_t ch = 0; ch < 2; ++ch)
                out[ch][start + i] = straight[ch] + (heard[ch][static_cast<size_t> (i)] - straight[ch]) * mix;
        }
    }

    // A steady signal is about as loud through the turning cabinet as without it.
    static constexpr double hornLevel = 1.5;
    static constexpr double drumLevel = 1.15;

    double m_sampleRate = 48000.0;
    crossover::Section m_crossover;
    float m_hornAims = 0.0f;
    float m_drumAims = 0.0f;

    // Audio thread.
    std::array<ParamRamp, rotaryParams.size()> m_ramps;
    adaa::State m_shaper;
    float m_driveDb = 0.0f;
    double m_push = 1.0;
    double m_pull = 1.0;
    crossover::LinkwitzRiley4 m_bands;
    Line m_hornLine;
    Line m_drumLine;
    Rotor m_horn;
    Rotor m_drum;
    std::array<Ear, 2> m_ears;
    bool m_started = false;
    int m_untilUpdate = 0;

    std::atomic<float> m_hornMeter { 0.0f };
    std::atomic<float> m_drumMeter { 0.0f };
    std::atomic<float> m_hornHzMeter { 0.0f };
    std::atomic<float> m_drumHzMeter { 0.0f };
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerRotary (NodeRegistry& registry)
{
    registry.add (rotaryDescriptor, [] { return std::make_unique<RotaryNode>(); });
}

} // namespace dawg
