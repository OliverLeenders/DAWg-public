#include "dawg/BuiltinNodes.h"
#include "dawg/Model.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/VarUtils.h"
#include "loopreverb/Reverb.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <string_view>
#include <vector>

// Loop Reverb: adapts the clean-room reverb (loopreverb/, README.md there; docs/design/loop-reverb.md) to DAWg's
// node API. The reverb keeps its own copy of the node API (loopreverb/dawg_sdk/), so this node owns one and hands
// it the parameters, the audio and the transport each block.

namespace dawg
{

namespace
{
[[nodiscard]] constexpr ParamKind toDawg (reverb::ParamKind kind) noexcept
{
    switch (kind)
    {
        case reverb::ParamKind::continuous:
            return ParamKind::continuous;
        case reverb::ParamKind::integer:
            return ParamKind::integer;
        case reverb::ParamKind::choice:
            return ParamKind::choice;
        case reverb::ParamKind::toggle:
            return ParamKind::toggle;
    }

    return ParamKind::continuous;
}

[[nodiscard]] constexpr ModulationPolarity toDawg (reverb::ModulationPolarity polarity) noexcept
{
    switch (polarity)
    {
        case reverb::ModulationPolarity::bipolar:
            return ModulationPolarity::bipolar;
        case reverb::ModulationPolarity::positive:
            return ModulationPolarity::positive;
        case reverb::ModulationPolarity::negative:
            return ModulationPolarity::negative;
    }

    return ModulationPolarity::bipolar;
}

// The reverb's parameters, field by field, as DAWg's.
constexpr auto reverbParams = []
{
    std::array<ParamInfo, reverb::params.size()> result {};

    for (size_t i = 0; i < result.size(); ++i)
    {
        const auto& from = reverb::params[i];
        result[i] = { from.id,           from.name,
                      from.minValue,     from.maxValue,
                      from.defaultValue, toDawg (from.kind),
                      from.unit,         from.midValue,
                      from.choices,      toDawg (from.modulationPolarity) };
    }

    return result;
}();

constexpr std::array<PortInfo, 1> stereoPort { { { PortType::audio, "Audio" } } };

// Mono in, stereo out: a mono source is read on both sides (docs/design/mono-ports.md, section 6).
constexpr std::array<PortInfo, 1> adaptivePort { { { PortType::audio, "Audio", adaptiveChannels } } };
constexpr auto adaptiveModPorts = withModulationInputs (adaptivePort);

static_assert (std::string_view (reverb::reverbDescriptor.type) == nodetype::loopReverb);

const NodeDescriptor reverbDescriptor { nodetype::loopReverb, reverb::reverbDescriptor.displayName,
                                        adaptiveModPorts,     stereoPort,
                                        reverbParams,         reverb::reverbDescriptor.userEditable,
                                        NodeCategory::effect };

class LoopReverbNode final : public Node
{
public:
    LoopReverbNode()
        : Node (reverbDescriptor)
    {
    }

    void configure (const GraphNode& node) override { m_reverb.setBypassed (node.bypassed); }

    void prepare (const ProcessSpec& spec) override
    {
        copyParams();
        m_sampleRate = spec.sampleRate;
        m_reverb.prepare ({ spec.sampleRate, spec.maxBlockSize });
    }

    void reset() noexcept override { m_reverb.clear(); }

    void process (const ProcessContext& context) noexcept override
    {
        // The engine has applied automation and modulation to this node's parameters.
        copyParams();

        reverb::Transport transport;

        if (context.transport != nullptr)
            transport = { context.transport->playing, context.transport->startTick, context.transport->endTick };

        const std::array<reverb::AudioInput, 1> inputs { context.audioInputs[0] };
        const std::array<reverb::AudioOutput, 1> outputs { context.audioOutputs[0] };
        m_reverb.process ({ context.numSamples, inputs, outputs, &transport });
    }

    [[nodiscard]] int latencySamples() const noexcept override { return m_reverb.latencySamples(); }

    // The reverb's measurements (SPEC.md 6: "arrivalsLeft", "arrivalsRight", "level"), as an object of arrays. The
    // arrivals come from this node's parameters, which the reverb only receives while it processes: a node that
    // doesn't reach the output still shows its controls' settings.
    [[nodiscard]] juce::var meters() const override
    {
        auto measured = m_reverb.meters();
        reverb::ParamValues settings {};

        for (size_t i = 0; i < settings.size(); ++i)
            settings[i] = params().get (i);

        auto times = reverb::arrivals (settings, m_sampleRate);
        measured["arrivalsLeft"] = std::move (times[0]);
        measured["arrivalsRight"] = std::move (times[1]);
        juce::var result (new juce::DynamicObject());
        auto* object = result.getDynamicObject();

        for (const auto& [key, values] : measured)
        {
            juce::Array<juce::var> array;

            for (const auto value : values)
                array.add (value);

            object->setProperty (juce::Identifier (key.c_str()), array);
        }

        return result;
    }

private:
    void copyParams() noexcept
    {
        for (size_t i = 0; i < reverbParams.size(); ++i)
            m_reverb.params().set (i, params().get (i));
    }

