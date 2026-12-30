#include "TestUtils.h"
#include "dawg/AllocationGuard.h"
#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <memory>
#include <numeric>
#include <span>
#include <tuple>
#include <vector>

// Partials (docs/design/sound-nodes.md, ND18): an oscillator made of up to 64 sines.

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double rate = 48000.0;
constexpr double middleC = 261.6255653;
constexpr int blockLength = 480;
using Settings = std::map<juce::String, double>;

struct Stereo
{
    std::vector<float> left;
    std::vector<float> right;
};

struct Rig
{
    explicit Rig (const Settings& settings)
        : node (NodeRegistry::builtin().create (nodetype::partials))
    {
        REQUIRE (node != nullptr);
        node->prepare ({ rate, blockLength });

        for (const auto& [id, value] : settings)
            set (id, value);
    }

    [[nodiscard]] size_t indexOf (const juce::String& id) const
    {
        const auto index = node->descriptor().indexOfParam (id.toRawUTF8());
        REQUIRE (index >= 0);
        return static_cast<size_t> (index);
    }

    void set (const juce::String& id, double value) const
    {
        node->params().set (indexOf (id), static_cast<float> (value));
    }

    // Plays in blocks, with one parameter following a curve (seconds to its value) if there is one.
    template <typename Curve>
    [[nodiscard]] Stereo play (double seconds, const juce::String& param, Curve curve, int block = blockLength) const
    {
        const auto length = static_cast<int> (std::lround (seconds * rate));
        Stereo result;
        std::vector<float> values (static_cast<size_t> (block));

        for (int done = 0; done < length; done += block)
        {
            const auto count = std::min (block, length - done);

            for (int i = 0; i < count; ++i)
                values[static_cast<size_t> (i)] = static_cast<float> (curve (static_cast<double> (done + i) / rate));

            const auto index = param.isEmpty() ? size_t { 0 } : indexOf (param);
            const std::array<ModulatedParam, 1> modulated { { { index, values.data() } } };
            const auto part = render (count, param.isEmpty() ? std::span<const ModulatedParam> {} : modulated);
            result.left.insert (result.left.end(), part.left.begin(), part.left.end());
            result.right.insert (result.right.end(), part.right.begin(), part.right.end());
        }

        return result;
    }

    [[nodiscard]] Stereo play (double seconds, int block = blockLength) const
    {
        return play (seconds, {}, [] (double) { return 0.0; }, block);
    }

    [[nodiscard]] Stereo render (int count, std::span<const ModulatedParam> modulated) const
    {
        StereoBuffer out (count);
        std::array<AudioOutput, 1> outs { AudioOutput { out.channels()[0], out.channels()[1] } };
        ProcessContext context;
        context.numSamples = count;
        context.channels = 2;
        context.modulatedParams = modulated;
        context.audioOutputs = outs;
        node->process (context);
        return { out.left(), out.right() };
    }

    std::unique_ptr<Node> node;
};

// A frequency's level in dB in a stretch of a signal, through a Hann window; 0 dB is a sine that reaches 1.
[[nodiscard]] double levelAt (const std::vector<float>& x, double frequency, double from = 0.0, double seconds = 0.5)
{
    const auto start = static_cast<size_t> (from * rate);
    const auto length = static_cast<size_t> (seconds * rate);
    REQUIRE (start + length <= x.size());
    std::complex<double> sum;

    for (size_t n = 0; n < length; ++n)
    {
        const auto angle = juce::MathConstants<double>::twoPi * static_cast<double> (n);
        const auto window = 1.0 - std::cos (angle / static_cast<double> (length));
        sum += window * static_cast<double> (x[start + n]) * std::polar (1.0, -angle * frequency / rate);
    }

    return 20.0 * std::log10 (std::max (2.0 * std::abs (sum) / static_cast<double> (length), 1.0e-9));
}

