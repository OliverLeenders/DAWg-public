#include "dawg/DrumSynth.h"
#include "dawg/DrumVoices.h"
#include "dawg/NodeRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>

// The Drum Synth's models as voice graphs (docs/design/drum-synth.md, DR19): what a pad becomes when its sound is opened as
// a graph. Each is made of the nodes that do what DrumVoices.cpp does in one loop, at the pad's settings, so it sounds like
// the pad did. The cymbal comes close at best, as no node has its 128 coupled modes.
//
// Every level falls through a Stages in Decibels into a Gain's amplitude, which is the same exponential fall as
// DrumEnvelope's.

namespace dawg
{

namespace
{
using namespace drumdecay;

constexpr double msPerSecond = 1000.0;
constexpr double percent = 100.0;
constexpr double quietest = -60.0;                // dB: an Oscillator's and a Noise's lowest Level
constexpr double middleC = 261.6255653005986;     // Hz: what an Oscillator plays at Pitch 0
constexpr double semitones = 12.0;                // in an octave
constexpr double wholeFall = 96.0 / 60.0;         // a stage in Decibels falls 96 dB, a drum's decay is to -60 dB
constexpr double timeConstants = 11.052408446371; // that a fall by 96 dB takes: ln 10^(96/20)

[[nodiscard]] double toDb (double gain) noexcept
{
    return 20.0 * std::log10 (std::max (gain, 1.0e-6));
}

// A Filter's Resonance for a damping k: 1.414 at 0 %, 0.04 at 100 % (FilterNode::stageDamping).
[[nodiscard]] double resonanceFor (double damping) noexcept
{
    constexpr double sharpest = 0.04;
    return percent * (std::numbers::sqrt2 - damping) / (std::numbers::sqrt2 - sharpest);
}

using Params = std::map<juce::String, double>;

// The Filter's modes and the Resonators' models used here, by their numbers.
constexpr double lowPass = 0.0;
constexpr double highPass = 1.0;
constexpr double bandPass = 2.0;
constexpr double plate = 5.0;

// How a level moves, in seconds: it waits, stays, and falls to -60 dB in `decay`, while it rises from nothing in `attack`.
struct Shape
{
    double decay = 0.1;
    double hold = 0.0;
    double attack = 0.0;
    double delay = 0.0;
};

class GraphWriter final
{
public:
    explicit GraphWriter (const std::function<ObjectId()>& newId)
        : m_newId (newId)
    {
        input = add (nodetype::voiceInput);
        expression = add (nodetype::noteExpression);
        cable (input, 0, expression, 0);
    }

    [[nodiscard]] ObjectId add (const char* type, Params params = {})
    {
        GraphNode node;
        node.id = m_newId();
        node.type = type;
        node.params = std::move (params);
        m_graph.nodes.push_back (std::move (node));
        return m_graph.nodes.back().id;
    }

    void cable (ObjectId from, int fromPort, ObjectId to, int toPort)
    {
        m_graph.connections.push_back ({ from, fromPort, to, toPort });
    }

    // Sound into a node's first input; returns the node, for the next.
    ObjectId through (ObjectId from, ObjectId to)
    {
        cable (from, 0, to, 0);
        return to;
    }

    // Moves a parameter by up to `amount` of its units. Sources with the same depth on one parameter share a slot.
    void move (ObjectId source, int port, ObjectId target, const char* param, double amount)
    {
        auto& node = nodeOf (target);
        const auto& descriptor = *NodeRegistry::builtin().find (node.type);
        const auto& info = descriptor.params[static_cast<size_t> (descriptor.indexOfParam (param))];
        const auto depth = std::clamp (amount / static_cast<double> (info.maxValue - info.minValue), -1.0, 1.0);
        moveBy (source, port, target, param, depth);
    }

    void moveBy (ObjectId source, int fromPort, ObjectId target, const char* param, double depth)
    {
        auto& node = nodeOf (target);
        const auto& inputs = NodeRegistry::builtin().find (node.type)->inputs;
        const auto pool = std::ranges::find_if (inputs, [] (const PortInfo& p)
                                                { return p.type == PortType::modulation && ! p.signal; });
        auto slot = static_cast<int> (pool - inputs.begin());

        while (node.modulations.contains (slot)
               && ! (node.modulations.at (slot).param == param
                     && juce::exactlyEqual (node.modulations.at (slot).depth, depth)))
            ++slot;

        node.modulations[slot] = { param, depth, true };
        const auto toPort = slot;
        cable (source, fromPort, target, toPort);
    }

