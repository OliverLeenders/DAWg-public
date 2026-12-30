#include "dawg/BuiltinNodes.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <span>

// Steps (docs/design/sound-nodes.md, ND17): a modulation source with up to sixteen steps, each with a value, a length and a
// glide, that starts with the note or runs with the song. On an oscillator's Position it is a wave sequence, on a pitch an
// arpeggio inside one voice, on a cutoff a rhythm.
//
// Its output is worked out from its place in the sequence alone: with nothing carried from one sample to the next but that
// place, it plays the same at any block size and from any point of the song. The jump into a step without a glide is a
// real one; what it modulates smooths it (modulation.md, M5).

namespace dawg
{

namespace
{
constexpr double triggerThreshold = 0.01;
constexpr float toggleThreshold = 0.5f;
constexpr double msPerSecond = 1000.0;
constexpr float percent = 100.0f;

constexpr size_t maxSteps = 16;
constexpr float defaultSteps = 8.0f;
constexpr float maxLength = 16.0f; // of a step, in units of the sequence's own step
constexpr float minStepMs = 1.0f;
constexpr float sixteenthNote = 7.0f; // "1/16" in lfoCycleChoices

constexpr std::array<const char*, 2> modeChoices { "Loop", "Once" };

enum StepsParam : size_t
{
    countParam,
    syncParam,
    timeParam,
    noteParam,
    retriggerParam,
    modeParam,
    valueParams, // the first of sixteen, as are the next two
};

constexpr size_t lengthParams = valueParams + maxSteps;
constexpr size_t glideParams = lengthParams + maxSteps;
constexpr size_t numParams = glideParams + maxSteps;

// What a new node plays, once through its eight steps and again in the other eight.
constexpr std::array<float, 8> defaultValues { 100.0f, 25.0f, 60.0f, 0.0f, 80.0f, 40.0f, 10.0f, 50.0f };

// The ids and names of a step's three parameters: "value1" and "Step 1", "length1" and "Step 1 length".
class StepText
{
public:
    constexpr StepText() = default;

    constexpr StepText (const char* before, size_t number, const char* after)
    {
        append (before);

        if (number >= 10)
            add (static_cast<char> ('0' + number / 10));

        add (static_cast<char> ('0' + number % 10));
        append (after);
    }

    [[nodiscard]] constexpr const char* text() const noexcept { return m_text.data(); }

private:
    constexpr void add (char character) { m_text[m_size++] = character; }

    constexpr void append (const char* text)
    {
        for (; *text != '\0'; ++text)
            add (*text);
    }

    std::array<char, 16> m_text {};
    size_t m_size = 0;
};

struct StepTexts
{
    StepText valueId, valueName, lengthId, lengthName, glideId, glideName;
};

constexpr auto stepTexts = []
{
    std::array<StepTexts, maxSteps> texts {};

    for (size_t i = 0; i < maxSteps; ++i)
        texts[i] = { { "value", i + 1, "" },        { "Step ", i + 1, "" }, { "length", i + 1, "" },
                     { "Step ", i + 1, " length" }, { "glide", i + 1, "" }, { "Step ", i + 1, " glide" } };

    return texts;
}();

// A step's length and glide are the sequence's own; its value and glide can be modulated, its length can't, as the steps
// after it would move with it. The length of the sequence's step can: as a note length in whole steps, three of them half
// or twice as long (docs/design/modern-bass.md, MB8).
constexpr auto stepsParams = []
{
    std::array<ParamInfo, numParams> params {};
    params[countParam] = { "steps", "Steps", 1.0f, static_cast<float> (maxSteps), defaultSteps, ParamKind::integer };
    params[countParam].modulatable = false;
    params[syncParam] = { "sync", "Tempo sync", 0.0f, 1.0f, 1.0f, ParamKind::toggle };
    params[timeParam] = { "rateMs", "Step time", minStepMs, 10000.0f, 125.0f, ParamKind::continuous, "ms", 250.0f };
    params[noteParam] = { "cycle",        "Step length",     0.0f, static_cast<float> (lfoCycleChoices.size() - 1),
                          sixteenthNote,  ParamKind::choice, "",   0.0f,
                          lfoCycleChoices };
    params[noteParam].ordered = true;
    params[retriggerParam] = { "retrigger", "Retrigger", 0.0f, 1.0f, 1.0f, ParamKind::toggle };
    params[modeParam] = { "mode", "Mode", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, modeChoices };

    for (size_t i = 0; i < maxSteps; ++i)
    {
        const auto& texts = stepTexts[i];
        params[valueParams + i] = { texts.valueId.text(),
                                    texts.valueName.text(),
                                    -percent,
                                    percent,
                                    defaultValues[i % defaultValues.size()],
                                    ParamKind::continuous,
                                    "%" };
        params[lengthParams + i] = { texts.lengthId.text(), texts.lengthName.text(), 1.0f, maxLength, 1.0f,
                                     ParamKind::integer };
        params[lengthParams + i].modulatable = false;
        params[glideParams + i] = {
            texts.glideId.text(), texts.glideName.text(), 0.0f, percent, 0.0f, ParamKind::continuous, "%"
        };
    }

    return params;
}();

constexpr auto inputs = withModulationInputs (modulationSourceInputs);

const NodeDescriptor stepsDescriptor { nodetype::steps,      "Steps", inputs, modulationOutput, stepsParams, true,
                                       NodeCategory::utility };

[[nodiscard]] bool triggerHigh (const AudioInput& input, int sample) noexcept
{
    return std::ranges::any_of (input, [sample] (const float* channel)
                                { return channel != nullptr && std::abs (channel[sample]) > triggerThreshold; });
}

// Whether a trigger rises over its threshold anywhere in a block.
[[nodiscard]] bool mayTrigger (const AudioInput& input, int numSamples) noexcept
{
    return std::ranges::any_of (input,
                                [numSamples] (const float* channel)
                                {
                                    if (channel == nullptr)
                                        return false;

                                    const auto range = juce::FloatVectorOperations::findMinAndMax (channel, numSamples);
                                    return range.getStart() < -triggerThreshold || range.getEnd() > triggerThreshold;
                                });
}

class StepsNode final : public Node
{
public:
    StepsNode()
        : Node (stepsDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        reset();
    }

