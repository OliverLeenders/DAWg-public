#include "dawg/GrainMaterial.h"

#include "dawg/AudioSource.h"
#include "dawg/Random.h"
#include "dawg/Vowels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <numbers>
#include <span>
#include <utility>

// The recordings of Grains (docs/design/grains.md, GR2, GR3).

namespace dawg::grains
{

namespace
{
constexpr double twoPi = 2.0 * std::numbers::pi;
constexpr double middleC = 261.6255653;
constexpr double builtinSeconds = 10.0;
constexpr int builtinLength = static_cast<int> (builtinSeconds * builtinRate);

// ---------------------------------------------------------------------------------------------------------
// Halving the rate

// A windowed sinc that keeps what is below nine tenths of the new Nyquist frequency.
constexpr int halfTaps = 32;

[[nodiscard]] std::array<float, halfTaps + 1> halvingFilter()
{
    std::array<float, halfTaps + 1> taps {}; // the centre and one side
    auto sum = 0.0;

    for (int i = 0; i <= halfTaps; ++i)
    {
        const auto x = static_cast<double> (i);
        const auto sinc = i == 0 ? 0.46 : std::sin (std::numbers::pi * 0.46 * x) / (std::numbers::pi * x);
        const auto window = 0.42 + 0.5 * std::cos (std::numbers::pi * x / (halfTaps + 1))
                            + 0.08 * std::cos (2.0 * std::numbers::pi * x / (halfTaps + 1));
        taps[static_cast<size_t> (i)] = static_cast<float> (sinc * window);
        sum += (i == 0 ? 1.0 : 2.0) * sinc * window;
    }

    for (auto& tap : taps)
        tap = static_cast<float> (tap / sum);

    return taps;
}

[[nodiscard]] Material::Level emptyLevel (int frames)
{
    Material::Level level;
    level.frames = frames;
    level.samples.assign (2 * static_cast<size_t> (frames + 2 * guardFrames), 0.0f);
    return level;
}

[[nodiscard]] float* writable (Material::Level& level, int frame) noexcept
{
    return level.samples.data() + 2 * static_cast<std::ptrdiff_t> (frame + guardFrames);
}

[[nodiscard]] Material::Level halved (const Material::Level& from)
{
    static const auto taps = halvingFilter();
    auto level = emptyLevel (std::max (1, from.frames / 2));

    for (int frame = 0; frame < level.frames; ++frame)
    {
        const auto centre = 2 * frame;
        auto left = 0.0f;
        auto right = 0.0f;

        for (int i = -halfTaps; i <= halfTaps; ++i)
        {
            const auto at = centre + i;

            if (at < 0 || at >= from.frames)
                continue;

            const auto tap = taps[static_cast<size_t> (std::abs (i))];
            const auto* in = from.at (at);
            left += tap * in[0];
            right += tap * in[1];
        }

        auto* out = writable (level, frame);
        out[0] = left;
        out[1] = right;
    }

    return level;
}

// ---------------------------------------------------------------------------------------------------------
// The built-in sounds

constexpr int cycleLength = 2048;
constexpr size_t stops = 5; // the characters an ensemble's cycles are worked out for, from its start to its end

using Cycle = std::array<float, static_cast<size_t> (cycleLength) + 1>;

// One player: a cycle for each stop, all with the same phases, so that one can fade into the next.
template <typename Level>
[[nodiscard]] std::array<Cycle, stops> cyclesOf (Random& random, Level level)
{
    constexpr int harmonics = 60; // up to 15.7 kHz
    std::array<Cycle, stops> cycles {};

    for (int n = 1; n <= harmonics; ++n)
    {
        const auto phase = static_cast<double> (random.unit());
        std::array<float, stops> levels {};

        for (size_t stop = 0; stop < stops; ++stop)
            levels[stop] = static_cast<float> (level (stop, middleC * n));

        for (int i = 0; i <= cycleLength; ++i)
        {
            const auto wave = static_cast<float> (
                std::sin (twoPi * (phase + static_cast<double> (n * i % cycleLength) / cycleLength)));

            for (size_t stop = 0; stop < stops; ++stop)
                cycles[stop][static_cast<size_t> (i)] += levels[stop] * wave;
        }
    }

    // Every stop is as loud as the others.
    for (auto& cycle : cycles)
    {
        auto power = 0.0;

        for (int i = 0; i < cycleLength; ++i)
            power += static_cast<double> (cycle[static_cast<size_t> (i)])
                     * static_cast<double> (cycle[static_cast<size_t> (i)]);

        const auto gain = static_cast<float> (1.0 / std::sqrt (std::max (power / cycleLength, 1.0e-12)));

        for (auto& value : cycle)
            value *= gain;
    }

    return cycles;
}

// What sets an ensemble's players apart.
struct Ensemble
{
    int players = 10;
    double detuneCents = 8.0;   // either way
    double vibratoCents = 18.0; // the deepest
    double tremble = 0.15;      // how much each one's level wanders
};

// Adds a player who holds C4 for the whole recording. Every movement comes round after it, so its end meets its start.
void addPlayer (juce::AudioBuffer<float>& out, Random& random, const std::array<Cycle, stops>& cycles,
                const Ensemble& ensemble, double pan)
{
    // Whole numbers of turns in the recording.
    const auto turns = [&random] (double from, double to)
    { return std::round ((from + (to - from) * static_cast<double> (random.unit())) * builtinSeconds); };

    const auto detune = ensemble.detuneCents * static_cast<double> (random.bipolar());
    const auto cyclesHeard = std::round (middleC * std::exp2 (detune / 1200.0) * builtinSeconds);
    const auto vibratoTurns = turns (4.8, 6.2);
    const auto vibratoCents = ensemble.vibratoCents * (0.5 + 0.5 * static_cast<double> (random.unit()));
    const auto swayTurns = turns (0.1, 0.5);
    const auto wanderTurns = turns (0.3, 0.9);
    std::array<double, 4> phases {};

    for (auto& phase : phases)
        phase = static_cast<double> (random.unit());

    // Vibrato as a swing of the phase: a swing of d cents at r turns a second is d * f * ln 2 / 1200 / (2 pi r) cycles.
    const auto swing = vibratoCents * middleC * std::numbers::ln2 / 1200.0 / (twoPi * vibratoTurns / builtinSeconds);
    const auto left = static_cast<float> (std::sqrt (0.5 * (1.0 - pan)));
    const auto right = static_cast<float> (std::sqrt (0.5 * (1.0 + pan)));

    // The swing, the level and the stop move so slowly that every 32nd sample is worked out and the rest lie between.
    constexpr int slow = 32;
    static_assert (builtinLength % slow == 0);
    auto* leftOut = out.getWritePointer (0);
    auto* rightOut = out.getWritePointer (1);

    struct Moving
    {
        double phase = 0.0;
        double level = 1.0;
        double stop = 0.0;
    };

    const auto movingAt = [&] (int i)
    {
        const auto x = static_cast<double> (i) / builtinLength;
        const auto sway = 0.75 + 0.25 * std::sin (twoPi * (swayTurns * x + phases[0]));
        return Moving { phases[2] + cyclesHeard * x + swing * sway * std::sin (twoPi * (vibratoTurns * x + phases[3])),
                        1.0 + ensemble.tremble * std::sin (twoPi * (wanderTurns * x + phases[1])),
                        x * static_cast<double> (stops - 1) };
    };

    auto next = movingAt (0);

    for (int start = 0; start < builtinLength; start += slow)
    {
        const auto now = next;
        next = movingAt (start + slow);
        const auto stop = std::min (static_cast<size_t> (now.stop), stops - 2);
        const auto& from = cycles[stop];
        const auto& to = cycles[stop + 1];

        for (int i = 0; i < slow; ++i)
        {
            const auto part = static_cast<double> (i) / slow;
            const auto phase = now.phase + part * (next.phase - now.phase);
            const auto at = (phase - std::floor (phase)) * cycleLength;
            const auto index = std::min (static_cast<size_t> (at), static_cast<size_t> (cycleLength) - 1);
            const auto t = static_cast<float> (at - static_cast<double> (index));
            const auto mix = static_cast<float> (now.stop + part * (next.stop - now.stop) - static_cast<double> (stop));
            const auto a = from[index] + t * (from[index + 1] - from[index]);
            const auto b = to[index] + t * (to[index + 1] - to[index]);
            const auto value = static_cast<float> (now.level + part * (next.level - now.level)) * (a + mix * (b - a));
            leftOut[start + i] += left * value;
            rightOut[start + i] += right * value;
        }
    }
}

template <typename LevelOf>
[[nodiscard]] juce::AudioBuffer<float> renderEnsemble (juce::uint64 seed, const Ensemble& ensemble, LevelOf levelOf)
{
    juce::AudioBuffer<float> out (2, builtinLength);
    out.clear();
    Random random (seed);

    for (int player = 0; player < ensemble.players; ++player)
    {
        const auto own = levelOf (random);
        const auto cycles = cyclesOf (random, own);
        const auto pan = 0.85 * (2.0 * player / (ensemble.players - 1) - 1.0);
        addPlayer (out, random, cycles, ensemble, pan);
    }

    return out;
}

[[nodiscard]] double decibels (double db) noexcept
{
    return std::pow (10.0, db / 20.0);
}

[[nodiscard]] juce::AudioBuffer<float> renderChoir()
{
    // "Oo", "oh", "ah", "eh", "ee": the Formant node's vowels, by their place in its Vowel.
    constexpr std::array<double, stops> path { 100.0, 75.0, 0.0, 25.0, 50.0 };

    return renderEnsemble (0x43686f6972ULL, { .players = 12, .detuneCents = 9.0, .vibratoCents = 22.0, .tremble = 0.2 },
                           [&path] (Random& random)
                           {
                               // Each singer has a mouth of another size.
                               std::array<Vowel, stops> mouths {};
                               const auto size = 2.0 + 2.5 * static_cast<double> (random.bipolar());

                               for (size_t stop = 0; stop < stops; ++stop)
                                   mouths[stop] = formantsAt (path[stop], size);

                               return [mouths] (size_t stop, double frequency)
                               {
                                   const auto& mouth = mouths[stop];
                                   auto sum = 0.0;

                                   for (size_t f = 0; f < formantCount; ++f)
                                   {
                                       // A choir's formants are blurred: twice as wide as one voice's.
                                       const auto width = 2.0 * mouth.bandwidths[f];
                                       const auto away = (frequency - mouth.frequencies[f]) / width;
                                       sum += decibels (mouth.levels[f]) / std::sqrt (1.0 + 4.0 * away * away);
                                   }

                                   return sum * std::pow (frequency / middleC, -0.35);
                               };
                           });
}

[[nodiscard]] juce::AudioBuffer<float> renderStrings()
{
    // How far up the bow's overtones reach, in Hz.
    constexpr std::array<double, stops> reach { 500.0, 1000.0, 2000.0, 4200.0, 9000.0 };

    return renderEnsemble (
        0x537472696e67ULL, { .players = 14, .detuneCents = 13.0, .vibratoCents = 16.0, .tremble = 0.12 },
        [&reach] (Random& random)
        {
            // Each instrument has a body of its own: a few resonances.
            std::array<std::pair<double, double>, 8> body {};

            for (size_t i = 0; i < body.size(); ++i)
                body[i] = { 280.0
                                * std::pow (1.55, static_cast<double> (i) + 0.6 * static_cast<double> (random.unit())),
                            3.0 + 5.0 * static_cast<double> (random.unit()) };

            return [body, &reach] (size_t stop, double frequency)
            {
                auto db = 0.0;

                for (const auto& [centre, height] : body)
                {
                    const auto away = std::log2 (frequency / centre) / 0.12;
                    db += height / (1.0 + away * away);
                }

                const auto over = frequency / reach[stop];
                return decibels (db) * middleC / frequency / (1.0 + over * over);
            };
        });
}

[[nodiscard]] juce::AudioBuffer<float> renderGlass()
{
    // A glass rings at about these multiples of its lowest note.
    constexpr std::array<double, 5> ratios { 1.0, 2.32, 4.25, 6.63, 9.38 };
    constexpr std::array<double, 4> notes { 1.0, 2.0, 2.0, 4.0 };
    constexpr int strikes = 48;

    juce::AudioBuffer<float> out (2, builtinLength);
    out.clear();
    Random random (0x476c617373ULL);

    for (int strike = 0; strike < strikes; ++strike)
    {
        const auto start =
            static_cast<int> ((strike + 0.8 * static_cast<double> (random.unit())) / strikes * builtinLength);
        const auto note = middleC * notes[random.below (static_cast<std::uint32_t> (notes.size()))]
                          * std::exp2 (3.0 * static_cast<double> (random.bipolar()) / 1200.0);
        const auto pan = 0.9 * static_cast<double> (random.bipolar());
        const auto loudness = 0.4 + 0.6 * static_cast<double> (random.unit());

        for (size_t p = 0; p < ratios.size(); ++p)
        {
            const auto frequency = note * ratios[p] * (1.0 + 0.004 * static_cast<double> (random.bipolar()));

            if (frequency > 16000.0)
                continue;

            const auto level = loudness * std::pow (ratios[p], -0.8) * (0.5 + static_cast<double> (random.unit()));
            const auto decay = 1.8 / std::sqrt (ratios[p]) * std::sqrt (middleC / note); // to 1 / e, in seconds
            const auto length = std::min (builtinLength, static_cast<int> (7.0 * decay * builtinRate));

            // A turning vector that shrinks.
            const auto step = twoPi * frequency / builtinRate;
            const auto shrink = std::exp (-1.0 / (decay * builtinRate));
            const auto cosine = shrink * std::cos (step);
            const auto sine = shrink * std::sin (step);
            auto x = level;
            auto y = 0.0;
            const auto left = std::sqrt (0.5 * (1.0 - pan));
            const auto right = std::sqrt (0.5 * (1.0 + pan));

            for (int i = 0; i < length; ++i)
            {
                // What rings past the end goes on at the start.
                const auto at = (start + i) % builtinLength;
                out.getWritePointer (0)[at] += static_cast<float> (left * y);
                out.getWritePointer (1)[at] += static_cast<float> (right * y);
                const auto turned = x * cosine - y * sine;
                y = x * sine + y * cosine;
                x = turned;
            }
        }
    }

    return out;
}

[[nodiscard]] size_t builtinIndex (int index) noexcept
{
    return static_cast<size_t> (std::clamp (index, 0, static_cast<int> (builtinNames.size()) - 1));
}

// The pictures of the built-in sounds that have been worked out.
struct Pictures
{
    std::mutex lock;
    std::array<std::vector<float>, builtinNames.size()> peaks;

