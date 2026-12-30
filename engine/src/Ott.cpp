#include "dawg/BuiltinNodes.h"
#include "dawg/Crossover.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"
#include "dawg/VarUtils.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

// OTT (docs/design/modern-bass.md, MB1-MB4): three bands, each turned down when it is loud and up when it is quiet, so that all of
// them end up at about the same level, whatever goes in.
//
// The gains are worked out every 16 samples, from the 16 before, and move evenly in between: three logarithms and three powers
// for each 16 samples, whatever the number of channels, and no latency.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> adaptivePort { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr auto adaptiveModPorts = withModulationInputs (adaptivePort);
constexpr int updateInterval = 16;
constexpr size_t bandCount = 3;

constexpr std::array<ParamInfo, 11> ottParams { {
    { "depth", "Depth", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "time", "Time", 10.0f, 1000.0f, 100.0f, ParamKind::continuous, "%", 100.0f },
    { "up", "Upward", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "down", "Downward", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
    { "low", "Low", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
    { "mid", "Mid", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
    { "high", "High", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
    { "lowCross", "Low / mid", 40.0f, 500.0f, 88.3f, ParamKind::continuous, "Hz", 150.0f },
    { "highCross", "Mid / high", 800.0f, 10000.0f, 2500.0f, ParamKind::continuous, "Hz", 2500.0f },
    { "input", "Input", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
    { "output", "Output", -24.0f, 24.0f, 0.0f, ParamKind::continuous, "dB" },
} };

enum OttParam : size_t
{
    depthParam,
    timeParam,
    upParam,
    downParam,
    lowParam, // the bands, lowest first: lowParam + band
    midParam,
    highParam,
    lowCrossParam,
    highCrossParam,
    inputParam,
    outputParam
};

const NodeDescriptor ottDescriptor { nodetype::ott, "OTT", adaptiveModPorts,    adaptivePort,
                                     ottParams,     true,  NodeCategory::effect };

// What a band does at full Depth, for its level after Input and `intoBandsDb`.
struct BandCurve
{
    float above;     // dB: what is louder is turned down to about here
    float below;     // dB: what is quieter is turned up
    float downSlope; // dB down for each dB above: 1 - 1 / ratio
    float makeUp;    // dB
    float attackMs;  // for the gain on its way down
    float releaseMs; // and up
};

constexpr std::array<BandCurve, bandCount> curves { {
    { -33.8f, -40.8f, 1.0f - 1.0f / 66.7f, 10.3f, 47.8f, 282.0f },
    { -30.2f, -41.8f, 1.0f - 1.0f / 66.7f, 5.7f, 22.4f, 282.0f },
    { -35.5f, -40.8f, 1.0f, 10.3f, 13.5f, 132.0f },
} };

constexpr float intoBandsDb = 5.2f;
constexpr float upSlope = 1.0f - 1.0f / 4.17f; // dB up for each dB below
constexpr double levelMs = 10.0;               // the time over which a band's level is measured

// Upward compression has no end by itself: silence would be turned up for ever, and a note's last breath with it. So the lift is
// largest at `liftUntil`, and gone at `liftGone`.
constexpr float liftUntil = -80.0f;
constexpr float liftGone = -100.0f;

[[nodiscard]] float liftDb (float level, float below) noexcept
{
    if (level >= below || level <= liftGone)
        return 0.0f;

    if (level >= liftUntil)
        return (below - level) * upSlope;

    return (below - liftUntil) * upSlope * (level - liftGone) / (liftUntil - liftGone);
}

// Exact comparison, to the bit, for change detection (a NaN, the "not yet" value, never matches).
[[nodiscard]] bool same (float a, float b) noexcept
{
    return std::bit_cast<std::uint32_t> (a) == std::bit_cast<std::uint32_t> (b) && ! std::isnan (a);
}

class OttNode final : public Node
{
public:
    OttNode()
        : Node (ottDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_crossovers.prepare (spec.sampleRate, 2);
        m_levelCoefficient = coefficient (levelMs);

        for (auto& ramp : m_ramps)
            ramp.prepare (spec.sampleRate);

        reset();
    }

    void reset() noexcept override
    {
        m_crossovers.reset();

        for (auto& ramp : m_ramps)
            ramp.reset();

        m_bands = {};
        m_untilUpdate = 0;
        m_started = false;
        m_time = std::nanf ("");
        m_crossoverHz.fill (std::nanf (""));

        for (size_t b = 0; b < bandCount; ++b)
        {
            m_levelMeters[b].store (meterFloor);
            m_changeMeters[b].store (0.0f);
        }
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    // For each band its level going in, and how far it is being turned up or down.
    [[nodiscard]] juce::var meters() const override
    {
        return makeObject ({ { "low", m_levelMeters[0].load() },
                             { "mid", m_levelMeters[1].load() },
                             { "high", m_levelMeters[2].load() },
                             { "lowChange", m_changeMeters[0].load() },
                             { "midChange", m_changeMeters[1].load() },
                             { "highChange", m_changeMeters[2].load() } });
    }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];
        const auto channels = static_cast<size_t> (std::clamp (context.channels, 1, 2));

        if (m_bypassed.load())
        {
            for (size_t ch = 0; ch < channels; ++ch)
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

            render (in, out, channels, s, count);
            s += count;
        }

        for (size_t b = 0; b < bandCount; ++b)
        {
            m_levelMeters[b].store (m_bands[b].level);
            m_changeMeters[b].store (m_bands[b].change * m_depth);
        }
    }

private:
    using Values = std::array<float, ottParams.size()>;
    static constexpr float meterFloor = -120.0f;

    struct Band
    {
        std::array<double, 2> energy {}; // of each channel, since the last update
        double power = 0.0;              // the level, smoothed over levelMs
        float level = meterFloor;        // dB
        float change = 0.0f;             // dB: what the compressor does, up or down
        float gain = 1.0f;
        float step = 0.0f; // per sample, until the next update
    };

    // What is left of a difference after 16 samples.
    [[nodiscard]] double coefficient (double ms) const noexcept
    {
        return std::exp (-updateInterval / (std::max (ms, 0.01) * 0.001 * m_sampleRate));
    }

    void update (const Values& now) noexcept
    {
        if (! (same (now[lowCrossParam], m_crossoverHz[0]) && same (now[highCrossParam], m_crossoverHz[1])))
        {
            m_crossoverHz = { now[lowCrossParam], now[highCrossParam] };
            m_crossovers.setFrequencies (m_crossoverHz);
        }

        if (! same (now[timeParam], m_time))
        {
            m_time = now[timeParam];

            for (size_t b = 0; b < bandCount; ++b)
            {
                const auto scale = static_cast<double> (m_time) / 100.0;
                m_attack[b] = static_cast<float> (coefficient (static_cast<double> (curves[b].attackMs) * scale));
                m_release[b] = static_cast<float> (coefficient (static_cast<double> (curves[b].releaseMs) * scale));
            }
        }

        const auto share = [&now] (size_t param) { return std::clamp (now[param] / 100.0f, 0.0f, 1.0f); };
        const auto up = share (upParam);
        const auto down = share (downParam);
        m_depth = share (depthParam);

        for (size_t b = 0; b < bandCount; ++b)
        {
            auto& band = m_bands[b];
            const auto& curve = curves[b];

            // The louder channel counts, and both get the same gain, so nothing moves in the stereo picture.
            const auto heard = std::max (band.energy[0], band.energy[1]) / updateInterval;
            band.energy = {};
            band.power = heard + (band.power - heard) * m_levelCoefficient;
            band.level = static_cast<float> (10.0 * std::log10 (band.power + 1.0e-12)) + now[inputParam] + intoBandsDb;

            const auto over = std::max (band.level - curve.above, 0.0f);
            const auto wanted = liftDb (band.level, curve.below) * up - over * curve.downSlope * down;
            band.change = wanted + (band.change - wanted) * (wanted < band.change ? m_attack[b] : m_release[b]);

            const auto db = now[inputParam] + (intoBandsDb + band.change + curve.makeUp) * m_depth + now[lowParam + b]
                            + now[outputParam];
            const auto gain = std::pow (10.0f, db / 20.0f);

            if (! m_started)
                band.gain = gain;

            band.step = (gain - band.gain) / static_cast<float> (updateInterval);
        }

        m_started = true;
    }

    // Up to 16 samples, until the next update.
    void render (const AudioInput& in, const AudioOutput& out, size_t channels, int start, int count) noexcept
    {
        std::array<std::array<float, updateInterval>, bandCount> pieces {};
        std::array<float*, bandCount> parts {};

        for (size_t b = 0; b < bandCount; ++b)
            parts[b] = pieces[b].data();

        for (size_t ch = 0; ch < channels; ++ch)
        {
            m_crossovers.process (ch, in[ch] + start, parts, nullptr, count);
            std::array<float, updateInterval> sum {};

            for (size_t b = 0; b < bandCount; ++b)
            {
                const auto& piece = pieces[b];
                auto& band = m_bands[b];
                auto energy = 0.0f;

                for (size_t i = 0; i < static_cast<size_t> (count); ++i)
                {
                    energy += piece[i] * piece[i];
                    sum[i] += piece[i] * (band.gain + band.step * static_cast<float> (i));
                }

                band.energy[ch] += static_cast<double> (energy);
            }

            juce::FloatVectorOperations::copy (out[ch] + start, sum.data(), count);
        }

        for (auto& band : m_bands)
            band.gain += band.step * static_cast<float> (count);
    }

    double m_sampleRate = 48000.0;
    double m_levelCoefficient = 0.0;

    // Audio thread.
    std::array<ParamRamp, ottParams.size()> m_ramps;
    MinimumPhaseCrossovers m_crossovers;
    std::array<float, bandCount - 1> m_crossoverHz {};
    std::array<Band, bandCount> m_bands;
    std::array<float, bandCount> m_attack {};
    std::array<float, bandCount> m_release {};
    float m_time = 0.0f;
    float m_depth = 1.0f;
    int m_untilUpdate = 0;
    bool m_started = false;

    std::array<std::atomic<float>, bandCount> m_levelMeters { meterFloor, meterFloor, meterFloor };
    std::array<std::atomic<float>, bandCount> m_changeMeters {};
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerOtt (NodeRegistry& registry)
{
    registry.add (ottDescriptor, [] { return std::make_unique<OttNode>(); });
}

} // namespace dawg
