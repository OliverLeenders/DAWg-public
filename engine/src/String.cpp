#include "dawg/BuiltinNodes.h"
#include "dawg/FastMath.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/ParamRamp.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

// String (docs/design/sound-nodes.md, ND6): what goes in is the pluck or the hammer, what comes out is the string.
//
// A loop one period long: a delay line, a low-pass that takes a little of the overtones on every trip, all-passes that hold the
// low partials longer than the high ones, as stiff wire does, and a gain that sets how long it all rings. The node takes the
// delay of its own filters at the note off the line, so the string is in tune at any setting. Up to three strings, tuned a
// little apart, run side by side in one register.

namespace dawg
{

namespace
{
using Lanes = juce::dsp::SIMDRegister<float>;
constexpr size_t laneCount = Lanes::size();
static_assert (laneCount == 4);

constexpr size_t mostStrings = 3;
constexpr size_t mostAllPasses = 16;
constexpr int coefficientInterval = 16;
constexpr double pi = juce::MathConstants<double>::pi;
constexpr double twoPi = juce::MathConstants<double>::twoPi;

constexpr std::array<PortInfo, 1> audioIn { { { PortType::audio, "Audio", 1 } } };
constexpr auto inputs = withModulationInputs (audioIn);
constexpr std::array<PortInfo, 1> audioOut { { { PortType::audio, "Audio", 1 } } };

constexpr std::array<ParamInfo, 9> stringParams { {
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "decayMs", "Decay", 10.0f, 60000.0f, 4000.0f, ParamKind::continuous, "ms", 1263.5f },
    { "damping", "Damping", 0.0f, 100.0f, 30.0f, ParamKind::continuous, "%" },
    { "stiffness", "Stiffness", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "position", "Position", 0.0f, 50.0f, 15.0f, ParamKind::continuous, "%" },
    { "strings",
      "Strings",
      1.0f,
      static_cast<float> (mostStrings),
      1.0f,
      ParamKind::integer,
      "",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "detune", "Detune", 0.0f, 20.0f, 1.0f, ParamKind::continuous, "ct" },
    { "coupling", "Coupling", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
} };

enum StringParam : size_t
{
    pitchParam,
    fineParam,
    decayParam,
    dampingParam,
    stiffnessParam,
    positionParam,
    stringsParam,
    detuneParam,
    couplingParam,
};

const NodeDescriptor stringDescriptor { nodetype::string,    "String", inputs, audioOut, stringParams, true,
                                        NodeCategory::effect };

constexpr double lowestFrequency = 20.0;
constexpr double highestFrequency = 1.0 / 8.0; // of the sample rate: what is left of a shorter period is no string
constexpr double shortestDelay = 3.0;          // what the interpolation around it needs
constexpr double longestDecay = 60.0;          // seconds
constexpr double nepersTo60Db = 6.907755278982137;

// What a string is made of, apart from its pitch.
struct Settings
{
    float pitch = 0.0f;
    float fine = 0.0f;
    float decayMs = 0.0f;
    float damping = 0.0f;
    float stiffness = 0.0f;
    float position = 0.0f;
    float detune = 0.0f;
    float coupling = 0.0f;
    int strings = 1;

