#include "../engine/src/loopreverb/Reverb.h"
#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <complex>
#include <map>
#include <random>
#include <string_view>

using namespace dawg;
using namespace dawg::test;

// The Loop Reverb's adapter (engine/src/LoopReverb.cpp): DAWg's node must be exactly the clean-room reverb
// (engine/src/loopreverb/). The reverb's own behaviour is tested by its clean-room tests (tests/loopreverb/).

namespace
{
using Settings = std::map<juce::String, float>;

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

[[nodiscard]] Stereo noise (size_t length)
{
    std::mt19937 random (20261027); // NOLINT(bugprone-random-generator-seed): the same noise in every run
    std::uniform_real_distribution<float> uniform (-0.5f, 0.5f);
    Stereo result { std::vector<float> (length), std::vector<float> (length) };

    for (size_t i = 0; i < length; ++i)
    {
        result.left[i] = uniform (random);
        result.right[i] = i < length / 2 ? uniform (random) : 0.0f;
    }

    return result;
}

[[nodiscard]] std::unique_ptr<Node> makeReverb (const Settings& settings)
{
    auto node = NodeRegistry::builtin().create (nodetype::loopReverb);
    REQUIRE (node != nullptr);

    for (const auto& [id, value] : settings)
        node->params().set (static_cast<size_t> (node->descriptor().indexOfParam (id)), value);

    return node;
}

// Block sizes that vary, as the engine's may.
constexpr std::array<int, 5> blockSizes { 512, 100, 1, 37, 256 };

// Runs DAWg's node over the input, in blocks of varying size.
[[nodiscard]] Stereo run (Node& node, const Stereo& input)
{
    Stereo output { std::vector<float> (input.left.size()), std::vector<float> (input.left.size()) };
    Transport transport;
    size_t block = 0;

    for (size_t offset = 0; offset < input.left.size(); ++block)
    {
        const auto n =
            std::min (static_cast<size_t> (blockSizes[block % blockSizes.size()]), input.left.size() - offset);
        const std::array<AudioInput, 1> ins { { { input.left.data() + offset, input.right.data() + offset } } };
        const std::array<AudioOutput, 1> outs { { { output.left.data() + offset, output.right.data() + offset } } };
        ProcessContext context;
        context.numSamples = static_cast<int> (n);
        context.audioInputs = ins;
        context.audioOutputs = outs;
        context.transport = &transport;
        node.process (context);
        offset += n;
    }

    return output;
}

// Runs the clean-room reverb itself over the input, in the same blocks.
[[nodiscard]] Stereo run (reverb::ReverbNode& node, const Stereo& input)
{
    Stereo output { std::vector<float> (input.left.size()), std::vector<float> (input.left.size()) };
    reverb::Transport transport;
    size_t block = 0;

    for (size_t offset = 0; offset < input.left.size(); ++block)
    {
        const auto n =
            std::min (static_cast<size_t> (blockSizes[block % blockSizes.size()]), input.left.size() - offset);
        const std::array<reverb::AudioInput, 1> ins { { { input.left.data() + offset, input.right.data() + offset } } };
        const std::array<reverb::AudioOutput, 1> outs { { { output.left.data() + offset,
                                                            output.right.data() + offset } } };
        node.process ({ static_cast<int> (n), ins, outs, &transport });
        offset += n;
    }

    return output;
}
} // namespace