    void reset() noexcept override
    {
        m_beats = 0.0;
        m_steps = 0.0;
        m_triggered = false;
    }

    // Only the song tells a sequence that runs with it where it is; one that a note started has to count on.
    [[nodiscard]] bool canPause() const noexcept override { return ! isOn (retriggerParam) && isOn (syncParam); }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];

        if (m_bypassed.load() || context.transport == nullptr)
        {
            for (size_t ch = 0; ch < 2; ++ch)
                std::fill_n (out[ch], context.numSamples, 0.0f);

            return;
        }

        const auto sync = isOn (syncParam);
        const auto retrigger = isOn (retriggerParam);
        const auto once = retrigger && params().get (modeParam) >= toggleThreshold;
        const auto& transport = *context.transport;
        const auto withSong = sync && ! retrigger && transport.playing;
        const auto startBeat = transport.startTick / static_cast<double> (ticksPerBeat);
        const auto beatsPerSample = beatsIn (transport, context.numSamples);

        const auto sequence = sequenceOf (context);
        const auto notes = follow (context, noteParam);
        const auto times = follow (context, timeParam);

        const auto* trigger = context.audioInputs.size() > 1 ? &context.audioInputs[1] : nullptr;
        const auto listens = trigger != nullptr && mayTrigger (*trigger, context.numSamples);
        m_triggered = m_triggered && listens;
        // While nothing but the time moves, the output is a row of straight lines, and runs from one corner to the next.
        const auto still = ! listens && ! sequence.modulated && notes.values == nullptr && times.values == nullptr;
        const auto events = context.eventsIn != nullptr ? context.eventsIn->events() : std::span<const NoteEvent>();
        size_t next = 0;
        size_t step = 0;

        for (int s = 0; s < context.numSamples;)
        {
            // A note start, not a tied one (voice-instrument-roadmap.md, A6), or a rising edge on the trigger input.
            auto starts = false;

            for (; next < events.size() && events[next].sampleOffset <= s; ++next)
                starts =
                    starts || (events[next].type == NoteEventType::noteOn && events[next].onset != NoteOnset::tied);

            const auto high = listens && triggerHigh (*trigger, s);
            starts = starts || (high && ! m_triggered);
            m_triggered = high;

            if (starts && retrigger)
            {
                m_beats = 0.0;
                m_steps = 0.0;
            }

            // A synced sequence's place comes from the beats since it began, so a new step length puts it where it would
            // have been with that length all along, on the beat.
            const auto stepBeats = beatsOf (notes.at (s));
            const auto freeSpeed =
                msPerSecond / (static_cast<double> (std::max (minStepMs, times.at (s))) * m_sampleRate);
            const auto speed = sync ? beatsPerSample / stepBeats : freeSpeed;
            const auto beats = withSong ? startBeat + beatsPerSample * s : m_beats;
            const auto line = sequence.lineAt (sync ? beats / stepBeats : m_steps, withSong, once, s, step);

            const auto end =
                next < events.size() ? std::min (events[next].sampleOffset, context.numSamples) : context.numSamples;
            const auto count = still ? samplesOn (line, speed, end - s) : 1;
            const auto slope = static_cast<float> (line.slope * speed);

            for (int i = 0; i < count; ++i)
            {
                const auto level = line.level + slope * static_cast<float> (i);
                out[0][s + i] = level;
                out[1][s + i] = level;
            }

            s += count;
            m_beats += beatsPerSample * count;
            m_steps += freeSpeed * count;
        }
    }

private:
    // A parameter's value at each sample of a block: as modulation moves it, or still.
    struct Followed
    {
        const float* values = nullptr;
        float still = 0.0f;