    [[nodiscard]] ObjectId stages (const Shape& shape)
    {
        const auto waits = shape.delay > 0.0;
        const auto id = add (nodetype::stages, { { "curve", 1.0 },
                                                 { "level1", waits ? 0.0 : percent },
                                                 { "time1Ms", shape.delay * msPerSecond },
                                                 { "level2", percent },
                                                 { "time2Ms", (waits ? 0.0 : shape.hold) * msPerSecond },
                                                 { "level3", 0.0 },
                                                 { "time3Ms", shape.decay * wholeFall * msPerSecond },
                                                 { "time4Ms", 0.0 } });
        cable (input, 0, id, 0);
        return id;
    }

    // A level that follows a shape: a Gain closed at rest.
    ObjectId shaped (ObjectId from, const Shape& shape, double gain = 1.0)
    {
        const auto id = add (nodetype::gain, { { "amplitude", 0.0 }, { "gainDb", toDb (gain) }, { "exact", 1.0 } });
        through (from, id);
        move (stages (shape), 0, id, "amplitude", percent);
        return shape.attack > 0.0 ? risen (id, shape.attack) : id;
    }

    // A straight rise from nothing, which a stage in Decibels isn't: a Gain of its own, as the fall may run beside it.
    ObjectId risen (ObjectId from, double seconds)
    {
        const auto rise = add (nodetype::stages, { { "curve", 0.0 },
                                                   { "level1", 0.0 },
                                                   { "time1Ms", 0.0 },
                                                   { "level2", percent },
                                                   { "time2Ms", seconds * msPerSecond },
                                                   { "level3", percent },
                                                   { "time3Ms", 0.0 },
                                                   { "time4Ms", 0.0 } });
        cable (input, 0, rise, 0);
        const auto id = add (nodetype::gain, { { "amplitude", 0.0 }, { "exact", 1.0 } });
        through (from, id);
        move (rise, 0, id, "amplitude", percent);
        return id;
    }

    // An Oscillator of Basic shapes that starts at its zero with every hit and follows the pad's Tune.
    ObjectId oscillator (double frequency, double gain, double position)
    {
        const auto pitch = semitones * std::log2 (frequency / middleC);
        const auto coarse = std::clamp (std::round (pitch), -48.0, 48.0);
        const auto id = add (nodetype::oscillator, { { "position", position },
                                                     { "coarse", coarse },
                                                     { "fine", std::clamp ((pitch - coarse) * 100.0, -100.0, 100.0) },
                                                     { "level", std::clamp (toDb (gain), quietest, 0.0) } });
        move (expression, 0, id, "pitch", 240.0);
        return id;
    }

    ObjectId sine (double frequency, double gain) { return oscillator (frequency, gain, 0.0); }

    // What a pitch falls by onto its note: to 1 / e of it in each `seconds`, as PitchSweep's.
    [[nodiscard]] ObjectId sweep (double seconds) { return stages ({ seconds * timeConstants / wholeFall }); }

    // Each with a seed of its own, so two in a pad aren't the same noise.
    ObjectId noise (double gain, bool stereo = false)
    {
        return add (nodetype::noise, { { "level", std::clamp (toDb (gain), quietest, 0.0) },
                                       { "stereo", stereo ? 1.0 : 0.0 },
                                       { "seed", static_cast<double> (++m_noises) } });
    }

    // Off oversampling, as nothing is driven: it would delay every hit.
    ObjectId filter (ObjectId from, double mode, double cutoff, double damping, double slope = 0.0)
    {
        return through (from, add (nodetype::filter, { { "mode", mode },
                                                       { "cutoff", std::clamp (cutoff, 20.0, 20000.0) },
                                                       { "resonance", std::clamp (resonanceFor (damping), 0.0, 100.0) },
                                                       { "slope", slope },
                                                       { "oversampling", 0.0 } }));
    }

    // How hard the pad is hit opens a filter a little: by a quarter of its cutoff at full Vel. amount.
    void brighten (ObjectId filterNode, double amount, double most = 0.25)
    {
        constexpr double cutoffOctaves = 9.965784284662087; // 20 Hz to 20 kHz

        if (amount > 0.0)
            moveBy (expression, 3, filterNode, "cutoff", std::log2 (1.0 + most * amount) / cutoffOctaves);
    }

