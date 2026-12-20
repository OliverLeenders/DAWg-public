#include "dawg/BuiltinNodes.h"
#include "dawg/CompiledEngine.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Random.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>

// Noise (docs/design/voice-instrument-roadmap.md, C1): white, pink or brown noise, a source of its own beside the
// oscillator, as synths with wavetable oscillators keep theirs. Stereo plays a different noise on each side; mono the
// same on both. The noise comes from the node's seed (A3): a note gets the same noise on every play, unless the node is
// set to new noise per play.

namespace dawg
{

namespace
{
constexpr float toggleThreshold = 0.5f;

constexpr std::array<const char*, 3> colourChoices { "White", "Pink", "Brown" };

constexpr std::array<ParamInfo, 5> noiseParams { {
    { "colour", "Colour", 0.0f, static_cast<float> (colourChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      colourChoices },
    { "level", "Level", -60.0f, 0.0f, -12.0f, ParamKind::continuous, "dB" },
    { "stereo", "Stereo", 0.0f, 1.0f, 1.0f, ParamKind::toggle },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum NoiseParam : size_t
{
    colourParam,
    levelParam,
    stereoParam,
    seedParam,
    newPerPlayParam,
};

constexpr std::array<PortInfo, 0> noBaseInputs {};
constexpr auto noiseInputs = withModulationInputs (noBaseInputs);
constexpr std::array<PortInfo, 1> stereoOutput { { { PortType::audio, "Audio" } } };

const NodeDescriptor noiseDescriptor { nodetype::noise, "Noise", noiseInputs,          stereoOutput,
                                       noiseParams,     true,    NodeCategory::utility };

// One side's coloured noise, filtered from white: pink by Paul Kellet's filter bank, falling 3 dB an octave, and brown
// by a leaky integrator, 6 dB an octave. Both are scaled to about the white noise's level.
struct Colour
{
    std::array<double, 7> pinkState {};
    double brownState = 0.0;

    [[nodiscard]] double pink (double white) noexcept
    {
        auto& b = pinkState;
        b[0] = 0.99886 * b[0] + white * 0.0555179;
        b[1] = 0.99332 * b[1] + white * 0.0750759;
        b[2] = 0.96900 * b[2] + white * 0.1538520;
        b[3] = 0.86650 * b[3] + white * 0.3104856;
        b[4] = 0.55000 * b[4] + white * 0.5329522;
        b[5] = -0.7616 * b[5] - white * 0.0168980;
        const auto out = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + white * 0.5362;
        b[6] = white * 0.115926;
        return out * 0.2;
    }

    [[nodiscard]] double brown (double white) noexcept
    {
        brownState = (brownState + 0.02 * white) / 1.02;
        return brownState * 3.5;
    }

    [[nodiscard]] double next (int colour, double white) noexcept
    {
        if (colour == 1)
            return pink (white);

        return colour == 2 ? brown (white) : white;
    }
};

[[nodiscard]] float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db / 20.0f);
}

class NoiseNode final : public Node
{
public:
    NoiseNode()
        : Node (noiseDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_levelCoefficient = modulationSmoothingCoefficient (spec.sampleRate);
        m_started = false;
        m_snapLevel = true;
    }

    void reset() noexcept override
    {
        m_started = false;
        m_snapLevel = true;
        m_colours = {};
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load())
        {
            juce::FloatVectorOperations::clear (out[0], context.numSamples);
            juce::FloatVectorOperations::clear (out[1], context.numSamples);
            return;
        }

        // The parameters are applied after prepare(), so the seed is read on the first block.
        if (! m_started)
        {
            const auto own = params().get (newPerPlayParam) >= toggleThreshold
                                 ? freshSeed()
                                 : static_cast<juce::uint64> (params().get (seedParam));
            m_random.seed (randomSeed (own));
            m_started = true;
        }

        const auto* levels = context.modulatedValues (levelParam);
        const auto fixedLevel = params().get (levelParam);

        if (m_snapLevel)
        {
            m_level = dbToGain (levels != nullptr ? levels[0] : fixedLevel);
            m_snapLevel = false;
        }

        const auto colour = std::clamp (static_cast<int> (std::lround (params().get (colourParam))), 0,
                                        static_cast<int> (colourChoices.size()) - 1);
        const auto stereo = params().get (stereoParam) >= toggleThreshold;
        auto current = m_level;
        auto target = dbToGain (fixedLevel);
        auto lastDb = fixedLevel;

        for (int s = 0; s < context.numSamples; ++s)
        {
            if (levels != nullptr && ! juce::exactlyEqual (levels[s], lastDb))
            {
                lastDb = levels[s];
                target = dbToGain (lastDb);
            }

            current += (target - current) * m_levelCoefficient;
            const auto left = m_colours[0].next (colour, static_cast<double> (m_random.bipolar()));
            const auto right = stereo ? m_colours[1].next (colour, static_cast<double> (m_random.bipolar())) : left;
            out[0][s] = static_cast<float> (left) * current;
            out[1][s] = static_cast<float> (right) * current;
        }

        m_level = current;
    }

private:
    Random m_random;
    std::array<Colour, 2> m_colours {};
    float m_level = 0.0f;
    float m_levelCoefficient = 1.0f;
    bool m_started = false;   // whether the noise has been seeded from the parameters
    bool m_snapLevel = false; // whether the level jumps to its value on the next block
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerNoise (NodeRegistry& registry)
{
    registry.add (noiseDescriptor, [] { return std::make_unique<NoiseNode>(); });
}

} // namespace dawg