    [[nodiscard]] bool operator== (const Settings& other) const noexcept
    {
        return juce::exactlyEqual (pitch, other.pitch) && juce::exactlyEqual (fine, other.fine)
               && juce::exactlyEqual (decayMs, other.decayMs) && juce::exactlyEqual (damping, other.damping)
               && juce::exactlyEqual (stiffness, other.stiffness) && juce::exactlyEqual (position, other.position)
               && juce::exactlyEqual (detune, other.detune) && juce::exactlyEqual (coupling, other.coupling)
               && strings == other.strings;
    }
};

// The loop's filters for a note.
struct Loop
{
    double frequency = 0.0; // of the note
    double pole = 0.0;      // of the low-pass
    double gain = 0.0;
    double lostTogether = 0.0; // how much less of what all strings do alike comes back
    double allPass = 0.0;      // the coefficient of each all-pass: 0 to nearly -1
    size_t allPasses = 0;
};

[[nodiscard]] double frequencyOf (const Settings& settings, double sampleRate) noexcept
{
    const auto semitones =
        pitchSignalCentre + static_cast<double> (settings.pitch) + static_cast<double> (settings.fine) / 100.0;
    return std::clamp (440.0 * std::exp2 ((semitones - 69.0) / 12.0), lowestFrequency, highestFrequency * sampleRate);
}

// How stiff the wire is: partial n lies at n f sqrt (1 + B n²). At 50 % B is about that of a piano's string for the key, which
// is least around C3; at 100 % it is some twenty times as much, which is a bar and no string any more.
[[nodiscard]] double stiffnessOf (float percent, double frequency) noexcept
{
    constexpr double steepness = 5.889; // 20 times from the middle to the top
    const auto amount = std::clamp (static_cast<double> (percent) / 100.0, 0.0, 1.0);
    const auto key = 69.0 + 12.0 * std::log2 (frequency / 440.0);
    const auto piano = std::exp (-0.0847 * key - 5.82) + std::exp (0.0926 * key - 13.64);
    return piano * std::expm1 (steepness * amount) / std::expm1 (0.5 * steepness);
}

// Where partial n of a stiff string lies, as a multiple of its first.
[[nodiscard]] double ratioOf (double n, double stiffness) noexcept
{
    return n * std::sqrt ((1.0 + stiffness * n * n) / (1.0 + stiffness));
}

// The low-pass's lag and an all-pass's, in radians, at w radians a sample.
[[nodiscard]] double lowPassLag (double pole, double w) noexcept
{
    return std::atan2 (pole * std::sin (w), 1.0 - pole * std::cos (w));
}

[[nodiscard]] double allPassLag (double coefficient, double w) noexcept
{
    return w + 2.0 * std::atan2 (-coefficient * std::sin (w), 1.0 + coefficient * std::cos (w));
}

// How much more the overtones lose than the first partial does: a rate of loss that grows with the square of the frequency, as
// in wire and in air, whatever the note and the Decay. In nepers a second at 4 kHz: at 50 % they die in 0.3 s, at 100 % at once.
constexpr double lossFrequency = 4000.0;

[[nodiscard]] double lossOf (float damping) noexcept
{
    constexpr double most = 700.0;
    constexpr double steepness = 6.73;
    const auto amount = std::clamp (static_cast<double> (damping) / 100.0, 0.0, 1.0);
    return most * std::expm1 (steepness * amount) / std::expm1 (steepness);
}

// Notes below this one, a little under B3, get all the all-passes.
constexpr double lowNote = 240.0;

// The coefficient that puts one partial where the stiffness wants it. Among those that are heard most it lies three quarters of
// the way up, which leaves the others about as close as they get. A low note has so many that the ones that count, near its
// bottom, would be stretched too far: an octave below lowNote and further down it lies halfway up. `from` is a good guess, as
// the last one is.
[[nodiscard]] double allPassFor (const Loop& loop, double stiffness, double sampleRate, double from) noexcept
{
    constexpr double heardUpTo = 4000.0;
    constexpr double partialsHeard = 40.0;
    constexpr double most = 0.985;
    constexpr int steps = 8;
    const auto low = std::clamp (std::log2 (lowNote / loop.frequency), 0.0, 1.0);
    const auto n = std::max (2.0, std::lerp (0.75, 0.55, low) * std::min (partialsHeard, heardUpTo / loop.frequency));
    const auto ratio = ratioOf (n, stiffness);
    const auto w = twoPi * loop.frequency / sampleRate;
    const auto high = std::min (w * ratio, 0.95 * pi);
    const auto passes = static_cast<double> (loop.allPasses);
    const auto wanted = twoPi * (n - ratio) - (lowPassLag (loop.pole, high) - ratio * lowPassLag (loop.pole, w));

    // The line can't be shorter than nothing: a short string is only as stiff as there is room for.
    const auto room = std::max (1.0, (twoPi / w - shortestDelay - 1.0) / passes);
    const auto least = std::max (-most, -(room - 1.0) / (room + 1.0));
    auto a = std::clamp (from, least, 0.0);

    for (int i = 0; i < steps; ++i)
    {
        const auto slope = [a] (double at) { return -2.0 * std::sin (at) / (1.0 + 2.0 * a * std::cos (at) + a * a); };
        const auto error = passes * (allPassLag (a, high) - ratio * allPassLag (a, w)) - wanted;
        const auto next = std::clamp (a - error / (passes * (slope (high) - ratio * slope (w))), least, 0.0);

        if (std::abs (next - a) < 1.0e-6)
            return next;

        a = next;
    }

    return a;
}

[[nodiscard]] Loop loopFor (const Settings& settings, double sampleRate, size_t allPasses, double allPassGuess) noexcept
{
    Loop loop;
    loop.frequency = frequencyOf (settings, sampleRate);
    loop.allPasses = allPasses;
    const auto w = twoPi * loop.frequency / sampleRate;

    // |low-pass| is 1 / sqrt (1 + q (1 - cos w)), so its loss grows as the square of the frequency.
    const auto trip = 1.0 / loop.frequency;
    const auto high = std::min (twoPi * lossFrequency / sampleRate, 0.9 * pi);
    const auto q = std::expm1 (std::min (2.0 * lossOf (settings.damping) * trip, 30.0)) / (1.0 - std::cos (high));

    if (q > 1.0e-9)
    {
        const auto middle = 1.0 + 1.0 / q;
        loop.pole = 1.0 / (middle + std::sqrt (middle * middle - 1.0));
    }

    // The gain gives back what the low-pass takes from the note itself, so that it dies on time, as far as that leaves the
    // loop below 1 everywhere: with much Damping the highest notes die sooner than Decay says.
    constexpr double longestOfAll = 600.0; // seconds, for what lies below the note, where nothing is
    const auto seconds = std::clamp (static_cast<double> (settings.decayMs) / 1000.0, 0.01, longestDecay);
    loop.gain = std::min (std::exp (-nepersTo60Db * trip / seconds) * std::sqrt (1.0 + q * (1.0 - std::cos (w))),
                          std::exp (-nepersTo60Db * trip / longestOfAll));

    // Strings that move alike pull on the bridge together, and give it their energy sooner than those that move against each
    // other. So a note dies fast at first and then slowly, once its strings have drifted apart (Weinreich).
    if (settings.strings > 1)
    {
        constexpr double most = 8.0; // times as fast again
        const auto sooner = most * std::clamp (static_cast<double> (settings.coupling) / 100.0, 0.0, 1.0);
        loop.lostTogether = loop.gain * -std::expm1 (-nepersTo60Db * trip * sooner / seconds);
    }

    if (allPasses > 0 && settings.stiffness > 0.0f)
        loop.allPass = allPassFor (loop, stiffnessOf (settings.stiffness, loop.frequency), sampleRate, allPassGuess);

    return loop;
}

// As many all-passes as the period has room for, and the note has use for: a high one is as good with eight.
[[nodiscard]] size_t allPassesFor (const Settings& settings, double sampleRate) noexcept
{
    constexpr double shortPeriod = 32.0;

    if (settings.stiffness <= 0.0f)
        return 0;

    const auto frequency = frequencyOf (settings, sampleRate);

    if (sampleRate / frequency < shortPeriod)
        return mostAllPasses / 4;

    return frequency < lowNote ? mostAllPasses : mostAllPasses / 2;
}

// What is left for the delay line, in samples, of the period of a string at `frequency`.
[[nodiscard]] double delayFor (const Loop& loop, double frequency, double sampleRate, double longest) noexcept
{
    const auto w = twoPi * frequency / sampleRate;
    const auto lag = lowPassLag (loop.pole, w) + static_cast<double> (loop.allPasses) * allPassLag (loop.allPass, w);
    return std::clamp ((twoPi - lag) / w, shortestDelay, longest);
}

// How far string i of a note is from its pitch, in parts of Detune.
[[nodiscard]] double placeOf (size_t i, int strings) noexcept
{
    return static_cast<double> (i) - 0.5 * static_cast<double> (strings - 1);
}

// The six taps around a delay of k + fraction samples, from k - 2 to k + 3: interpolation that takes next to nothing from the
// partials, since the string goes through it on every trip.
[[nodiscard]] std::array<float, 6> weightsAt (float fraction) noexcept
{
    const auto a = fraction + 2.0f;
    const auto b = fraction + 1.0f;
    const auto c = fraction;
    const auto d = fraction - 1.0f;
    const auto e = fraction - 2.0f;
    const auto f = fraction - 3.0f;
    const auto ab = a * b;
    const auto cd = c * d;
    const auto ef = e * f;
    return { -b * cd * ef / 120.0f, a * cd * ef / 24.0f,  -ab * d * ef / 12.0f,
             ab * c * ef / 12.0f,   -ab * cd * f / 24.0f, ab * cd * e / 120.0f };
}

class StringNode final : public Node
{
public:
    StringNode()
        : Node (stringDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        constexpr size_t spare = 8;
        m_size = std::bit_ceil (static_cast<size_t> (std::ceil (spec.sampleRate / lowestFrequency)) + spare);
        m_line.assign (m_size * laneCount, 0.0f);
        m_struck.assign (m_size, 0.0f);

        for (auto* ramp : ramps())
            ramp->prepare (spec.sampleRate);

        m_ringing = false;
        reset();
    }