TEST_CASE ("the Loop Reverb is a built-in effect with the clean-room reverb's controls", "[reverb]")
{
    const auto* descriptor = NodeRegistry::builtin().find (nodetype::loopReverb);
    REQUIRE (descriptor != nullptr);
    CHECK (std::string_view (descriptor->displayName) == "Loop Reverb");
    CHECK (descriptor->category == NodeCategory::effect);
    CHECK (descriptor->userEditable);

    // One stereo input, DAWg's modulation inputs, one stereo output.
    REQUIRE (descriptor->inputs.size() == 1 + maxModulationInputs);
    CHECK (descriptor->inputs[0].type == PortType::audio);
    CHECK (descriptor->inputs[1].type == PortType::modulation);
    REQUIRE (descriptor->outputs.size() == 1);
    CHECK (descriptor->outputs[0].type == PortType::audio);

    REQUIRE (descriptor->params.size() == reverb::params.size());

    for (size_t i = 0; i < reverb::params.size(); ++i)
    {
        const auto& ours = descriptor->params[i];
        const auto& theirs = reverb::params[i];
        INFO (theirs.id);
        CHECK (std::string_view (ours.id) == theirs.id);
        CHECK (std::string_view (ours.name) == theirs.name);
        CHECK (std::string_view (ours.unit) == theirs.unit);
        CHECK (ours.minValue == theirs.minValue);
        CHECK (ours.maxValue == theirs.maxValue);
        CHECK (ours.defaultValue == theirs.defaultValue);
        CHECK (static_cast<int> (ours.kind) == static_cast<int> (theirs.kind));
    }

    for (const auto* id : { "feedback", "diffusion", "size", "predelay", "earlyTiming", "width", "damp", "thin",
                            "modulation", "mute", "mix", "seed" })
        CHECK (descriptor->indexOfParam (id) >= 0);
}

TEST_CASE ("the Loop Reverb renders exactly what the clean-room reverb renders", "[reverb]")
{
    const auto input = noise (static_cast<size_t> (sampleRate)); // the right input stops halfway
    const std::vector<Settings> settings {
        {},
        { { "feedback", 90.0f },
          { "size", 80.0f },
          { "diffusion", 100.0f },
          { "predelay", 40.0f },
          { "earlyTiming", 75.0f },
          { "width", 60.0f },
          { "damp", 30.0f },
          { "thin", 40.0f },
          { "mix", 60.0f },
          { "seed", 7.0f } },
        // Width beyond the natural widest and the chorus on (SPEC 1.6).
        { { "feedback", 80.0f }, { "width", 95.0f }, { "modulation", 100.0f }, { "mix", 100.0f } },
    };

    for (const auto& setting : settings)
    {
        auto node = makeReverb (setting);
        node->prepare (spec);

        reverb::ReverbNode reference;

        for (const auto& [id, value] : setting)
            reference.params().set (reverb::paramIndex (id.toStdString()), value);

        reference.prepare ({ sampleRate, blockSize });

        const auto ours = run (*node, input);
        const auto theirs = run (reference, input);
        CHECK (ours.left == theirs.left);
        CHECK (ours.right == theirs.right);
    }
}

TEST_CASE ("the Loop Reverb follows parameter changes between blocks", "[reverb]")
{
    const auto input = noise (static_cast<size_t> (sampleRate / 2));
    auto node = makeReverb ({});
    node->prepare (spec);
    reverb::ReverbNode reference;
    reference.prepare ({ sampleRate, blockSize });

    // The engine writes automation and modulation into the node's parameters before each block.
    const auto first = Stereo { { input.left.begin(), input.left.begin() + 6000 },
                                { input.right.begin(), input.right.begin() + 6000 } };
    const auto second =
        Stereo { { input.left.begin() + 6000, input.left.end() }, { input.right.begin() + 6000, input.right.end() } };
    CHECK (run (*node, first).left == run (reference, first).left);

    node->params().set (static_cast<size_t> (node->descriptor().indexOfParam ("size")), 90.0f);
    node->params().set (static_cast<size_t> (node->descriptor().indexOfParam ("mix")), 80.0f);
    reference.params().set (reverb::param::size, 90.0f);
    reference.params().set (reverb::param::mix, 80.0f);
    CHECK (run (*node, second).left == run (reference, second).left);
}

