#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>

// Ring Mod (docs/design/voice-instrument-roadmap.md, C4): multiplies its two audio inputs, channel by channel, and mixes
// the product with A. In a voice graph it rings two oscillators; on a track, A is the chain's audio and B can be wired
// in the graph or come from another track as a key send (B is its second input; docs/design/sidechain.md, K1).

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 2> ringInputs { {
    { PortType::audio, "A" },
    { PortType::audio, "B" },
} };

constexpr auto ringModInputs = withModulationInputs (ringInputs);
constexpr std::array<PortInfo, 1> ringOutput { { { PortType::audio, "Out" } } };

constexpr std::array<ParamInfo, 1> ringParams { {
    { "mix", "Mix", 0.0f, 100.0f, 100.0f, ParamKind::continuous, "%" },
} };

const NodeDescriptor ringModDescriptor { nodetype::ringMod, "Ring Mod", ringModInputs,       ringOutput,
                                         ringParams,        true,       NodeCategory::effect };

class RingModNode final : public Node
{
public:
    RingModNode()
        : Node (ringModDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override { m_mix.prepare (spec.sampleRate); }

    void reset() noexcept override { m_mix.reset(); }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];
        const auto bypassed = m_bypassed.load();

        const auto channel = [&context] (size_t port, size_t ch) -> const float*
        { return port < context.audioInputs.size() ? context.audioInputs[port][ch] : nullptr; };
        const std::array<const float*, 2> a { channel (0, 0), channel (0, 1) };
        const std::array<const float*, 2> b { channel (1, 0), channel (1, 1) };
        m_mix.begin (params().get (0), context.modulatedValues (0));

        for (int s = 0; s < context.numSamples; ++s)
        {
            // Bypassed, A passes through as it would at no mix.
            const auto wetness = std::clamp (m_mix.next (s) / 100.0f, 0.0f, 1.0f);
            const auto mix = bypassed ? 0.0f : wetness;

            for (size_t ch = 0; ch < 2; ++ch)
            {
                const auto dry = a[ch] != nullptr ? a[ch][s] : 0.0f;
                const auto wet = dry * (b[ch] != nullptr ? b[ch][s] : 0.0f);
                out[ch][s] = dry + (wet - dry) * mix;
            }
        }
    }

private:
    ParamRamp m_mix;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerRingMod (NodeRegistry& registry)
{
    registry.add (ringModDescriptor, [] { return std::make_unique<RingModNode>(); });
}

} // namespace dawg