    void reset() noexcept override
    {
        for (auto* ramp : ramps())
            ramp->reset();

        silence();
    }

    void configure (const GraphNode& node) override { m_bypassed.store (node.bypassed); }

    void process (const ProcessContext& context) noexcept override
    {
        const juce::ScopedNoDenormals noDenormals;
        const auto* in = context.audioInputs[0][0];
        auto* out = context.audioOutputs[0][0];

        if (m_bypassed.load() || m_size == 0)
        {
            if (in != out)
                juce::FloatVectorOperations::copy (out, in, context.numSamples);

            return;
        }

        constexpr std::array<size_t, 8> indices { pitchParam,     fineParam,     decayParam,  dampingParam,
                                                  stiffnessParam, positionParam, detuneParam, couplingParam };
        const auto all = ramps();

        for (size_t i = 0; i < indices.size(); ++i)
            all[i]->begin (params().get (indices[i]), context.modulatedValues (indices[i]));

        for (int s = 0; s < context.numSamples;)
        {
            // It rests until something strikes it, and starts at that very sample, wherever a block began.
            if (! m_ringing)
            {
                auto silent = 0;

                while (s + silent < context.numSamples && ! (std::abs (in[s + silent]) > 0.0f))
                    ++silent;

                if (silent > 0)
                {
                    std::ignore = valuesAt (s, silent);
                    std::fill (out + s, out + s + silent, 0.0f);
                    s += silent;
                    continue;
                }

                m_untilUpdate = 0;
            }

            const auto starts = m_untilUpdate == 0;

            if (starts)
                m_untilUpdate = coefficientInterval;

            const auto count = std::min (m_untilUpdate, context.numSamples - s);
            const auto now = valuesAt (s, count);

            if (starts && ! update (now))
            {
                m_untilUpdate = 0;
                std::fill (out + s, out + s + count, 0.0f);
                s += count;
                continue;
            }

            m_untilUpdate -= count;
            ring (in + s, out + s, count);
            s += count;
        }
    }

private:
    [[nodiscard]] std::array<ParamRamp*, 8> ramps() noexcept
    {
        return { &m_pitch, &m_fine, &m_decay, &m_damping, &m_stiffness, &m_position, &m_detune, &m_coupling };
    }