    // The last Gain, whose level follows the velocity squared by the pad's Vel. amount, and the Voice Output.
    [[nodiscard]] TrackGraph finish (const std::vector<ObjectId>& parts, double gain, double velocityAmount)
    {
        const auto last =
            add (nodetype::gain,
                 { { "gainDb", toDb (gain) }, { "amplitude", percent * (1.0 - velocityAmount) }, { "exact", 1.0 } });

        for (const auto part : parts)
            through (part, last);

        if (velocityAmount > 0.0)
        {
            constexpr double multiply = 2.0;
            const auto squared =
                add (nodetype::math, { { "scale", percent * velocityAmount }, { "combine", multiply } });
            cable (expression, 3, squared, 0);
            cable (expression, 3, squared, 1);
            move (squared, 0, last, "amplitude", percent);
        }

        through (last, add (nodetype::voiceOutput));
        layOut();
        return std::move (m_graph);
    }

    ObjectId input = 0;
    ObjectId expression = 0;

private:
    [[nodiscard]] GraphNode& nodeOf (ObjectId id)
    {
        return m_graph.nodes[static_cast<size_t> (m_graph.indexOfNode (id))];
    }

    // Columns by how far a node is from the input, each column centred.
    void layOut()
    {
        constexpr float column = 230.0f;
        constexpr float row = 170.0f;
        std::map<ObjectId, int> depths;
        const auto depthOf = [&] (ObjectId id, const auto& self) -> int
        {
            if (const auto known = depths.find (id); known != depths.end())
                return known->second;

            auto depth = 0;

            for (const auto& c : m_graph.connections)
                if (c.toNode == id)
                    depth = std::max (depth, 1 + self (c.fromNode, self));

            return depths[id] = depth;
        };
        std::map<int, std::vector<GraphNode*>> columns;

        for (auto& node : m_graph.nodes)
            columns[depthOf (node.id, depthOf)].push_back (&node);

        for (const auto& [depth, nodes] : columns)
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                nodes[i]->x = static_cast<float> (depth) * column;
                nodes[i]->y = (static_cast<float> (i) - static_cast<float> (nodes.size() - 1) / 2.0f) * row;
            }
    }

    const std::function<ObjectId()>& m_newId;
    TrackGraph m_graph;
    int m_noises = 0;
};

// What a pad is set to: its model's own values by id, and what of the common ones goes into the graph.
struct PadSettings
{
    const GraphNode& node;
    int pad = 0;
    DrumModel model = DrumModel::off;

    [[nodiscard]] double value (DrumModel owner, const char* id) const
    {
        const auto name = drumParamId (pad, owner, id);

        if (const auto found = node.params.find (name); found != node.params.end())
            return found->second;

        return drumSynthDescriptor().params[static_cast<size_t> (drumParamIndex (pad, owner, id))].defaultValue;
    }