[[nodiscard]] double rmsOf (const std::vector<float>& x, double from = 0.0)
{
    const auto start = static_cast<size_t> (from * rate);
    double sum = 0.0;

    for (auto n = start; n < x.size(); ++n)
        sum += static_cast<double> (x[n]) * static_cast<double> (x[n]);

    return std::sqrt (sum / static_cast<double> (x.size() - start));
}

[[nodiscard]] double largestStep (const std::vector<float>& x)
{
    double largest = 0.0;

    for (size_t n = 1; n < x.size(); ++n)
        largest = std::max (largest, std::abs (static_cast<double> (x[n]) - static_cast<double> (x[n - 1])));

    return largest;
}

// Settings that move nothing and put every partial in the middle, at full level.
[[nodiscard]] Settings plain (Settings more = {})
{
    more.insert ({ { "level", 0.0 }, { "width", 0.0 } });
    return more;
}
} // namespace

TEST_CASE ("Partials: a plain sum of harmonics", "[partials]")
{
    SECTION ("each is as loud as Tilt says")
    {
        const auto tilt = GENERATE (-12.0, -6.0, 0.0);
        const auto sound = Rig (plain ({ { "partials", 8.0 }, { "tilt", tilt } })).play (0.6);
        const auto first = levelAt (sound.left, middleC);

        for (int k = 2; k <= 8; ++k)
            CHECK_THAT (levelAt (sound.left, middleC * k) - first, WithinAbs (tilt * std::log2 (k), 0.05));

        CHECK (levelAt (sound.left, middleC * 9) < -70.0);
    }

    SECTION ("a single one is a sine that reaches 1")
    {
        const auto sound = Rig (plain ({ { "partials", 1.0 } })).play (0.6);
        CHECK_THAT (levelAt (sound.left, middleC), WithinAbs (0.0, 0.02));
        CHECK_THAT (rmsOf (sound.left), WithinRel (std::sqrt (0.5), 0.01));
    }

    SECTION ("the loudness stays, whatever the shape")
    {
        for (const auto& settings :
             { Settings { { "partials", 64.0 }, { "pitch", -24.0 } }, Settings { { "tilt", 0.0 } },
               Settings { { "oddEven", -100.0 } }, Settings { { "comb", 100.0 }, { "tilt", 0.0 } } })
            CHECK_THAT (rmsOf (Rig (plain (settings)).play (1.0).left), WithinRel (std::sqrt (0.5), 0.02));
    }
}