    [[nodiscard]] Settings valuesAt (int sample, int count) noexcept
    {
        Settings now;
        now.pitch = m_pitch.advance (sample, count);
        now.fine = m_fine.advance (sample, count);
        now.decayMs = m_decay.advance (sample, count);
        now.damping = m_damping.advance (sample, count);
        now.stiffness = m_stiffness.advance (sample, count);
        now.position = m_position.advance (sample, count);
        now.detune = m_detune.advance (sample, count);
        now.coupling = m_coupling.advance (sample, count);
        now.strings = juce::jlimit (1, static_cast<int> (mostStrings), juce::roundToInt (params().get (stringsParam)));
        return now;
    }

    void silence() noexcept
    {
        if (m_ringing)
        {
            std::fill (m_line.begin(), m_line.end(), 0.0f);
            std::fill (m_struck.begin(), m_struck.end(), 0.0f);
        }

        m_ringing = false;
        m_lowPassed = Lanes::expand (0.0f);
        m_held.fill (Lanes::expand (0.0f));
        m_untilUpdate = 0;
        m_quiet = 0;
        m_peak = 0.0f;
    }

    // Every 16 samples: works out where the loop has to be 16 samples on, if anything moved. False if the string has died away.
    [[nodiscard]] bool update (const Settings& now) noexcept
    {
        constexpr float inaudible = 1.0e-7f;

        // Silent for longer than a trip through the loop: nothing is left in it either.
        m_quiet = m_ringing && m_peak < inaudible ? m_quiet + coefficientInterval : 0;
        m_peak = 0.0f;

        if (m_quiet > static_cast<int> (m_size))
        {
            silence();
            return false;
        }

        const auto fresh = ! m_ringing;
        m_ringing = true;

        if (! fresh && now == m_settings)
        {
            settle();
            return true;
        }

        if (fresh)
        {
            m_loop.allPasses = allPassesFor (now, m_sampleRate);
        }
        else if (m_loop.allPasses == 0 && now.stiffness > 0.0f)
        {
            engageAllPasses (allPassesFor (now, m_sampleRate));
        }

        if (now.strings > m_settings.strings && ! fresh)
            clearStrings (static_cast<size_t> (m_settings.strings));

        m_settings = now;
        constexpr double usualGuess = -0.5;
        m_loop = loopFor (now, m_sampleRate, m_loop.allPasses, fresh ? usualGuess : m_loop.allPass);
        m_pole = static_cast<float> (m_loop.pole);
        m_gain = static_cast<float> (m_loop.gain);
        m_lostTogether = static_cast<float> (m_loop.lostTogether);
        const auto longest = static_cast<double> (m_size - 4);

        for (size_t i = 0; i < static_cast<size_t> (now.strings); ++i)
        {
            const auto cents = placeOf (i, now.strings) * static_cast<double> (now.detune);
            const auto frequency = m_loop.frequency * std::exp2 (cents / 1200.0);
            m_delays[i].moveTo (static_cast<float> (delayFor (m_loop, frequency, m_sampleRate, longest)), fresh);
        }

        // Struck at its very end a string wouldn't sound.
        constexpr double nearestTheEnd = 0.005;
        const auto place = std::max (nearestTheEnd, static_cast<double> (now.position) / 100.0);
        m_strikeDelay.moveTo (static_cast<float> (std::max (1.0, place * m_sampleRate / m_loop.frequency)), fresh);
        m_allPass.moveTo (static_cast<float> (m_loop.allPass), fresh);
        return true;
    }