    [[nodiscard]] static Pictures& shared()
    {
        static Pictures pictures;
        return pictures;
    }

    void keep (int index, const juce::AudioBuffer<float>& audio)
    {
        constexpr int columns = 400;
        constexpr int width = builtinLength / columns;
        std::vector<float> picture;
        picture.reserve (static_cast<size_t> (columns));

        for (int column = 0; column < columns; ++column)
            picture.push_back (audio.getMagnitude (column * width, width));

        const std::scoped_lock hold (lock);
        peaks[builtinIndex (index)] = std::move (picture);
    }
};

[[nodiscard]] std::shared_ptr<const Material> make (const Recipe& recipe)
{
    if (! recipe.file)
    {
        const auto audio = renderBuiltin (recipe.builtin);
        Pictures::shared().keep (recipe.builtin, audio);
        return build (audio, builtinRate);
    }

    if (recipe.source == nullptr)
        return build ({}, builtinRate);

    const auto rate = recipe.source->sampleRate();
    const auto frames = std::min (recipe.source->frames(), static_cast<juce::int64> (longestSeconds * rate));
    return build (recipe.source->readAllChannels (0, static_cast<int> (frames)), rate);
}
} // namespace

std::shared_ptr<const Material> build (const juce::AudioBuffer<float>& audio, double sampleRate)
{
    auto material = std::make_shared<Material>();
    material->sampleRate = sampleRate;
    const auto frames = audio.getNumChannels() > 0 ? audio.getNumSamples() : 0;
    material->levels.push_back (emptyLevel (std::max (1, frames)));
    auto& first = material->levels.front();

    for (int frame = 0; frame < frames; ++frame)
    {
        auto* out = writable (first, frame);
        out[0] = audio.getReadPointer (0)[frame];
        out[1] = audio.getReadPointer (std::min (1, audio.getNumChannels() - 1))[frame];
    }

    while (static_cast<int> (material->levels.size()) < mostLevels && material->levels.back().frames > 256)
        material->levels.push_back (halved (material->levels.back()));

    return material;
}

juce::AudioBuffer<float> renderBuiltin (int index)
{
    constexpr std::array<juce::AudioBuffer<float> (*)(), builtinNames.size()> renderers { renderChoir, renderStrings,
                                                                                          renderGlass };
    auto audio = renderers[builtinIndex (index)]();

    // As loud as each other, at -18 dBFS RMS.
    auto power = 0.0;

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto rms = static_cast<double> (audio.getRMSLevel (channel, 0, audio.getNumSamples()));
        power += 0.5 * rms * rms;
    }

    audio.applyGain (static_cast<float> (decibels (-18.0) / std::sqrt (std::max (power, 1.0e-12))));
    return audio;
}

std::vector<float> builtinPeaks (int index)
{
    auto& pictures = Pictures::shared();
    const std::scoped_lock hold (pictures.lock);
    return pictures.peaks[builtinIndex (index)];
}

Builder& Builder::shared()
{
    static Builder builder;
    return builder;
}

Builder::Builder()
    : SnapshotBuilder (make)
{
}

} // namespace dawg::grains