TEST_CASE ("Partials: what the shaping controls do", "[partials]")
{
    const auto levels = [] (const Settings& settings)
    {
        const auto sound = Rig (plain (settings)).play (0.6);
        std::array<double, 9> found {};

        for (size_t k = 1; k < found.size(); ++k)
            found[k] = levelAt (sound.left, middleC * static_cast<double> (k));

        return found;
    };

    SECTION ("Odd/Even takes away one kind and keeps the first")
    {
        const auto odd = levels ({ { "partials", 8.0 }, { "oddEven", -100.0 } });
        const auto even = levels ({ { "partials", 8.0 }, { "oddEven", 100.0 } });
        CHECK (odd[2] < -70.0);
        CHECK (odd[4] < -70.0);
        CHECK (odd[3] > -20.0);
        CHECK (even[1] > -10.0);
        CHECK (even[3] < -70.0);
        CHECK (even[4] > -20.0);
    }

    SECTION ("the comb takes away those between its teeth, and Shift moves it")
    {
        const Settings comb { { "partials", 8.0 }, { "tilt", 0.0 }, { "comb", 100.0 }, { "combSpacing", 4.0 } };
        const auto still = levels (comb);
        CHECK (still[1] > -10.0);
        CHECK (still[3] < -70.0);
        CHECK (still[5] > -10.0);
        CHECK (still[7] < -70.0);
        auto shifted = comb;
        shifted["combShift"] = 50.0;
        const auto moved = levels (shifted);
        CHECK (moved[1] < -70.0);
        CHECK (moved[3] > -10.0);

        // A whole turn is where it began, so a saw LFO moves it on for ever.
        shifted["combShift"] = 100.0;
        const auto around = levels (shifted);

        for (size_t k = 1; k < around.size(); ++k)
            if (k != 3 && k != 7)
                CHECK_THAT (around[k], WithinAbs (still[k], 0.05));
    }

    SECTION ("Stretch moves the upper ones and leaves the note")
    {
        const auto sound = Rig (plain ({ { "partials", 4.0 }, { "stretch", 10.0 } })).play (0.6);
        const auto exponent = std::exp2 (0.1);
        CHECK (levelAt (sound.left, middleC) > -3.0);

        for (int k = 2; k <= 4; ++k)
        {
            CHECK (levelAt (sound.left, middleC * std::pow (k, exponent)) > -15.0);
            CHECK (levelAt (sound.left, middleC * k) < -45.0);
        }
    }

    SECTION ("Width spreads them, but for the first, and keeps their power")
    {
        const auto sound =
            Rig ({ { "partials", 8.0 }, { "tilt", 0.0 }, { "level", 0.0 }, { "width", 100.0 } }).play (0.6);
        CHECK_THAT (levelAt (sound.left, middleC) - levelAt (sound.right, middleC), WithinAbs (0.0, 0.02));
        auto apart = 0.0;

        for (int k = 2; k <= 8; ++k)
        {
            const auto left = levelAt (sound.left, middleC * k);
            const auto right = levelAt (sound.right, middleC * k);
            apart += std::abs (left - right);
            CHECK_THAT (std::pow (10.0, left / 10.0) + std::pow (10.0, right / 10.0), WithinRel (2.0 / 8.0, 0.02));
        }

        CHECK (apart / 7.0 > 3.0);
    }

    SECTION ("those too high to hear are left out")
    {
        const auto sound = Rig (plain ({ { "partials", 64.0 }, { "tilt", 0.0 }, { "pitch", 36.0 } })).play (0.6);

        for (int k = 10; k <= 64; ++k)
        {
            // Where it would come back, mirrored at half the sample rate.
            const auto at = std::fmod (middleC * 8.0 * k, rate);
            CHECK (levelAt (sound.left, at > rate / 2.0 ? rate - at : at) < -60.0);
        }
    }
}

TEST_CASE ("Partials: the upper ones come later and die sooner", "[partials]")
{
    SECTION ("Fall takes so many dB a second for each octave")
    {
        const auto sound = Rig (plain ({ { "partials", 8.0 }, { "fall", 12.0 } })).play (2.0);

        for (const auto& [k, octaves] : { std::pair { 1, 0.0 }, std::pair { 2, 1.0 }, std::pair { 8, 3.0 } })
        {
            const auto lost = levelAt (sound.left, middleC * k, 0.2, 0.2) - levelAt (sound.left, middleC * k, 1.2, 0.2);
            CHECK_THAT (lost, WithinAbs (12.0 * octaves, 0.3));
        }
    }

    SECTION ("Rise lets them in from the lowest up")
    {
        const auto sound = Rig (plain ({ { "partials", 32.0 }, { "tilt", 0.0 }, { "riseMs", 1200.0 } })).play (2.0);
        const auto after = [&sound] (int k, double seconds) { return levelAt (sound.left, middleC * k, seconds, 0.1); };

        // An octave comes in every 200 ms: the second partial by 0.2 s, the 32nd between 0.8 and 1 s.
        CHECK_THAT (after (1, 0.0) - after (1, 1.5), WithinAbs (0.0, 0.1));
        CHECK_THAT (after (2, 0.25) - after (2, 1.5), WithinAbs (0.0, 0.1));
        CHECK (after (32, 0.65) < -60.0);
        CHECK (after (32, 1.1) > -20.0);
    }

    SECTION ("both begin again with a note")
    {
        const Rig rig (plain ({ { "fall", 60.0 }, { "riseMs", 200.0 } }));
        const auto first = rig.play (1.0);
        (*rig.node).reset();
        CHECK (rig.play (1.0).left == first.left);
    }
}