    // Nothing moved: what moved before has arrived.
    void settle() noexcept
    {
        for (auto& delay : m_delays)
            delay.moveTo (delay.target, true);

        m_strikeDelay.moveTo (m_strikeDelay.target, true);
        m_allPass.moveTo (m_allPass.target, true);
    }

    // Stiffness was turned up while the string rings. An all-pass at 0 is a delay of one sample, so what the line would have
    // given next moves into them, and the line gets shorter by as many.
    void engageAllPasses (size_t count) noexcept
    {
        m_loop.allPasses = count;
        m_loop.allPass = 0.0;
        m_allPass.moveTo (0.0f, true);

        for (size_t k = 0; k < count; ++k)
        {
            alignas (16) std::array<float, laneCount> values {};

            for (size_t i = 0; i < static_cast<size_t> (m_settings.strings); ++i)
            {
                const auto back = std::lround (m_delays[i].target) - static_cast<long> (count - 1 - k);
                values[i] = tap (static_cast<size_t> (std::max (1L, back)), i);
            }

            m_held[k] = Lanes::fromRawArray (values.data());
        }

        for (auto& delay : m_delays)
            delay.moveTo (std::max (static_cast<float> (shortestDelay), delay.target - static_cast<float> (count)),
                          true);
    }

    void clearStrings (size_t from) noexcept
    {
        const auto clear = [from] (Lanes& lanes)
        {
            for (auto i = from; i < laneCount; ++i)
                lanes.set (i, 0.0f);
        };

        for (size_t at = 0; at < m_line.size(); at += laneCount)
            std::fill_n (m_line.data() + at + from, laneCount - from, 0.0f);

        for (auto& lanes : m_held)
            clear (lanes);

        clear (m_lowPassed);
    }

    [[nodiscard]] float tap (size_t back, size_t string) const noexcept
    {
        return m_line[((m_write + m_size - back) & (m_size - 1)) * laneCount + string];
    }