TEST_CASE ("the Loop Reverb's bypass passes the input through", "[reverb]")
{
    const auto input = noise (4096);
    auto node = makeReverb ({ { "mix", 100.0f } });
    node->prepare (spec);

    GraphNode model;
    model.type = nodetype::loopReverb;
    model.bypassed = true;
    node->configure (model);
    const auto bypassed = run (*node, input);
    CHECK (bypassed.left == input.left);
    CHECK (bypassed.right == input.right);

    model.bypassed = false;
    node->configure (model);
    CHECK (run (*node, input).left != input.left);
}

TEST_CASE ("the Loop Reverb's meters are arrays of numbers for the panel", "[reverb]")
{
    auto node = makeReverb ({ { "predelay", 20.0f } });
    node->prepare (spec);
    std::ignore = run (*node, noise (4096));

    const auto meters = node->meters();
    REQUIRE (meters.isObject());

    for (const auto* key : { "arrivalsLeft", "arrivalsRight" })
    {
        INFO (key);
        const auto* arrivals = meters[key].getArray();
        REQUIRE (arrivals != nullptr);
        REQUIRE (! arrivals->isEmpty());
        CHECK (arrivals->size() <= 32);
        CHECK (static_cast<double> (arrivals->getFirst()) >= 20.0); // after the pre-delay, in ms

        for (int i = 1; i < arrivals->size(); ++i)
            CHECK (static_cast<double> ((*arrivals)[i - 1]) <= static_cast<double> ((*arrivals)[i]));
    }

    const auto* level = meters["level"].getArray();
    REQUIRE (level != nullptr);
    REQUIRE (level->size() == 2);
    CHECK (static_cast<double> ((*level)[0]) > 0.0);
}

TEST_CASE ("the Loop Reverb's arrivals follow its controls without processing", "[reverb]")
{
    // A node that doesn't reach the output is never processed, yet its panel shows its settings.
    auto node = makeReverb ({});
    node->prepare (spec);
    node->params().set (static_cast<size_t> (node->descriptor().indexOfParam ("predelay")), 80.0f);

    reverb::ParamValues expected {};

    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = node->params().get (i);

    const auto times = reverb::arrivals (expected, sampleRate);
    const auto meters = node->meters();

    for (const auto& [key, side] : { std::pair { "arrivalsLeft", 0 }, std::pair { "arrivalsRight", 1 } })
    {
        INFO (key);
        const auto* arrivals = meters[key].getArray();
        REQUIRE (arrivals != nullptr);
        REQUIRE (static_cast<size_t> (arrivals->size()) == times[static_cast<size_t> (side)].size());
        CHECK (static_cast<double> (arrivals->getFirst()) >= 80.0);
    }
}

TEST_CASE ("the Loop Reverb never allocates while processing", "[reverb][realtime]")
{
    if constexpr (! allocationGuardEnabled)
        SKIP ("Allocation guard is compiled out in this configuration");

    const auto input = noise (static_cast<size_t> (sampleRate / 4));
    auto node = makeReverb ({ { "mix", 50.0f } });
    node->prepare (spec);
    Stereo output { std::vector<float> (input.left.size()), std::vector<float> (input.left.size()) };
    Transport transport;
    const auto before = allocationViolationCount();

    for (size_t offset = 0; offset + blockSize <= input.left.size(); offset += blockSize)
    {
        const std::array<AudioInput, 1> ins { { { input.left.data() + offset, input.right.data() + offset } } };
        const std::array<AudioOutput, 1> outs { { { output.left.data() + offset, output.right.data() + offset } } };
        ProcessContext context;
        context.numSamples = blockSize;
        context.audioInputs = ins;
        context.audioOutputs = outs;
        context.transport = &transport;

        // Every control moves, as automation would.
        node->params().set (0, static_cast<float> (offset % 100));
        const auto block = offset / blockSize;
        node->params().set (static_cast<size_t> (node->descriptor().indexOfParam ("seed")),
                            static_cast<float> (1 + block));

        const ScopedNoAllocation guard;
        node->process (context);
    }

    CHECK (allocationViolationCount() == before);
}