    reverb::ReverbNode m_reverb;
    double m_sampleRate = 48000.0;
};

// The corners of the reverb's shelves, which Reverb.cpp keeps to itself: Thin's and Damp's on the input, and Thin's,
// Damp's and the darkening's in the loop. tests/LoopReverbTests.cpp holds what they give here against the reverb's output.
constexpr double thinInputHz = 350.0;
constexpr double dampInputHz = 3000.0;
constexpr double thinLoopHz = 200.0;
constexpr double dampLoopHz = 4000.0;
constexpr double darkeningHz = 6500.0;

// Where the panel's points for Thin lows and Damp highs stand.
constexpr std::array<double, 2> pointHz { 45.0, 13000.0 };
// A table over a parameter's range is at 0, 10, ... 100 %.
constexpr size_t tableSteps = 11;
// The quietest early reflection the panel draws, in dB below the loudest.
constexpr double quietestReflectionDb = -30.0;

[[nodiscard]] double toDb (double gain) noexcept
{
    return 20.0 * std::log10 (std::max (gain, 1.0e-9));
}

// A frequency over a filter's corner, as the bilinear transform bends both.
[[nodiscard]] double overCorner (double hz, double cornerHz, double sampleRate) noexcept
{
    const auto bent = [sampleRate] (double f)
    { return std::tan (std::numbers::pi * std::min (f, 0.49 * sampleRate) / sampleRate); };
    return bent (hz) / bent (cornerHz);
}

// The reverb's shelves are 1 + (g - 1) L and g + (1 - g) L, L a lowpass.
[[nodiscard]] double lowShelf (double gain, std::complex<double> lowpass) noexcept
{
    return std::abs (1.0 + (gain - 1.0) * lowpass);
}

[[nodiscard]] double highShelf (double gain, std::complex<double> lowpass) noexcept
{
    return std::abs (gain + (1.0 - gain) * lowpass);
}

[[nodiscard]] std::complex<double> firstOrder (double x) noexcept
{
    return 1.0 / std::complex<double> (1.0, x);
}

// What Thin and Damp leave of a frequency as the reverb starts, in dB: two shelves each on its input.
[[nodiscard]] double startDb (const reverb::Targets& targets, double hz, double sampleRate) noexcept
{
    const auto thin =
        lowShelf (static_cast<double> (targets.tone[0]), firstOrder (overCorner (hz, thinInputHz, sampleRate)));
    const auto damp =
        highShelf (static_cast<double> (targets.tone[1]), firstOrder (overCorner (hz, dampInputHz, sampleRate)));
    return 2.0 * (toDb (thin) + toDb (damp));
}

// How fast the tail falls at a frequency, in dB per second: what a pass through each line takes off, over its time.
[[nodiscard]] double decayRate (const reverb::Targets& targets, double hz, double sampleRate) noexcept
{
    const auto low = firstOrder (overCorner (hz, thinLoopHz, sampleRate));
    const auto high = firstOrder (overCorner (hz, dampLoopHz, sampleRate));
    const auto x = overCorner (hz, darkeningHz, sampleRate);
    const auto dark = 1.0 / std::complex<double> (1.0 - x * x, std::numbers::sqrt2 * x);
    const auto& gains = targets.gains;
    double loss = 0.0;
    double samples = 0.0;

    for (size_t i = 0; i < reverb::numLines; ++i)
    {
        loss -= toDb (static_cast<double> (gains.line[i])) + toDb (static_cast<double> (gains.loopAllpass[i]))
                + toDb (lowShelf (static_cast<double> (gains.lineLow[i]), low))
                + toDb (highShelf (static_cast<double> (gains.lineHigh[i]), high))
                + toDb (highShelf (static_cast<double> (gains.lineAir[i]), dark));
        samples += static_cast<double> (targets.delays.line[i]) + static_cast<double> (targets.delays.loopAllpass[i]);
    }

    return loss * sampleRate / samples;
}

// The latest early reflection, in seconds.
[[nodiscard]] double lastReflection (const reverb::Targets& targets, double sampleRate) noexcept
{
    const auto& early = targets.early;
    const auto own = *std::max_element (early.delay.begin(), early.delay.end());
    const auto across = *std::max_element (early.crossDelay.begin(), early.crossDelay.end());
    return static_cast<double> (std::max (own, across)) / sampleRate;
}

[[nodiscard]] juce::Array<juce::var> rounded (const std::vector<double>& values, double scale)
{
    juce::Array<juce::var> result;
    result.ensureStorageAllocated (static_cast<int> (values.size()));

    for (const auto value : values)
        result.add (std::round (value * scale) / scale);

    return result;
}

// The early reflections that a sound in the middle gives one side: { ms: after the pre-delay, db: below the loudest }.
[[nodiscard]] juce::var reflections (const reverb::Targets::Early& early, size_t side, double loudest,
                                     double sampleRate)
{
    std::vector<double> times;
    std::vector<double> levels;
    const auto add = [&] (float delay, float gain)
    {
        const auto level = toDb (std::abs (static_cast<double> (gain)) / loudest);

        if (level < quietestReflectionDb)
            return;

        times.push_back (1000.0 * static_cast<double> (delay) / sampleRate);
        levels.push_back (level);
    };

    // The shared pattern, this side's own, and what the other side's sends across.
    for (size_t k = 0; k < reverb::tapsPerPattern; ++k)
    {
        const auto own = (side + 1) * reverb::tapsPerPattern + k;
        const auto other = (2 - side) * reverb::tapsPerPattern + k;
        add (early.delay[k], early.gain[k]);
        add (early.delay[own], early.gain[own]);
        add (early.crossDelay[other], early.cross[other]);
    }

    return makeObject ({ { "ms", rounded (times, 100.0) }, { "db", rounded (levels, 10.0) } });
}
} // namespace

juce::var loopReverbResponse (const std::map<juce::String, double>& params, double sampleRate)
{
    reverb::ParamValues values {};

    for (size_t i = 0; i < values.size(); ++i)
    {
        const auto& info = reverbParams[i];
        const auto given = params.find (info.id);
        values[i] = given == params.end()
                        ? info.defaultValue
                        : std::clamp (static_cast<float> (given->second), info.minValue, info.maxValue);
    }

    const auto pattern = reverb::makePattern (static_cast<int> (std::lround (values[reverb::param::seed])));
    const auto targets = reverb::computeTargets (values, pattern, sampleRate);

    // What a value gives over the whole range of one parameter, with the others as they are.
    const auto table = [&] (size_t param, auto&& measure, double scale)
    {
        std::vector<double> result;
        result.reserve (tableSteps);

        for (size_t i = 0; i < tableSteps; ++i)
        {
            auto changed = values;
            changed[param] = 10.0f * static_cast<float> (i);
            result.push_back (measure (reverb::computeTargets (changed, pattern, sampleRate)));
        }

        return rounded (result, scale);
    };
    const auto startAt = [sampleRate] (double hz)
    { return [hz, sampleRate] (const reverb::Targets& t) { return startDb (t, hz, sampleRate); }; };

    // The tone as the reverb starts, and when the middle has fallen 30 dB below that: halfway to the 60 dB of a decay time.
    const auto middle = decayRate (targets, 1000.0, sampleRate);
    std::vector<double> frequencies (static_cast<size_t> (responsePoints) / 2);
    std::vector<double> start (frequencies.size());
    std::vector<double> halfway (frequencies.size());

    for (size_t i = 0; i < frequencies.size(); ++i)
    {
        const auto hz =
            20.0 * std::pow (1000.0, static_cast<double> (i) / static_cast<double> (frequencies.size() - 1));
        frequencies[i] = hz;
        start[i] = startDb (targets, hz, sampleRate);
        halfway[i] = start[i] - 30.0 * (decayRate (targets, hz, sampleRate) / middle - 1.0);
    }

    float loudest = 0.0f;

    for (const auto* gains : { &targets.early.gain, &targets.early.cross })
        for (const auto gain : *gains)
            loudest = std::max (loudest, std::abs (gain));

    double pass = 0.0;

    for (size_t i = 0; i < reverb::numLines; ++i)
        pass += static_cast<double> (targets.delays.line[i]) + static_cast<double> (targets.delays.loopAllpass[i]);

    juce::Array<juce::var> early;

    for (size_t side = 0; side < 2; ++side)
        early.add (reflections (targets.early, side, static_cast<double> (loudest), sampleRate));

    const auto sizeEnd = [sampleRate] (const reverb::Targets& t) { return lastReflection (t, sampleRate); };
    const auto decayTime = [sampleRate] (const reverb::Targets& t) { return 60.0 / decayRate (t, 1000.0, sampleRate); };
    const auto picture = makeObject ({ { "early", early },
                                       { "halfway", rounded (halfway, 100.0) },
                                       { "pass", pass / static_cast<double> (reverb::numLines) / sampleRate },
                                       { "pointHz", rounded ({ pointHz.begin(), pointHz.end() }, 1.0) },
                                       { "sizeEnds", table (reverb::param::size, sizeEnd, 1.0e6) },
                                       { "feedbackDecays", table (reverb::param::feedback, decayTime, 1.0e4) },
                                       { "thinLevels", table (reverb::param::thin, startAt (pointHz[0]), 100.0) },
                                       { "dampLevels", table (reverb::param::damp, startAt (pointHz[1]), 100.0) } });
    return makeObject (
        { { "x", rounded (frequencies, 100.0) }, { "y", rounded (start, 100.0) }, { "reverb", picture } });
}

void registerLoopReverb (NodeRegistry& registry)
{
    registry.add (reverbDescriptor, [] { return std::make_unique<LoopReverbNode>(); });
}

} // namespace dawg