TEST_CASE ("Partials: each drifts by itself", "[partials]")
{
    SECTION ("in level, without the loudness going far")
    {
        const auto sound =
            Rig (plain ({ { "partials", 16.0 }, { "tilt", 0.0 }, { "levelDrift", 80.0 }, { "driftRate", 2.0 } }))
                .play (4.0);
        std::vector<double> swings;

        for (int k = 1; k <= 16; ++k)
        {
            auto low = 100.0;
            auto high = -100.0;

            for (int i = 0; i < 30; ++i)
            {
                const auto level = levelAt (sound.left, middleC * k, 0.125 * i, 0.125);
                low = std::min (low, level);
                high = std::max (high, level);
            }

            swings.push_back (high - low);
        }

        CHECK (std::ranges::min (swings) > 3.0);
        CHECK_THAT (20.0 * std::log10 (rmsOf (sound.left) / std::sqrt (0.5)), WithinAbs (0.0, 2.0));
    }

    SECTION ("in pitch, but for the first")
    {
        const auto sound =
            Rig (plain ({ { "partials", 8.0 }, { "tilt", 0.0 }, { "pitchDrift", 50.0 }, { "driftRate", 1.0 } }))
                .play (4.0);
        const auto still = Rig (plain ({ { "partials", 8.0 }, { "tilt", 0.0 } })).play (4.0);
        CHECK_THAT (levelAt (sound.left, middleC, 0.0, 4.0), WithinAbs (levelAt (still.left, middleC, 0.0, 4.0), 0.05));

        for (int k = 2; k <= 8; ++k)
            CHECK (levelAt (sound.left, middleC * k, 0.0, 4.0) < levelAt (still.left, middleC * k, 0.0, 4.0) - 6.0);
    }

    SECTION ("the same on every play, unless New per play")
    {
        const Settings drifting { { "levelDrift", 80.0 }, { "pitchDrift", 20.0 }, { "driftRate", 5.0 } };
        const auto first = Rig (drifting).play (0.5);
        CHECK (Rig (drifting).play (0.5).left == first.left);

        // However the time is cut into blocks.
        const auto cut = Rig (drifting).play (0.5, 77);
        auto apart = 0.0;

        for (size_t n = 0; n < first.left.size(); ++n)
            apart =
                std::max (apart, std::abs (static_cast<double> (first.left[n]) - static_cast<double> (cut.left[n])));

        CHECK (apart < 1.0e-5);

        auto other = drifting;
        other["seed"] = 1.0;
        CHECK (Rig (other).play (0.5).left != first.left);
        other = drifting;
        other["newPerPlay"] = 1.0;
        CHECK (Rig (other).play (0.5).left != first.left);
    }
}

TEST_CASE ("Partials: moving the controls doesn't click", "[partials]")
{
    const Settings settings { { "partials", 24.0 }, { "tilt", -6.0 }, { "level", 0.0 }, { "pitch", -12.0 } };
    const auto still = largestStep (Rig (settings).play (1.0).left);
    const auto wave = [] (double seconds, double centre, double size)
    { return centre + size * std::sin (juce::MathConstants<double>::twoPi * 3.0 * seconds); };

    for (const auto& [param, centre, size] :
         { std::tuple { "pitch", -12.0, 1.0 }, std::tuple { "oddEven", 0.0, 100.0 }, std::tuple { "stretch", 0.0, 5.0 },
           std::tuple { "comb", 50.0, 50.0 }, std::tuple { "combShift", 0.0, 100.0 },
           std::tuple { "width", 50.0, 50.0 } })
    {
        INFO (param);
        const auto sound = Rig (settings).play (1.0, param, [&, middle = centre, reach = size] (double seconds)
                                                { return wave (seconds, middle, reach); });
        CHECK (largestStep (sound.left) < 2.0 * still);
    }
}

