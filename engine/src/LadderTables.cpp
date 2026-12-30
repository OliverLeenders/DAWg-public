#include "dawg/LadderTables.h"

#include "SolveInParts.h"
#include "dawg/Wavetable.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

// The ladder wavetables (docs/design/analog-tables.md).
//
// Each of a ladder's four stages is a capacitor between two pairs of transistors. A pair passes on tanh of the voltage
// across it, so each capacitor charges by what the pair below lets in less what its own lets out:
//
//     y1' = w (tanh (x - k y4) - tanh y1),   yn' = w (tanh yn-1 - tanh yn)
//
// with voltages in units of twice the thermal voltage and w the cutoff. With a quiet input that is four one-pole
// low-passes in a loop, 1 / ((1 + s / w)^4 + k). The equations are solved in the time of one cycle, over and over, until
// a cycle repeats the one before.

namespace dawg::wavetable
{

namespace
{
constexpr double lowestCutoff = 2.0;
constexpr double highestCutoff = 100.0;

// The share of the cycle in which the measured saw rises, at 110 Hz.
constexpr double sawRise = 0.99;

// A cycle repeats the last when they differ by less than this share of its power. A strongly resonant ladder with a low
// cutoff takes the most cycles to get there.
constexpr double settled = 1.0e-10;
constexpr int mostCycles = 200;

using Stages = std::array<double, 4>;

class Ladder
{
public:
    Ladder (const LadderSettings& settings, int steps)
        : m_resonance (settings.resonance),
          m_steps (static_cast<size_t> (steps)),
          m_input (2 * m_steps + 1)
    {
        for (size_t i = 0; i < m_input.size(); ++i)
            m_input[i] = settings.drive
                         * analogSaw (static_cast<double> (i % (2 * m_steps)) / static_cast<double> (2 * m_steps));
    }

    // Solves until the cycle repeats, from where the last solution left the capacitors.
    void solve (double cutoff, std::vector<double>& cycle)
    {
        cycle.assign (m_steps, 0.0);

        for (int n = 0; n < mostCycles; ++n)
        {
            auto change = 0.0;
            auto power = 0.0;

            for (size_t i = 0; i < m_steps; ++i)
            {
                const auto y = m_stages[3];
                change += (y - cycle[i]) * (y - cycle[i]);
                power += y * y;
                cycle[i] = y;
                step (2.0 * std::numbers::pi * cutoff / static_cast<double> (m_steps), i);
            }

            if (change <= settled * power)
                break;
        }
    }

private:
    [[nodiscard]] Stages slope (const Stages& y, double input) const noexcept
    {
        const std::array out { std::tanh (y[0]), std::tanh (y[1]), std::tanh (y[2]), std::tanh (y[3]) };
        return { std::tanh (input - m_resonance * y[3]) - out[0], out[0] - out[1], out[1] - out[2], out[2] - out[3] };
    }

    // One Runge-Kutta step of the fourth order. The input is known halfway through a step too.
    void step (double size, size_t i) noexcept
    {
        const auto moved = [this] (const Stages& by, double amount)
        {
            auto y = m_stages;

            for (size_t s = 0; s < y.size(); ++s)
                y[s] += amount * by[s];

            return y;
        };

        const auto a = slope (m_stages, m_input[2 * i]);
        const auto b = slope (moved (a, 0.5 * size), m_input[2 * i + 1]);
        const auto c = slope (moved (b, 0.5 * size), m_input[2 * i + 1]);
        const auto d = slope (moved (c, size), m_input[2 * i + 2]);

        for (size_t s = 0; s < m_stages.size(); ++s)
            m_stages[s] += size / 6.0 * (a[s] + 2.0 * (b[s] + c[s]) + d[s]);
    }

    double m_resonance;
    size_t m_steps;
    std::vector<double> m_input; // the saw at every half step
    Stages m_stages {};
};
} // namespace

double analogSaw (double phase) noexcept
{
    return phase < sawRise ? -std::cos (std::numbers::pi * phase / sawRise)
                           : std::cos (std::numbers::pi * (phase - sawRise) / (1.0 - sawRise));
}

std::vector<double> ladderCycle (double cutoff, const LadderSettings& settings, int steps)
{
    std::vector<double> cycle;
    Ladder (settings, steps).solve (cutoff, cycle);
    return cycle;
}

std::vector<float> ladderCycles (int frames, const LadderSettings& settings)
{
    const auto count = static_cast<size_t> (std::max (frames, 1));
    std::vector<float> cycles (count * static_cast<size_t> (frameLength));

    // Each part starts with the ladder at rest, so the result doesn't depend on how the threads run.
    const auto solvePart = [&] (size_t first, size_t last)
    {
        std::vector<double> cycle;
        Ladder ladder { settings, frameLength };

        for (auto frame = first; frame < last; ++frame)
        {
            const auto position = static_cast<double> (frame) / static_cast<double> (std::max<size_t> (count - 1, 1));
            ladder.solve (lowestCutoff * std::pow (highestCutoff / lowestCutoff, position), cycle);
            std::ranges::transform (cycle, cycles.begin() + static_cast<std::ptrdiff_t> (frame * cycle.size()),
                                    [] (double value) { return static_cast<float> (value); });
        }
    };

    solveInParts (count, solvePart);
    return cycles;
}

} // namespace dawg::wavetable