TEST_CASE ("a track can hold the Loop Reverb", "[reverb][commands]")
{
    auto project = apply ({}, "addTrack", {});
    const auto trackId = project.tracks[0]->id;
    project = apply (project, "addNode", { { "trackId", trackId }, { "type", nodetype::loopReverb } });

    const auto& nodes = project.tracks[0]->graph.nodes;
    const auto reverbNode =
        std::ranges::find_if (nodes, [] (const GraphNode& node) { return node.type == nodetype::loopReverb; });
    REQUIRE (reverbNode != nodes.end());
}

namespace
{
// One seed's texture alone strays from what the controls set: what is measured is the mean over a few.
constexpr std::array<float, 3> measuredSeeds { 17.0f, 51.0f, 102.0f };

// The reverb alone after an impulse on both sides, without the pre-delay.
[[nodiscard]] Stereo impulseResponse (Settings settings, float seed, double seconds)
{
    settings["mix"] = 100.0f;
    settings["predelay"] = 0.0f;
    settings["seed"] = seed;
    auto node = makeReverb (settings);
    node->prepare (spec);
    const auto length = static_cast<size_t> (seconds * sampleRate);
    Stereo impulse { std::vector<float> (length, 0.0f), std::vector<float> (length, 0.0f) };
    impulse.left[0] = 1.0f;
    impulse.right[0] = 1.0f;
    return run (*node, impulse);
}

// The energy around a frequency, sample by sample: two bandpass filters (RBJ, Q 1.4) over both sides.
[[nodiscard]] std::vector<double> bandEnergy (const Stereo& sound, double hz)
{
    const auto w = 2.0 * juce::MathConstants<double>::pi * hz / sampleRate;
    const auto alpha = std::sin (w) / 2.8;
    const auto b = alpha / (1.0 + alpha);
    const auto a1 = -2.0 * std::cos (w) / (1.0 + alpha);
    const auto a2 = (1.0 - alpha) / (1.0 + alpha);
    std::vector<double> energy (sound.left.size(), 0.0);

    for (const auto* channel : { &sound.left, &sound.right })
    {
        std::vector<double> x (channel->begin(), channel->end());

        for (int pass = 0; pass < 2; ++pass)
        {
            double s1 = 0.0;
            double s2 = 0.0;

            for (auto& value : x)
            {
                const auto y = b * value + s1;
                s1 = s2 - a1 * y;
                s2 = -b * value - a2 * y;
                value = y;
            }
        }

        for (size_t i = 0; i < x.size(); ++i)
            energy[i] += x[i] * x[i];
    }

    return energy;
}

// The time a band takes to fall by 60 dB, from the 30 dB after its first 5 (ISO 3382's T30).
[[nodiscard]] double decaySeconds (const std::vector<double>& energy)
{
    std::vector<double> left (energy.size());
    double sum = 0.0;

    for (size_t i = energy.size(); i-- > 0;)
    {
        sum += energy[i];
        left[i] = sum;
    }

    const auto below = [&] (double db)
    {
        const auto level = left.front() * std::pow (10.0, db / 10.0);
        const auto found = std::find_if (left.begin(), left.end(), [level] (double v) { return v < level; });
        return static_cast<double> (found - left.begin()) / sampleRate;
    };
    return 2.0 * (below (-35.0) - below (-5.0));
}

// The level of a third of an octave around a frequency, in dB, between two times. It is a spectrum and not a filter's
// output: where the tone falls steeply, a filter's skirt would let the louder neighbours in.
[[nodiscard]] double thirdOctaveDb (const Stereo& sound, double hz, double from, double to, bool faded)
{
    constexpr int lines = 24;
    const auto first = static_cast<size_t> (from * sampleRate);
    const auto count = static_cast<size_t> ((to - from) * sampleRate);
    double power = 0.0;

    for (int line = 0; line < lines; ++line)
    {
        const auto step = -2.0 * juce::MathConstants<double>::pi * hz
                          * std::pow (2.0, (static_cast<double> (line) / (lines - 1) - 0.5) / 3.0) / sampleRate;

        for (const auto* channel : { &sound.left, &sound.right })
        {
            std::complex<double> sum;
            const auto turn = std::polar (1.0, step);
            std::complex<double> phase (1.0, 0.0);

            for (size_t i = 0; i < count; ++i)
            {
                const auto window = faded
                                        ? 0.5
                                              - 0.5
                                                    * std::cos (2.0 * juce::MathConstants<double>::pi
                                                                * static_cast<double> (i) / static_cast<double> (count))
                                        : 1.0;
                sum += static_cast<double> ((*channel)[first + i]) * window * phase;
                phase *= turn;
            }

            power += std::norm (sum);
        }
    }

    return 10.0 * std::log10 (power + 1.0e-30);
}

[[nodiscard]] juce::var panelNumbers (const Settings& settings)
{
    std::map<juce::String, double> params;

    for (const auto& [id, value] : settings)
        params[id] = static_cast<double> (value);

    return effectResponse (nodetype::loopReverb, params, sampleRate);
}

// A table's value at a parameter's 0, 10, ... 100 %.
[[nodiscard]] double tableAt (const juce::var& numbers, const char* table, float percent)
{
    return static_cast<double> (numbers["reverb"][table][static_cast<int> (percent / 10.0f)]);
}

// A curve's value at a frequency (log-spaced from 20 Hz to 20 kHz).
[[nodiscard]] double curveAt (const juce::var& curve, double hz)
{
    const auto position = std::log (hz / 20.0) / std::log (1000.0) * (curve.size() - 1);
    const auto index = static_cast<int> (position);
    const auto low = static_cast<double> (curve[index]);
    return low + (static_cast<double> (curve[index + 1]) - low) * (position - index);
}
} // namespace