    // Up to 16 samples.
    void ring (const float* in, float* out, int count) noexcept
    {
        const auto strings = static_cast<size_t> (m_settings.strings);
        const auto mask = m_size - 1;
        const auto pole = Lanes::expand (m_pole);
        const auto rest = Lanes::expand (1.0f - m_pole);
        const auto gain = Lanes::expand (m_gain);
        const auto one = Lanes::expand (1.0f);
        const auto share = 1.0f / static_cast<float> (strings);
        const auto allPasses = m_loop.allPasses;

        // Only the strings there are: the other lanes hold nothing.
        const auto coupled = m_lostTogether > 0.0f;
        auto bridge = Lanes::expand (0.0f);

        for (size_t i = 0; i < strings; ++i)
            bridge.set (i, m_lostTogether * share);

        auto lowPassed = m_lowPassed;
        auto held = m_held;
        auto most = Lanes::expand (0.0f);
        std::array<size_t, mostStrings> whole {};
        std::array<std::array<float, 6>, mostStrings> weights {};
        auto moving = false;

        const auto place = [&] (size_t i)
        {
            const auto delay = m_delays[i].value;
            whole[i] = static_cast<size_t> (delay);
            weights[i] = weightsAt (delay - static_cast<float> (whole[i]));
        };

        for (size_t i = 0; i < strings; ++i)
        {
            place (i);
            moving = moving || m_delays[i].moves();
        }

        for (int s = 0; s < count; ++s)
        {
            if (moving)
                for (size_t i = 0; i < strings; ++i)
                {
                    m_delays[i].next();
                    place (i);
                }

            // The strike, less itself from the near end of the string: the partials with a still point there stay out.
            m_strikeDelay.next();
            m_struck[m_write] = in[s];
            const auto back = static_cast<size_t> (m_strikeDelay.value);
            const auto fraction = m_strikeDelay.value - static_cast<float> (back);
            const auto before = m_struck[(m_write + m_size - back) & mask];
            const auto after = m_struck[(m_write + m_size - back - 1) & mask];
            const auto strike = in[s] - (before + (after - before) * fraction);

            alignas (16) std::array<float, laneCount> read {};

            for (size_t i = 0; i < strings; ++i)
            {
                const auto& w = weights[i];
                const auto k = whole[i];
                read[i] = w[0] * tap (k - 2, i) + w[1] * tap (k - 1, i) + w[2] * tap (k, i) + w[3] * tap (k + 1, i)
                          + w[4] * tap (k + 2, i) + w[5] * tap (k + 3, i);
            }

            lowPassed = Lanes::fromRawArray (read.data()) * rest + lowPassed * pole;
            auto y = lowPassed;

            if (allPasses > 0)
            {
                m_allPass.next();
                const auto a = Lanes::expand (m_allPass.value);

                for (size_t k = 0; k < allPasses; ++k)
                {
                    const auto passed = held[k] + a * y;
                    held[k] = y - a * passed;
                    y = passed;
                }
            }

            if (coupled)
                y = y * gain - bridge * y.sum() + Lanes::expand (strike);
            else
                y = y * gain + Lanes::expand (strike);

            const auto size = Lanes::abs (y);
            most = Lanes::max (most, size);

            // Only a string that is driven on and on gets there.
            if (! (Lanes::max (size, one).sum() <= static_cast<float> (laneCount)))
                for (size_t i = 0; i < strings; ++i)
                    y.set (i, softLimit (y.get (i)));

            y.copyToRawArray (m_line.data() + m_write * laneCount);
            m_write = (m_write + 1) & mask;
            auto sum = 0.0f;

            if (strings == 1)
                sum = y.get (0);
            else
                for (size_t i = 0; i < strings; ++i)
                    sum += y.get (i);

            out[s] = sum * share;
        }

        for (size_t i = 0; i < strings; ++i)
            m_peak = std::max (m_peak, most.get (i));

        m_lowPassed = lowPassed;
        m_held = held;
    }

    // A value that gets to a new target in 16 samples.
    struct Glide
    {
        void moveTo (float newTarget, bool atOnce) noexcept
        {
            value = atOnce ? newTarget : target;
            target = newTarget;
            step = (target - value) / static_cast<float> (coefficientInterval);
        }

