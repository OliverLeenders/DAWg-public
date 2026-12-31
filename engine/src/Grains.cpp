#include "dawg/BuiltinNodes.h"
#include "dawg/CompiledEngine.h"
#include "dawg/GrainMaterial.h"
#include "dawg/Modulation.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Random.h"
#include "loopreverb/Simd.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>

// Grains (docs/design/grains.md): plays a recording as a cloud of short pieces, so its time and its pitch come apart. A
// grain is born where the Position is, plays at the note's pitch under a window, and dies; how fast the Position moves,
// how long the grains are, how many there are and how far they scatter are the controls.

namespace dawg
{

namespace
{
constexpr float toggleThreshold = 0.5f;

constexpr std::array<const char*, 3> soundChoices { grains::builtinNames[0], grains::builtinNames[1],
                                                    grains::builtinNames[2] };

enum WindowShape : int
{
    smooth,
    flat,
    pluck,
    swell,
};

constexpr std::array<const char*, 4> shapeChoices { "Smooth", "Flat", "Pluck", "Swell" };

enum PitchSteps : int
{
    freeSteps,
    semitoneSteps,
    fifthSteps,
    octaveSteps,
};

constexpr std::array<const char*, 4> stepChoices { "Free", "Semitones", "Fifths", "Octaves" };

constexpr std::array<ParamInfo, 19> grainParams { {
    { "sound", "Sound", 0.0f, static_cast<float> (soundChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      soundChoices },
    { "position", "Position", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "speed", "Speed", -200.0f, 200.0f, 100.0f, ParamKind::continuous, "%" },
    { "size", "Size", 5.0f, 1000.0f, 120.0f, ParamKind::continuous, "ms", 100.0f },
    { "density", "Density", 0.25f, 32.0f, 6.0f, ParamKind::continuous, "x", 4.0f },
    { "jitter", "Jitter", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "spray", "Spray", 0.0f, 5000.0f, 20.0f, ParamKind::continuous, "ms", 200.0f },
    { "pitch", "Pitch", -120.0f, 120.0f, 0.0f, ParamKind::continuous, "st" },
    { "root", "Root", 0.0f, 127.0f, 60.0f, ParamKind::integer },
    { "fine", "Fine", -100.0f, 100.0f, 0.0f, ParamKind::continuous, "ct" },
    { "pitchSpray", "Pitch spray", 0.0f, 24.0f, 0.0f, ParamKind::continuous, "st", 2.0f },
    { "pitchSteps", "Pitch steps", 0.0f, static_cast<float> (stepChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      stepChoices },
    { "reverse", "Reverse", 0.0f, 100.0f, 0.0f, ParamKind::continuous, "%" },
    { "shape", "Shape", 0.0f, static_cast<float> (shapeChoices.size() - 1), 0.0f, ParamKind::choice, "", 0.0f,
      shapeChoices },
    { "spread", "Spread", 0.0f, 100.0f, 50.0f, ParamKind::continuous, "%" },
    { "level", "Level", -60.0f, 12.0f, 0.0f, ParamKind::continuous, "dB" },
    { "free", "Free", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
    { "seed", "Seed", 0.0f, 999.0f, 0.0f, ParamKind::integer },
    { "newPerPlay", "New per play", 0.0f, 1.0f, 0.0f, ParamKind::toggle },
} };

enum GrainParam : size_t
{
    soundParam,
    positionParam,
    speedParam,
    sizeParam,
    densityParam,
    jitterParam,
    sprayParam,
    pitchParam,
    rootParam,
    fineParam,
    pitchSprayParam,
    pitchStepsParam,
    reverseParam,
    shapeParam,
    spreadParam,
    levelParam,
    freeParam,
    seedParam,
    newPerPlayParam,
};

constexpr std::array<PortInfo, 0> noBaseInputs {};
constexpr auto grainInputs = withModulationInputs (noBaseInputs);
constexpr std::array<PortInfo, 1> stereoOutput { { { PortType::audio, "Audio" } } };

const NodeDescriptor grainsDescriptor { nodetype::grains, "Grains", grainInputs,          stereoOutput,
                                        grainParams,      true,     NodeCategory::utility };

// The grains' windows, read between two of their values.
constexpr int windowLength = 512;

struct Window
{
    std::array<float, static_cast<size_t> (windowLength) + 2> values {}; // one more, so a read at 1 is inside
    float mean = 0.0f;
    float meanSquare = 0.0f;
};

[[nodiscard]] double raisedCosine (double x) noexcept
{
    return 0.5 - 0.5 * std::cos (std::numbers::pi * std::clamp (x, 0.0, 1.0));
}

[[nodiscard]] double windowAt (int shape, double x) noexcept
{
    constexpr auto edge = 0.1;    // of a flat grain fades on either side
    constexpr auto attack = 0.02; // of a plucked one

    switch (shape)
    {
        case flat:
            return raisedCosine (std::min (x, 1.0 - x) / edge);
        case pluck:
            // Falls by 35 dB, and the last tenth of it to nothing.
            return raisedCosine (x / attack) * std::exp (-4.0 * x) * raisedCosine ((1.0 - x) / 0.1);
        case swell:
            return windowAt (pluck, 1.0 - x);
        default:
            return raisedCosine (2.0 * std::min (x, 1.0 - x));
    }
}

[[nodiscard]] const std::array<Window, shapeChoices.size()>& windows()
{
    static const auto all = []
    {
        std::array<Window, shapeChoices.size()> made {};

        for (size_t shape = 0; shape < made.size(); ++shape)
        {
            auto& window = made[shape];
            auto sum = 0.0;
            auto square = 0.0;

            for (int i = 0; i <= windowLength; ++i)
            {
                const auto value = windowAt (static_cast<int> (shape), static_cast<double> (i) / windowLength);
                window.values[static_cast<size_t> (i)] = static_cast<float> (value);
                sum += value;
                square += value * value;
            }

            window.values.back() = 0.0f;
            window.mean = static_cast<float> (sum / windowLength);
            window.meanSquare = static_cast<float> (square / windowLength);
        }

        return made;
    }();

    return all;
}

constexpr size_t mostGrains = 64;
constexpr int pieceLength = 32; // samples between looks at the pitch

struct Grain
{
    double position = 0.0;  // in its level's frames
    double ratio = 1.0;     // frames of its level for each sample at the original pitch; below 0 backwards
    float phase = 0.0f;     // through its window, 0 to 1
    float phaseStep = 0.0f; // per sample
    std::array<float, 2> gains {};
    const grains::Material::Level* level = nullptr;
    const Window* window = nullptr;
};

[[nodiscard]] float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db / 20.0f);
}

using reverb::simd::broadcast;
using reverb::simd::Float4;
using reverb::simd::load;
using reverb::simd::store;
using reverb::simd::truncate;

// What the grains add up to over a piece. Each sample is four numbers, left, right, left and right: the halves of a sum
// over four frames, which are only added together once every grain is in.
class Piece
{
public:
    void clear() noexcept { m_values.fill (0.0f); }

    [[nodiscard]] float* at (int sample) noexcept { return m_values.data() + 4 * static_cast<std::ptrdiff_t> (sample); }

    void writeTo (float* left, float* right, int numSamples) const noexcept
    {
        for (int s = 0; s < numSamples; ++s)
        {
            const auto* v = m_values.data() + 4 * static_cast<std::ptrdiff_t> (s);
            left[s] = v[0] + v[2];
            right[s] = v[1] + v[3];
        }
    }

private:
    std::array<float, 4 * static_cast<size_t> (pieceLength)> m_values {};
};

// Whole places and what is left of each, for `count` samples (rounded up to a multiple of four) from `start` in steps of
// `step`, all at least 0.
struct Places
{
    std::array<int, pieceLength> whole;
    std::array<float, pieceLength> part;

    void fill (float start, float step, int count) noexcept
    {
        static_assert (pieceLength % 4 == 0);
        const std::array<float, 4> first { start, start + step, start + 2.0f * step, start + 3.0f * step };
        const auto from = load (first.data());

        for (int s = 0; s < count; s += 4)
        {
            const auto place = from + broadcast (static_cast<float> (s) * step);
            store (part.data() + s, place - truncate (place, whole.data() + s));
        }
    }
};

// The cubic through four frames that the Sampler reads with, as polynomials in the place between the middle two: the
// weights of the first two frames, then of the last two, for both sides.
constexpr std::array<std::array<float, 4>, 4> earlyWeights { { { 0.0f, 0.0f, 1.0f, 1.0f },
                                                               { -0.5f, -0.5f, 0.0f, 0.0f },
                                                               { 1.0f, 1.0f, -2.5f, -2.5f },
                                                               { -0.5f, -0.5f, 1.5f, 1.5f } } };
constexpr std::array<std::array<float, 4>, 4> lateWeights { { { 0.0f, 0.0f, 0.0f, 0.0f },
                                                              { 0.5f, 0.5f, 0.0f, 0.0f },
                                                              { 2.0f, 2.0f, -0.5f, -0.5f },
                                                              { -1.5f, -1.5f, 0.5f, 0.5f } } };

// Adds a piece of a grain from the sample `first` on. Returns whether it goes on after it.
[[nodiscard]] bool addGrain (Grain& grain, double rate, Piece& out, int first, int numSamples) noexcept
{
    const auto step = grain.ratio * rate;
    const auto& level = *grain.level;

    // The samples left in the window.
    const auto count = std::min (numSamples, static_cast<int> (std::ceil ((1.0f - grain.phase) / grain.phaseStep)));

    // Counted from a frame at or before all of them, so that single precision is enough.
    const auto lowest = std::floor (grain.position + std::min (0.0, step * pieceLength));
    const auto base = static_cast<int> (std::clamp (lowest, -1.0e9, 1.0e9));
    Places frames; // NOLINT(cppcoreguidelines-pro-type-member-init): filled next
    frames.fill (static_cast<float> (grain.position - lowest), static_cast<float> (step), count);
    Places heights; // NOLINT(cppcoreguidelines-pro-type-member-init)
    constexpr auto cells = static_cast<float> (windowLength);
    heights.fill (grain.phase * cells, grain.phaseStep * cells, count);

    const std::array<float, 4> sides { grain.gains[0], grain.gains[1], grain.gains[0], grain.gains[1] };
    const auto gains = load (sides.data());
    const auto a0 = load (earlyWeights[0].data());
    const auto a1 = load (earlyWeights[1].data());
    const auto a2 = load (earlyWeights[2].data());
    const auto a3 = load (earlyWeights[3].data());
    const auto b1 = load (lateWeights[1].data());
    const auto b2 = load (lateWeights[2].data());
    const auto b3 = load (lateWeights[3].data());
    const auto* window = grain.window->values.data();
    auto* sum = out.at (first);

    for (int s = 0; s < count; ++s, sum += 4)
    {
        const auto i = static_cast<size_t> (s);

        // Outside the recording is silence, which the guard frames hold: four of them are read just past an end.
        const auto frame = std::clamp (base + frames.whole[i], -3, level.frames + 1);
        const auto* y = level.at (frame - 1);
        const auto t = broadcast (frames.part[i]);
        const auto early = ((a3 * t + a2) * t + a1) * t + a0;
        const auto late = ((b3 * t + b2) * t + b1) * t;
        const auto* cell = window + std::min (heights.whole[i], windowLength);
        const auto height = cell[0] + heights.part[i] * (cell[1] - cell[0]);
        store (sum, load (sum) + (load (y) * early + load (y + 4) * late) * (gains * broadcast (height)));
    }

    grain.position += step * static_cast<double> (numSamples);
    grain.phase += grain.phaseStep * static_cast<float> (numSamples);
    return grain.phase < 1.0f;
}

class GrainsNode final : public Node
{
public:
    GrainsNode()
        : Node (grainsDescriptor)
    {
        std::ignore = windows(); // worked out here, not on the audio thread
    }

    void prepare (const ProcessSpec& spec) override
    {
        m_sampleRate = spec.sampleRate;
        m_levelCoefficient = modulationSmoothingCoefficient (spec.sampleRate);
        m_count = 0;
        m_started = false;
        m_snapLevel = true;
    }

    void reset() noexcept override
    {
        m_count = 0;
        m_snapLevel = true;

        // A free one goes on from where the last note left it.
        if (params().get (freeParam) < toggleThreshold)
            m_started = false;

        m_untilNext = 0.0;
    }

    void configure (const GraphNode& node) override
    {
        m_bypassed.store (node.bypassed);
        m_hasFile = node.fileId != 0;
        requestMaterial();
    }

    void setAudioFile (std::shared_ptr<const AudioSource> source) override
    {
        m_source = std::move (source);
        requestMaterial();
    }

    void process (const ProcessContext& context) noexcept override
    {
        const auto& out = context.audioOutputs[0];
        juce::FloatVectorOperations::clear (out[0], context.numSamples);
        juce::FloatVectorOperations::clear (out[1], context.numSamples);

        const auto* material = m_inbox->exchange.acquire();

        if (material != m_material)
        {
            m_material = material;
            m_count = 0;
            m_untilNext = 0.0;
        }

        if (m_bypassed.load() || material == nullptr)
            return;

        // The parameters are applied after prepare(), so the seed is read on the first block.
        if (! m_started)
        {
            const auto own = params().get (newPerPlayParam) >= toggleThreshold
                                 ? freshSeed()
                                 : static_cast<juce::uint64> (params().get (seedParam));
            m_random.seed (randomSeed (own));
            m_travelled = 0.0;
            m_started = true;
        }

        const Signals signals (*this, context);
        const auto fileRate = material->sampleRate / m_sampleRate;

        for (int from = 0; from < context.numSamples; from += pieceLength)
        {
            const auto count = std::min (pieceLength, context.numSamples - from);
            const auto middle = from + count / 2;
            const auto semitones = static_cast<double> (signals.at (pitchParam, middle))
                                   + static_cast<double> (signals.at (fineParam, middle)) / 100.0 + pitchSignalCentre
                                   - static_cast<double> (signals.at (rootParam, middle));
            const auto rate = std::exp2 (std::clamp (semitones, -120.0, 120.0) / 12.0) * fileRate;
            const auto speed = static_cast<double> (signals.at (speedParam, middle)) / 100.0 * fileRate;

            m_piece.clear();

            for (size_t g = 0; g < m_count;)
            {
                if (addGrain (m_grains[g], rate, m_piece, 0, count))
                    ++g;
                else
                    m_grains[g] = m_grains[--m_count];
            }

            // The grains born in this piece, each on the first sample after its time.
            while (m_untilNext <= static_cast<double> (count - 1))
            {
                const auto at = std::ceil (m_untilNext);
                const auto first = static_cast<int> (at);
                const Birth birth { from + first, at - m_untilNext, rate, speed, m_travelled + speed * m_untilNext };

                if (bear (signals, birth) && ! addGrain (m_grains[m_count - 1], rate, m_piece, first, count - first))
                    --m_count;
            }

            m_piece.writeTo (out[0] + from, out[1] + from, count);

            m_untilNext -= static_cast<double> (count);
            m_travelled += speed * count;
        }

        applyLevel (context, out);
    }

private:
    // The parameters at a sample: modulated, or as set.
    class Signals
    {
    public:
        Signals (const GrainsNode& node, const ProcessContext& context) noexcept
        {
            for (size_t i = 0; i < grainParams.size(); ++i)
            {
                m_fixed[i] = node.params().get (i);
                m_signals[i] = context.modulatedValues (i);
            }
        }

        [[nodiscard]] float at (size_t param, int sample) const noexcept
        {
            return m_signals[param] != nullptr ? m_signals[param][sample] : m_fixed[param];
        }

    private:
        std::array<float, grainParams.size()> m_fixed {};
        std::array<const float*, grainParams.size()> m_signals {};
    };

    // When and where a grain is born.
    struct Birth
    {
        int sample = 0;         // the first one it sounds on, in the block
        double age = 0.0;       // how far into a sample it is by then
        double rate = 1.0;      // frames of the recording for each sample, at the note's pitch
        double speed = 1.0;     // and those the Position moves by itself
        double travelled = 0.0; // how far it has moved
    };

    // Adds a new grain, if there is room for one, and sets when the next is due.
    [[nodiscard]] bool bear (const Signals& signals, const Birth& birth) noexcept
    {
        const auto& material = *m_material;
        const auto sample = birth.sample;
        const auto size = std::max (16.0, static_cast<double> (signals.at (sizeParam, sample)) / 1000.0 * m_sampleRate);
        const auto density = std::max (0.01, static_cast<double> (signals.at (densityParam, sample)));
        const auto jitter = static_cast<double> (signals.at (jitterParam, sample)) / 100.0;
        const auto spray = static_cast<double> (signals.at (sprayParam, sample)) / 1000.0 * material.sampleRate;
        const auto pitchSpray = signals.at (pitchSprayParam, sample);
        const auto spread = signals.at (spreadParam, sample) / 100.0f;

        // Every grain takes the same numbers, whatever the settings, so that turning one control leaves the rest of the
        // cloud as it is.
        const auto wait = static_cast<double> (m_random.bipolar());
        const auto place = static_cast<double> (m_random.bipolar());
        const auto detune = m_random.bipolar();
        const auto direction = m_random.unit();
        const auto side = m_random.bipolar();
        m_untilNext += std::max (4.0, size / density * (1.0 + jitter * wait));

        if (m_count >= mostGrains)
            return false;

        const auto own = stepped (pitchSpray * detune, pitchSpray);
        const auto speedOfRead = birth.rate * std::exp2 (static_cast<double> (own) / 12.0);

        // The level whose frames are read at up to about one and a half a sample: one lower would lose highs, one higher
        // folds back a little of what is above 17 kHz.
        const auto index = std::clamp (static_cast<int> (std::floor (std::log2 (std::max (speedOfRead, 1.0e-6)) + 0.5)),
                                       0, static_cast<int> (material.levels.size()) - 1);
        const auto halvings = std::exp2 (-static_cast<double> (index));
        const auto backwards = direction * 100.0f < signals.at (reverseParam, sample);

        // Where it starts: the Position and what has been travelled since the note began, which comes in at the other end
        // past one; and the scatter, which turns back at the ends instead, so a cloud at an end hears nothing of the other.
        const auto frames = static_cast<double> (material.levels.front().frames);
        auto start = static_cast<double> (signals.at (positionParam, sample)) / 100.0 * frames + birth.travelled;

        if (start < 0.0 || start > frames)
            start -= std::floor (start / frames) * frames;

        start = std::abs (start + spray * place);
        start = start > frames ? std::max (0.0, 2.0 * frames - start) : start;

        // A grain that would run out of the recording starts as much earlier.
        const auto length = std::min (size * speedOfRead, frames);
        start = std::min (start, frames - length);

        if (backwards)
            start += length;

        auto& grain = m_grains[m_count++];
        grain.level = &material.levels[static_cast<size_t> (index)];
        grain.window = &windows()[static_cast<size_t> (
            std::clamp (static_cast<int> (std::lround (signals.at (shapeParam, sample))), 0,
                        static_cast<int> (shapeChoices.size()) - 1))];
        grain.ratio = speedOfRead / birth.rate * halvings * (backwards ? -1.0 : 1.0);
        grain.position = start * halvings + birth.age * grain.ratio * birth.rate;
        grain.phaseStep = static_cast<float> (1.0 / size);
        grain.phase = static_cast<float> (birth.age / size);

        // How far apart the grains that sound together read, in frames of the recording.
        const auto apart =
            0.6 * spray
            + 0.3 * size * (std::abs (birth.speed - birth.rate) + 0.03 * static_cast<double> (pitchSpray) * birth.rate);
        const auto loudness = loudnessOf (*grain.window, density, apart / material.sampleRate);
        const auto pan = std::clamp (side * spread, -1.0f, 1.0f);
        grain.gains = { loudness * std::sqrt (1.0f - pan), loudness * std::sqrt (1.0f + pan) };
        return true;
    }

    // A pitch of the scatter on the chosen steps, no further out than the scatter reaches.
    [[nodiscard]] float stepped (float semitones, float reach) const noexcept
    {
        switch (static_cast<int> (std::lround (params().get (pitchStepsParam))))
        {
            case semitoneSteps:
                return std::round (semitones);
            case octaveSteps:
                return 12.0f * std::round (semitones / 12.0f);
            case fifthSteps:
            {
                // The nearest octave or fifth above one.
                const auto octave = 12.0f * std::floor (semitones / 12.0f);
                const auto within = semitones - octave;
                auto nearest = octave;

                if (within >= 9.5f)
                    nearest += 12.0f;
                else if (within >= 3.5f)
                    nearest += 7.0f;

                return std::abs (nearest) <= reach + 0.5f ? nearest : 0.0f;
            }
            default:
                return semitones;
        }
    }

    // What brings a cloud to about the recording's own level. Grains that read different places add up as noise does;
    // those that read as one tape would add up in full.
    // `apart` is how far apart in the recording they read, in seconds.
    [[nodiscard]] static float loudnessOf (const Window& window, double density, double apart) noexcept
    {
        const auto together = std::exp (-apart / 0.0005);
        const auto asNoise = 1.0 / std::sqrt (std::max (1.0, density * static_cast<double> (window.meanSquare)));
        const auto inFull = 1.0 / std::max (1.0, density * static_cast<double> (window.mean));
        return static_cast<float> (asNoise + (inFull - asNoise) * together);
    }

    void applyLevel (const ProcessContext& context, const AudioOutput& out) noexcept
    {
        const auto* levels = context.modulatedValues (levelParam);
        auto lastDb = levels != nullptr ? levels[0] : params().get (levelParam);
        auto target = dbToGain (lastDb);

        if (m_snapLevel)
        {
            m_level = target;
            m_snapLevel = false;
        }

        for (int s = 0; s < context.numSamples; ++s)
        {
            if (levels != nullptr && ! juce::exactlyEqual (levels[s], lastDb))
            {
                lastDb = levels[s];
                target = dbToGain (lastDb);
            }

            m_level += (target - m_level) * m_levelCoefficient;
            out[0][s] *= m_level;
            out[1][s] *= m_level;
        }
    }

    // Asks for the recording that the Sound choice or a file names. Message thread.
    void requestMaterial()
    {
        grains::Recipe recipe;
        recipe.file = m_hasFile;

        if (m_hasFile)
            recipe.source = m_source;
        else
            recipe.builtin = std::clamp (static_cast<int> (std::lround (params().get (soundParam))), 0,
                                         static_cast<int> (soundChoices.size()) - 1);

        if (m_requested.has_value() && *m_requested == recipe)
            return;

        m_requested = recipe;
        grains::Builder::shared().request (m_inbox, std::move (recipe));
    }

    double m_sampleRate = 48000.0;
    std::array<Grain, mostGrains> m_grains {};
    Piece m_piece;
    size_t m_count = 0;
    double m_untilNext = 0.0; // samples until the next grain is born
    double m_travelled = 0.0; // frames the Position has moved by itself since the note began
    Random m_random;
    float m_level = 1.0f;
    float m_levelCoefficient = 1.0f;
    bool m_started = false;
    bool m_snapLevel = true;
    std::atomic<bool> m_bypassed { false };

    const grains::Material* m_material = nullptr; // the last block's; the audio thread's
    std::shared_ptr<grains::Inbox> m_inbox = std::make_shared<grains::Inbox>();

    // The message thread's.
    std::optional<grains::Recipe> m_requested;
    std::shared_ptr<const AudioSource> m_source;
    bool m_hasFile = false;
};
} // namespace

void waitForGrainBuilds()
{
    grains::Builder::shared().waitIdle();
}

void registerGrains (NodeRegistry& registry)
{
    registry.add (grainsDescriptor, [] { return std::make_unique<GrainsNode>(); });
}

} // namespace dawg