TEST_CASE ("Partials: their number can change while they play", "[partials]")
{
    const Rig rig (plain ({ { "partials", 40.0 }, { "tilt", 0.0 } }));
    const auto many = rig.play (0.5);
    CHECK (levelAt (many.left, middleC * 30) > -20.0);
    rig.set ("partials", 6.0);
    const auto few = rig.play (0.5);
    CHECK (largestStep (few.left) <= largestStep (many.left));
    CHECK (levelAt (few.left, middleC * 30, 0.1, 0.3) < -70.0);
    CHECK (levelAt (few.left, middleC * 6, 0.1, 0.3) > -10.0);
    rig.set ("partials", 40.0);
    CHECK (levelAt (rig.play (0.5).left, middleC * 30, 0.1, 0.3) > -20.0);
}

TEST_CASE ("Partials: a long note stays in tune and as loud", "[partials]")
{
    const Rig rig (plain ({ { "partials", 4.0 } }));
    const auto sound = rig.play (60.0);
    CHECK_THAT (levelAt (sound.left, middleC, 59.0, 1.0), WithinAbs (levelAt (sound.left, middleC, 0.0, 1.0), 0.01));
}

TEST_CASE ("Partials: bypassed it is silent, and it never allocates", "[partials][realtime]")
{
    const Rig rig ({ { "partials", 64.0 },
                     { "pitch", -24.0 },
                     { "levelDrift", 50.0 },
                     { "pitchDrift", 20.0 },
                     { "comb", 50.0 },
                     { "fall", 5.0 },
                     { "riseMs", 500.0 },
                     { "newPerPlay", 1.0 } });
    StereoBuffer out (blockLength);
    std::array<AudioOutput, 1> outs { AudioOutput { out.channels()[0], out.channels()[1] } };
    ProcessContext context;
    context.numSamples = blockLength;
    context.channels = 2;
    context.audioOutputs = outs;

    const auto before = allocationViolationCount();

    {
        const ScopedNoAllocation realtime;

        for (int i = 0; i < 100; ++i)
        {
            if (i == 50)
                (*rig.node).reset();

            rig.node->process (context);
        }
    }

    CHECK (allocationViolationCount() == before);
    CHECK (rmsOf (out.left()) > 0.01);
    GraphNode model;
    model.type = nodetype::partials;
    model.bypassed = true;
    rig.node->configure (model);
    CHECK (rmsOf (rig.play (0.1).left) == 0.0);
}

TEST_CASE ("Partials: the panel draws what is played", "[partials]")
{
    CHECK (nodetype::allowedInVoiceGraph (nodetype::partials));
    const Settings settings { { "partials", 12.0 }, { "tilt", -4.0 },       { "stretch", 6.0 },
                              { "comb", 60.0 },     { "combSpacing", 5.0 }, { "pitch", 5.0 } };
    const auto drawn = oscillatorPartials (settings, rate);
    REQUIRE (drawn.size() == 12);
    const auto sound = Rig (plain (settings)).play (1.1);

    for (const auto& partial : drawn)
        CHECK_THAT (levelAt (sound.left, partial.frequency, 0.0, 1.0), WithinAbs (partial.levelDb, 0.1));

    const auto falling = oscillatorPartials ({ { "fall", 10.0 } }, rate);
    CHECK (falling[0].decaySeconds > 1.0e5);
    CHECK_THAT (falling[3].decaySeconds, WithinRel (3.0, 1.0e-4));

    const auto response = effectResponse (nodetype::partials, { { "partials", 5.0 } }, rate);
    CHECK (response["x"].size() == 5);
    CHECK (response["decays"].size() == 5);
}