    [[nodiscard]] double operator() (const char* id) const { return value (model, id); }
    [[nodiscard]] double share (const char* id) const { return value (model, id) / percent; }
    [[nodiscard]] double seconds (const char* id) const { return value (model, id) / msPerSecond; }
    [[nodiscard]] double decay() const { return value (DrumModel::off, "decay") / percent; }
    [[nodiscard]] double velocity() const { return value (DrumModel::off, "velocity") / percent; }
};

[[nodiscard]] TrackGraph kickGraph (GraphWriter& g, const PadSettings& pad)
{
    auto body = g.sine (pad ("pitch"), 1.0);
    g.move (g.sweep (pad.seconds ("sweepTime")), 0, body, "pitch", pad ("sweep"));
    body = g.shaped (body, { kickDecay * pad.decay(), pad.seconds ("hold") });

    // The Saturator's curve is tanh (g x) / g, with g a tenth at Drive 0 dB; a full sine stays at full scale.
    if (const auto drive = pad ("drive"); drive > 0.01)
    {
        const auto gain = std::pow (10.0, drive / 20.0);
        body = g.through (body, g.add (nodetype::saturator, { { "drive", std::min (drive + 20.0, 40.0) },
                                                              { "output", toDb (gain / std::tanh (gain)) },
                                                              { "oversampling", 0.0 } }));
    }

    const auto click = g.filter (g.noise (pad.share ("click")), bandPass, pad ("clickTone"), 1.0);
    g.brighten (click, pad.velocity());
    return g.finish ({ body, g.shaped (click, { 0.006 }) }, 0.7, pad.velocity());
}

[[nodiscard]] TrackGraph snareGraph (GraphWriter& g, const PadSettings& pad)
{
    const auto tone = pad.share ("tone");
    const auto body = std::min (1.0, 2.0 * (1.0 - tone));
    const auto sweep = g.sweep (0.015);
    const auto low = g.sine (pad ("pitch"), body);
    const auto high = g.sine (1.75 * pad ("pitch"), 0.6 * body);

    for (const auto mode : { low, high })
        g.move (sweep, 0, mode, "pitch", pad ("sweep"));

    const auto wires = g.filter (g.noise (std::min (1.0, 2.0 * tone) * pad.share ("snappy")), highPass,
                                 pad ("noiseTone"), std::numbers::sqrt2);
    g.brighten (wires, pad.velocity());
    const auto decay = snareDecay * pad.decay();
    return g.finish ({ g.shaped (low, { decay }), g.shaped (high, { 0.7 * decay }),
                       g.shaped (wires, { pad.seconds ("noiseDecay") * pad.decay() }) },
                     0.36, pad.velocity());
}

[[nodiscard]] TrackGraph tomGraph (GraphWriter& g, const PadSettings& pad)
{
    struct Mode
    {
        double ratio;
        double gain;
        double decay;
    };

    const auto overtones = pad.share ("overtones");
    const std::array<Mode, 3> modes {
        { { 1.0, 1.0, 1.0 }, { 1.59, 0.6 * overtones, 1.0 / 1.6 }, { 2.14, 0.4 * overtones, 1.0 / 2.3 } }
    };
    const auto sweep = g.sweep (pad.seconds ("sweepTime"));
    std::vector<ObjectId> parts;

    for (const auto& mode : modes)
    {
        const auto sine = g.sine (mode.ratio * pad ("pitch"), mode.gain);
        g.move (sweep, 0, sine, "pitch", pad ("sweep"));
        parts.push_back (g.shaped (sine, { tomDecay * mode.decay * pad.decay() }));
    }

    const auto stick = g.filter (g.noise (0.8 * pad.share ("stick")), bandPass, 3000.0, 1.0);
    g.brighten (stick, pad.velocity());
    parts.push_back (g.shaped (stick, { 0.012 }));
    return g.finish (parts, 0.6, pad.velocity());
}

[[nodiscard]] TrackGraph hatGraph (GraphWriter& g, const PadSettings& pad)
{
    constexpr double square = 100.0;
    constexpr double narrow = 1.0 / 3.0; // a band's damping, which is also what undoes its peak
    constexpr double steep = 1.0;        // 24 dB an octave
    const auto noise = pad.share ("noise");
    const auto colour = std::exp2 ((pad ("colour") - 50.0) / 50.0);
    const auto count = static_cast<double> (DrumMetal::frequencies.size());
    const auto metal = g.add (nodetype::gain, { { "gainDb", toDb ((1.0 - noise) * narrow / count) } });

    for (const auto frequency : DrumMetal::frequencies)
        g.through (g.oscillator (frequency, 1.0, square), metal);

    const auto top = g.filter (g.noise (noise), highPass, pad ("tone"), std::numbers::sqrt2, steep);
    g.brighten (top, pad.velocity(), 0.125);

    for (const auto band : { 3440.0, 7100.0 })
        g.through (g.filter (metal, bandPass, band * colour, narrow), top);

    return g.finish ({ g.shaped (top, { hatDecay * pad.decay(), pad.seconds ("attack"), pad.seconds ("attack") }) },
                     2.6, pad.velocity());
}

[[nodiscard]] TrackGraph clapGraph (GraphWriter& g, const PadSettings& pad)
{
    constexpr double damping = 0.7;
    const auto spread = pad.seconds ("spread");
    const auto bursts = std::clamp (static_cast<int> (std::lround (pad ("bursts"))), 2, 5);
    const auto hands = g.filter (g.noise (1.0), bandPass, pad ("tone"), damping);
    g.brighten (hands, pad.velocity());

    // A Stages for each burst, and one for the tail that starts with the last.
    const auto level = g.add (nodetype::gain, { { "gainDb", toDb (damping) }, { "amplitude", 0.0 }, { "exact", 1.0 } });
    g.through (hands, level);

    for (int i = 0; i < bursts; ++i)
        g.move (g.stages ({ std::max (0.004, 0.8 * spread), 0.0, 0.0, i * spread }), 0, level, "amplitude", percent);

    g.move (g.stages ({ clapDecay * pad.decay(), 0.0, 0.0, (bursts - 1) * spread }), 0, level, "amplitude",
            pad ("tail"));
    return g.finish ({ level }, 2.4, pad.velocity());
}

[[nodiscard]] TrackGraph rimGraph (GraphWriter& g, const PadSettings& pad)
{
    const auto tone = pad.share ("tone");
    const auto decay = rimDecay * pad.decay();
    const auto low = g.shaped (g.sine (pad ("pitch"), 1.0 - 0.6 * tone), { decay });
    const auto high = g.shaped (g.sine (2.3 * pad ("pitch"), 0.4 + 0.6 * tone), { 0.66 * decay });
    const auto click = g.filter (g.noise (pad.share ("click")), highPass, 2500.0, std::numbers::sqrt2);
    return g.finish ({ low, high, g.shaped (click, { 0.003 }) }, 0.5, pad.velocity());
}

// The one that is only near its model: 64 partials of a plate for the 128 modes, which don't feed each other when hit hard.
// Their level, pitch and tone were set by comparing the two in octave bands. It doesn't build up when hit again and again.
[[nodiscard]] TrackGraph cymbalGraph (GraphWriter& g, const PadSettings& pad)
{
    const auto ride = pad.share ("ride");
    const auto between = [ride] (double crash, double other) { return crash + (other - crash) * ride; };
    const auto decay = between (crashDecay, rideDecay) * pad.decay();
    const auto lowest = between (480.0, 400.0);

    const auto stick = g.filter (g.noise (1.0), lowPass, pad ("tone"), std::numbers::sqrt2);
    g.brighten (stick, pad.velocity(), 0.125);
    const auto modes = g.add (nodetype::resonators, { { "model", plate },
                                                      { "partials", 64.0 },
                                                      { "pitch", semitones * std::log2 (lowest / middleC) },
                                                      { "decayMs", 1.2 * decay * msPerSecond },
                                                      { "damping", between (7.5, 12.5) },
                                                      { "position", 37.0 },
                                                      { "tone", std::min (percent, 15.0 + pad ("colour") * 2.0 / 3.0) },
                                                      { "width", pad ("width") },
                                                      { "level", between (11.0, 14.0) } });
    g.move (g.expression, 0, modes, "pitch", 240.0);
    g.through (g.shaped (stick, { between (0.003, 0.0015) }), modes);

    // The wash, whose low-pass closes as it rings, and the sizzle that swells after the hit.
    const auto swell = pad.seconds ("swell");
    const auto wash = g.filter (g.filter (g.noise (pad.share ("wash"), true), highPass, 400.0, std::numbers::sqrt2),
                                lowPass, 4000.0, 0.9);
    g.moveBy (g.stages ({ 0.35 * decay * timeConstants / wholeFall }), 0, wash, "cutoff",
              std::log2 (2.5) / 9.965784284662087);
    const auto washLevel = g.add (nodetype::gain, { { "amplitude", 0.0 }, { "exact", 1.0 } });
    g.through (wash, washLevel);
    const auto washRise = 0.01 + 0.5 * swell;
    g.move (g.stages ({ 0.12 * decay, 0.5 * washRise }), 0, washLevel, "amplitude", 60.0); // it falls as it rises
    g.move (g.stages ({ decay, 0.5 * washRise }), 0, washLevel, "amplitude", 40.0);
    const auto washed = g.risen (washLevel, washRise);

    const auto sizzle = g.filter (g.noise (0.25 * pad.share ("sizzle")), highPass, 7000.0, std::numbers::sqrt2);
    return g.finish ({ modes, washed, g.shaped (sizzle, { 0.5 * decay, 0.5 * swell, swell }) },
                     std::pow (10.0, between (-7.6, -4.0) / 20.0), pad.velocity());
}

// To start from on a pad that plays nothing yet.
[[nodiscard]] TrackGraph plainGraph (GraphWriter& g, const PadSettings& pad)
{
    return g.finish ({ g.shaped (g.sine (0.5 * middleC, 1.0), { 0.4 }) }, 0.5, pad.velocity());
}
} // namespace

TrackGraph drumVoiceGraph (const GraphNode& node, int pad, const std::function<ObjectId()>& newId)
{
    GraphWriter writer (newId);
    const PadSettings settings { node, pad, drumPadsOf (node)[static_cast<size_t> (pad)].model };

    switch (settings.model)
    {
        case DrumModel::kick:
            return kickGraph (writer, settings);
        case DrumModel::snare:
            return snareGraph (writer, settings);
        case DrumModel::tom:
            return tomGraph (writer, settings);
        case DrumModel::hat:
            return hatGraph (writer, settings);
        case DrumModel::cymbal:
            return cymbalGraph (writer, settings);
        case DrumModel::clap:
            return clapGraph (writer, settings);
        case DrumModel::rim:
            return rimGraph (writer, settings);
        case DrumModel::off:
        case DrumModel::graph:
            break;
    }

    return plainGraph (writer, settings);
}

} // namespace dawg