        void next() noexcept { value += step; }

        [[nodiscard]] bool moves() const noexcept { return std::abs (step) > 0.0f; }

        float value = 0.0f;
        float target = 0.0f;
        float step = 0.0f;
    };

    double m_sampleRate = 48000.0;
    size_t m_size = 0; // the lines' length, a power of two
    size_t m_write = 0;
    std::vector<float> m_line;   // a lane for each string, after one another
    std::vector<float> m_struck; // the input, for where it is struck
    std::array<Lanes, mostAllPasses> m_held;
    Lanes m_lowPassed;

    Settings m_settings; // what the loop was worked out for
    Loop m_loop;
    float m_pole = 0.0f;
    float m_gain = 0.0f;
    float m_lostTogether = 0.0f;
    std::array<Glide, mostStrings> m_delays;
    Glide m_strikeDelay;
    Glide m_allPass;

    bool m_ringing = false;
    int m_untilUpdate = 0;
    int m_quiet = 0; // for how many samples nothing was heard
    float m_peak = 0.0f;

    // The pitch glides to a new setting, and follows a note's exactly.
    ParamRamp m_pitch { ParamRamp::Follow::exact };
    ParamRamp m_fine { ParamRamp::Follow::exact };
    ParamRamp m_decay;
    ParamRamp m_damping;
    ParamRamp m_stiffness;
    ParamRamp m_position;
    ParamRamp m_detune;
    ParamRamp m_coupling;
    std::atomic<bool> m_bypassed { false };
};
} // namespace

void registerString (NodeRegistry& registry)
{
    registry.add (stringDescriptor, [] { return std::make_unique<StringNode>(); });
}

std::vector<ResonatorPartial> stringPartials (const std::map<juce::String, double>& params, double sampleRate)
{
    const auto value = [&params] (size_t index)
    {
        const auto found = params.find (stringParams[index].id);
        return found != params.end() ? static_cast<float> (found->second) : stringParams[index].defaultValue;
    };
    Settings settings;
    settings.pitch = value (pitchParam);
    settings.fine = value (fineParam);
    settings.decayMs = value (decayParam);
    settings.damping = value (dampingParam);
    settings.stiffness = value (stiffnessParam);
    settings.position = value (positionParam);

    const auto loop = loopFor (settings, sampleRate, allPassesFor (settings, sampleRate), -0.5);
    const auto delay = delayFor (loop, loop.frequency, sampleRate, sampleRate / lowestFrequency);
    const auto place = std::max (0.005, static_cast<double> (settings.position) / 100.0);
    const auto lagAt = [&] (double w)
    {
        return w * delay + lowPassLag (loop.pole, w)
               + static_cast<double> (loop.allPasses) * allPassLag (loop.allPass, w);
    };
    constexpr size_t mostPartials = 64;
    const auto top = twoPi * std::min (20000.0, 0.45 * sampleRate) / sampleRate;
    std::vector<ResonatorPartial> partials;

    for (size_t n = 1; n <= mostPartials && lagAt (top) > twoPi * static_cast<double> (n); ++n)
    {
        // Where the loop's lag is n whole turns.
        auto low = 0.0;
        auto high = top;

        for (int i = 0; i < 40; ++i)
        {
            const auto middle = 0.5 * (low + high);
            (lagAt (middle) < twoPi * static_cast<double> (n) ? low : high) = middle;
        }

        const auto w = 0.5 * (low + high);
        const auto lowPass =
            (1.0 - loop.pole) / std::sqrt (1.0 - 2.0 * loop.pole * std::cos (w) + loop.pole * loop.pole);

        // A trip takes a stiff string's high partials less time than the note.
        constexpr double nudge = 1.0e-4;
        const auto samplesATrip = (lagAt (w + nudge) - lagAt (w - nudge)) / (2.0 * nudge);
        const auto loss = -std::log (loop.gain * lowPass) * sampleRate / samplesATrip;
        const auto struck = std::abs (std::sin (pi * static_cast<double> (n) * place));
        partials.push_back (
            { w * sampleRate / twoPi, 20.0 * std::log10 (std::max (struck, 1.0e-6)), nepersTo60Db / loss });
    }

    return partials;
}

} // namespace dawg