TEST_CASE ("the Loop Reverb's panel shows the decay time that it has", "[reverb]")
{
    const std::vector<Settings> settings {
        { { "feedback", 40.0f }, { "size", 50.0f } },
        { { "feedback", 0.0f }, { "size", 30.0f } },
        { { "feedback", 60.0f }, { "size", 100.0f }, { "thin", 0.0f } },
        { { "feedback", 50.0f }, { "size", 40.0f }, { "damp", 50.0f }, { "thin", 40.0f } },
    };

    for (const auto& setting : settings)
    {
        const auto shown = tableAt (panelNumbers (setting), "feedbackDecays", setting.at ("feedback"));
        double heard = 0.0;

        for (const auto seed : measuredSeeds)
            heard += decaySeconds (bandEnergy (impulseResponse (setting, seed, 1.2 * shown + 0.2), 1000.0))
                     / static_cast<double> (measuredSeeds.size());

        INFO ("feedback " << setting.at ("feedback") << ", size " << setting.at ("size") << ": shown " << shown
                          << " s, heard " << heard << " s");
        CHECK_THAT (heard, Catch::Matchers::WithinRel (shown, 0.08));
    }
}

TEST_CASE ("the Loop Reverb never rings for ever", "[reverb]")
{
    for (const auto size : { 0.0f, 50.0f, 100.0f })
    {
        const auto shown = tableAt (panelNumbers ({ { "size", size } }), "feedbackDecays", 100.0f);
        INFO ("size " << size << ": " << shown << " s");
        CHECK (shown > 5.0);
        CHECK (shown < 26.0); // where the panel's time line ends
    }
}