        [[nodiscard]] float at (int s) const noexcept { return values != nullptr ? values[s] : still; }
    };

    // A straight part of the output: its level here, its rise in a step's time, and how much of a step it lasts from here.
    struct Line
    {
        float level = 0.0f;
        double slope = 0.0;
        double left = 0.0;
    };

    // The sequence as it is in a block.
    struct Sequence
    {
        size_t count = 1;
        std::array<Followed, maxSteps> values;
        std::array<Followed, maxSteps> glides;
        std::array<double, maxSteps + 1> starts {}; // of each step, and the end of the last
        bool modulated = false;                     // whether any value or glide is

        [[nodiscard]] float valueOf (size_t step, int s) const noexcept
        {
            return std::clamp (values[step].at (s) / percent, -1.0f, 1.0f);
        }

        // The line the output is on at a place, in steps since the sequence began (or since the song did). `step` is where the
        // last sample was, where the search starts.
        [[nodiscard]] Line lineAt (double place, bool withSong, bool once, int s, size_t& step) const noexcept
        {
            const auto total = starts[count];
            const auto over = once && place >= total;
            const auto at = once ? std::min (place, total) : place - total * std::floor (place / total);

            if (at < starts[step] || at >= starts[step + 1])
            {
                step = 0;

                while (step + 1 < count && at >= starts[step + 1])
                    ++step;
            }

            const auto value = valueOf (step, s);
            const auto since = at - starts[step];
            const auto glide = static_cast<double> (std::clamp (glides[step].at (s) / percent, 0.0f, 1.0f))
                               * (starts[step + 1] - starts[step]);

            // The first step after a note has nothing before it to glide from.
            if (since >= glide || (! withSong && step == 0 && place < total))
                return { value, 0.0, over ? std::numeric_limits<double>::max() : starts[step + 1] - at };

            const auto before = valueOf (step == 0 ? count - 1 : step - 1, s);
            const auto slope = static_cast<double> (value - before) / glide;
            return { before + static_cast<float> (slope * since), slope, glide - since };
        }
    };

    // How many samples of `most` stay on a line, at least this one.
    [[nodiscard]] static int samplesOn (const Line& line, double speed, int most) noexcept
    {
        return line.left < speed * most ? std::max (1, static_cast<int> (std::ceil (line.left / speed))) : most;
    }

    [[nodiscard]] bool isOn (size_t param) const noexcept { return params().get (param) >= toggleThreshold; }

    [[nodiscard]] Followed follow (const ProcessContext& context, size_t param) const noexcept
    {
        return { context.modulatedValues (param), params().get (param) };
    }

    [[nodiscard]] Sequence sequenceOf (const ProcessContext& context) const noexcept
    {
        const auto whole = [this] (size_t param, float most)
        { return std::round (std::clamp (params().get (param), 1.0f, most)); };

        Sequence sequence;
        sequence.count = static_cast<size_t> (whole (countParam, static_cast<float> (maxSteps)));

        for (size_t i = 0; i < sequence.count; ++i)
        {
            sequence.values[i] = follow (context, valueParams + i);
            sequence.glides[i] = follow (context, glideParams + i);
            sequence.modulated =
                sequence.modulated || sequence.values[i].values != nullptr || sequence.glides[i].values != nullptr;
            sequence.starts[i + 1] = sequence.starts[i] + static_cast<double> (whole (lengthParams + i, maxLength));
        }

        return sequence;
    }

    [[nodiscard]] static double beatsOf (float note) noexcept
    {
        return lfoCycleBeats[std::min (static_cast<size_t> (std::max (0L, std::lround (note))),
                                       lfoCycleBeats.size() - 1)];
    }

    // The beats a sample lasts. While the song is stopped its position stands still, and a note played then takes the tempo
    // there.
    [[nodiscard]] static double beatsIn (const Transport& transport, int numSamples) noexcept
    {
        if (numSamples <= 0)
            return 0.0;

        const auto ticks = transport.playing ? (transport.endTick - transport.startTick) / numSamples
                                             : 1.0 / transport.timeMap.samplesPerTickAt (transport.startTick);
        return ticks / static_cast<double> (ticksPerBeat);
    }

    double m_sampleRate = 48000.0;
    double m_beats = 0.0; // since the sequence began, for a synced one
    double m_steps = 0.0; // and in steps, for a free one
    bool m_triggered = false;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerSteps (NodeRegistry& registry)
{
    registry.add (stepsDescriptor, [] { return std::make_unique<StepsNode>(); });
}

} // namespace dawg
