#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/VarUtils.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <vector>

// The Oscilloscope node (docs/design/oscilloscope.md): passes its input through untouched. While its panel is shown,
// the analyser tap records its output and panelMeters() (message thread) hands the panel every sample since the last
// frame; the panel finds the trigger and draws. The audio thread does nothing but copy, as for every node's tap.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> oscilloscopePort { { { PortType::audio, "Audio" } } };

constexpr std::array<const char*, 3> triggerChoices { "Free", "Edge", "Hit" };
constexpr std::array<const char*, 2> channelChoices { "Mono", "Left and right" };

// None of these change the sound, so none is a modulation target.
constexpr std::array<ParamInfo, 5> oscilloscopeParams { {
    { "time",
      "Time",
      0.5f,
      2000.0f,
      20.0f,
      ParamKind::continuous,
      "ms",
      50.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "gain", "Gain", -12.0f, 48.0f, 0.0f, ParamKind::continuous, "dB", 0.0f, {}, ModulationPolarity::bipolar, false },
    { "trigger", "Trigger", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, triggerChoices, ModulationPolarity::bipolar,
      false },
    { "level", "Level", 0.0f, 100.0f, 5.0f, ParamKind::continuous, "%", 10.0f, {}, ModulationPolarity::bipolar, false },
    { "channels", "Channels", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, channelChoices,
      ModulationPolarity::bipolar, false },
} };

const NodeDescriptor oscilloscopeDescriptor { nodetype::oscilloscope, "Oscilloscope",     oscilloscopePort,
                                              oscilloscopePort,       oscilloscopeParams, true,
                                              NodeCategory::utility };

// A panel frame this long after the last one finds the tap's ring stale (the panel was hidden): start afresh.
constexpr double staleMs = 250.0;

class OscilloscopeNode final : public Node
{
public:
    OscilloscopeNode()
        : Node (oscilloscopeDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override { m_sampleRate.store (spec.sampleRate); }

    void configure (const GraphNode& /*node*/) override {}

    void process (const ProcessContext& context) noexcept override
    {
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];

        for (size_t ch = 0; ch < 2; ++ch)
            if (in[ch] != out[ch])
                juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);
    }

    [[nodiscard]] juce::var panelMeters() const override
    {
        auto* tap = activeTap();

        if (tap == nullptr)
            return {};

        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto stale = tap != m_tap || now - m_lastCallMs > staleMs;
        m_lastCallMs = now;

        if (stale)
        {
            m_tap = tap;
            m_position = tap->written();
        }

        m_left.resize (AnalyserTap::capacity);
        m_right.resize (AnalyserTap::capacity);
        const auto frames = tap->readSince (m_position, m_left, m_right);

        return makeObject ({ { "view", "oscilloscope" },
                             { "sampleRate", m_sampleRate.load() },
                             { "stale", stale },
                             { "left", samplesToBase64 (std::span<const float> (m_left).first (frames)) },
                             { "right", samplesToBase64 (std::span<const float> (m_right).first (frames)) } });
    }

private:
    std::atomic<double> m_sampleRate { 48000.0 };

    // Message thread only (panelMeters() is const for the panels' sake).
    mutable const AnalyserTap* m_tap = nullptr;
    mutable size_t m_position = 0;
    mutable double m_lastCallMs = 0.0;
    mutable std::vector<float> m_left, m_right;
};
} // namespace

void registerOscilloscope (NodeRegistry& registry)
{
    registry.add (oscilloscopeDescriptor, [] { return std::make_unique<OscilloscopeNode>(); });
}

} // namespace dawg