TEST_CASE ("the Loop Reverb's panel shows the tone that it has", "[reverb]")
{
    const std::vector<Settings> settings {
        { { "thin", 20.0f }, { "damp", 30.0f } },
        { { "thin", 50.0f }, { "damp", 0.0f } },
        { { "thin", 0.0f }, { "damp", 50.0f } },
    };
    const std::array<double, 7> bands { 125.0, 250.0, 1000.0, 4000.0, 8000.0, 12500.0, 16000.0 };

    for (const auto& setting : settings)
    {
        auto toned = setting;
        toned["feedback"] = 40.0f;
        auto flat = toned;
        flat["thin"] = 0.0f;
        flat["damp"] = 0.0f;
        const auto shown = panelNumbers (toned);
        const auto decay = tableAt (shown, "feedbackDecays", 40.0f);
        std::array<double, bands.size()> start {};
        std::array<double, bands.size()> halfway {};

        for (const auto seed : measuredSeeds)
        {
            const auto with = impulseResponse (toned, seed, decay);
            const auto without = impulseResponse (flat, seed, decay);

            for (size_t i = 0; i < bands.size(); ++i)
            {
                const auto reference = thirdOctaveDb (without, bands[i], 0.0, 0.06, false);
                start[i] += (thirdOctaveDb (with, bands[i], 0.0, 0.06, false) - reference)
                            / static_cast<double> (measuredSeeds.size());
                halfway[i] += (thirdOctaveDb (with, bands[i], 0.42 * decay, 0.58 * decay, true) - reference)
                              / static_cast<double> (measuredSeeds.size());
            }
        }

        for (size_t i = 0; i < bands.size(); ++i)
        {
            const auto shownStart = curveAt (shown["y"], bands[i]);
            const auto shownHalfway =
                curveAt (shown["reverb"]["halfway"], bands[i]) - curveAt (shown["reverb"]["halfway"], 1000.0);
            INFO ("thin " << setting.at ("thin") << ", damp " << setting.at ("damp") << ", " << bands[i]
                          << " Hz: start shown " << shownStart << " dB, heard " << start[i] << " dB; halfway shown "
                          << shownHalfway << " dB, heard " << halfway[i] - halfway[2] << " dB");
            CHECK_THAT (start[i], Catch::Matchers::WithinAbs (shownStart, 1.5));
            // The model holds within 3 dB down to about 20 dB. What is almost gone by then is off by more, up to 15 %.
            CHECK_THAT (halfway[i] - halfway[2],
                        Catch::Matchers::WithinAbs (shownHalfway, std::max (3.0, 0.15 * std::abs (shownHalfway))));
        }

        // The points on the curve stand on it.
        for (const auto& [table, param, index] :
             { std::tuple { "thinLevels", "thin", 0 }, std::tuple { "dampLevels", "damp", 1 } })
            CHECK_THAT (tableAt (shown, table, setting.at (param)),
                        Catch::Matchers::WithinAbs (
                            curveAt (shown["y"], static_cast<double> (shown["reverb"]["pointHz"][index])), 0.05));
    }
}

TEST_CASE ("the Loop Reverb's panel shows the early reflections that its meters report", "[reverb]")
{
    const Settings setting { { "predelay", 30.0f }, { "size", 70.0f }, { "earlyTiming", 65.0f }, { "seed", 7.0f } };
    auto node = makeReverb (setting);
    node->prepare (spec);
    const auto meters = node->meters();
    const auto numbers = panelNumbers (setting);
    const auto end = 1000.0 * tableAt (numbers, "sizeEnds", 70.0f);
    double latest = 0.0;

    for (const auto& [key, side] : { std::pair { "arrivalsLeft", 0 }, std::pair { "arrivalsRight", 1 } })
    {
        const auto& early = numbers["reverb"]["early"][side];
        const auto* times = early["ms"].getArray();
        REQUIRE (times != nullptr);
        REQUIRE (early["db"].size() == times->size());

        for (const auto& arrival : *meters[key].getArray())
        {
            const auto wanted = static_cast<double> (arrival) - 30.0;
            INFO (key << " " << wanted << " ms");
            CHECK (std::any_of (times->begin(), times->end(), [wanted] (const juce::var& time)
                                { return std::abs (static_cast<double> (time) - wanted) < 0.02; }));
        }

        for (const auto& time : *times)
            latest = std::max (latest, static_cast<double> (time));
    }

    // The last reflection is where the panel's Size stands.
    CHECK (latest <= end + 0.02);
    CHECK (latest > 0.8 * end);
}
