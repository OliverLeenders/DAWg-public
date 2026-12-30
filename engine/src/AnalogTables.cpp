#include "dawg/AnalogTables.h"

#include "SolveInParts.h"
#include "dawg/LadderTables.h"
#include "dawg/Wavetable.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>

// The analog wave tables (docs/design/analog-tables.md, section 4). In all of them but Folded sine the saw falls back at the
// start of the cycle, so their fundamentals agree and tables can be layered.

namespace dawg::wavetable
{

namespace
{
constexpr double twoPi = 2.0 * std::numbers::pi;

[[nodiscard]] double positionOf (size_t frame, size_t frames) noexcept
{
    return static_cast<double> (frame) / static_cast<double> (std::max<size_t> (frames - 1, 1));
}

enum class Level
{
    even,    // every cycle at an RMS level of 1
    asSolved // as the circuit makes it
};

// Writes a cycle without its offset.
void store (std::span<const double> cycle, Level level, std::span<float> out)
{
    auto sum = 0.0;

    for (const auto value : cycle)
        sum += value;

    const auto offset = sum / static_cast<double> (cycle.size());
    auto power = 0.0;

    for (const auto value : cycle)
        power += (value - offset) * (value - offset);

    const auto gain =
        level == Level::even ? 1.0 / std::sqrt (std::max (power / static_cast<double> (cycle.size()), 1.0e-20)) : 1.0;
    std::ranges::transform (cycle, out.begin(),
                            [=] (double value) { return static_cast<float> (gain * (value - offset)); });
}

// The table of cycles that shape (position, cycle) fills in. Each part of the frames gets a copy of it as it is here.
template <typename Shape>
[[nodiscard]] std::vector<float> tableOf (int frames, Level level, const Shape& shape)
{
    constexpr auto length = static_cast<size_t> (frameLength);
    const auto count = static_cast<size_t> (std::max (frames, 1));
    std::vector<float> cycles (count * length);

    solveInParts (count,
                  [&] (size_t first, size_t last)
                  {
                      auto solve = shape;
                      std::vector<double> cycle (length);

                      for (auto frame = first; frame < last; ++frame)
                      {
                          solve (positionOf (frame, count), cycle);
                          store (cycle, level, std::span (cycles).subspan (frame * length, length));
                      }
                  });

    return cycles;
}

template <typename Value>
void fill (std::vector<double>& cycle, Value value)
{
    for (size_t i = 0; i < cycle.size(); ++i)
        cycle[i] = value (static_cast<double> (i) / static_cast<double> (cycle.size()));
}

//==============================================================================
// Analog waves

// How hard the pulse shaper is driven: its edges take one to three hundredths of the cycle.
constexpr double shaperGain = 40.0;
constexpr double widePulse = 0.3;
constexpr double narrowPulse = 0.15;

// The capacitor behind the pulse shaper lets the flat parts sag: its cutoff, as a multiple of the note's frequency.
constexpr double couplingCutoff = 0.06;

// The triangle is the rising saw folded at its middle, so it keeps the saw's bend: a pointed top and a round bottom.
[[nodiscard]] double foldedSaw (double phase) noexcept
{
    return 1.0 - 2.0 * std::abs (std::cos (std::numbers::pi * phase));
}

// A one-pole high-pass over a cycle that repeats for ever.
void couple (std::vector<double>& cycle, double cutoff)
{
    if (cutoff <= 0.0)
        return;

    const auto keep = std::exp (-twoPi * cutoff / static_cast<double> (cycle.size()));
    std::vector<double> out (cycle.size());
    auto y = 0.0;

    // Where the capacitor stands after one cycle from rest gives where it stands when every cycle is the same.
    for (size_t i = 0; i < cycle.size(); ++i)
        y = keep * (y + cycle[i] - cycle[i > 0 ? i - 1 : cycle.size() - 1]);

    y /= 1.0 - std::pow (keep, static_cast<double> (cycle.size()));

    for (size_t i = 0; i < cycle.size(); ++i)
    {
        y = keep * (y + cycle[i] - cycle[i > 0 ? i - 1 : cycle.size() - 1]);
        out[i] = y;
    }

    cycle = std::move (out);
}

// The pulse's share of the cycle: half until `narrowing` passes 0, the wide pulse at 1 and the narrow one at 2.
[[nodiscard]] double pulseWidth (double narrowing) noexcept
{
    if (narrowing <= 0.0)
        return 0.5;

    return narrowing <= 1.0 ? std::lerp (0.5, widePulse, narrowing)
                            : std::lerp (widePulse, narrowPulse, narrowing - 1.0);
}

void analogWave (double position, std::vector<double>& cycle)
{
    const auto place = 5.0 * position;

    // Triangle to shark tooth to saw.
    if (place <= 2.0)
    {
        const auto saw = 0.5 * place;
        fill (cycle, [saw] (double t) { return std::lerp (foldedSaw (t), analogSaw (t), saw); });
        return;
    }

    // The saw against a level, first with little gain and then with all of it: a square. Then the level rises.
    const auto drive = std::min (place - 2.0, 1.0);
    const auto gain = std::max (shaperGain * drive * drive * drive, 1.0e-3);
    const auto width = pulseWidth (place - 3.0);
    const auto level = -std::cos (std::numbers::pi * (1.0 - width));
    fill (cycle, [=] (double t) { return std::tanh (gain * (analogSaw (t) - level)) / std::tanh (gain); });
    couple (cycle, couplingCutoff * drive);
}

//==============================================================================
// Chopped saw

// What is left of each half of the cycle in the last frame.
constexpr double thinnestSlice = 0.1;

// The switch takes 50 microseconds, which is this share of a cycle at C2.
constexpr double switchTime = 0.0033;

void choppedSaw (double position, std::vector<double>& cycle)
{
    const auto open = std::lerp (1.0, thinnestSlice, position);
    fill (cycle,
          [open] (double t)
          {
              const auto half = 2.0 * t - std::floor (2.0 * t);
              const auto closing = std::clamp ((open - half) / (2.0 * switchTime) + 1.0, 0.0, 1.0);
              const auto opening = open < 1.0 ? std::clamp (half / (2.0 * switchTime), 0.0, 1.0) : 1.0;

              // The saw stands on zero, and off is zero.
              return t * std::min (closing, opening);
          });
}

//==============================================================================
// Acid square
//
// The saw goes to a PNP transistor's base through 100 k, with 10 k and 10 nF in a row beside it. The emitter hangs on
// 12 V by 22 k and on ground by 1 uF, the collector on 5.333 V by 10 k. While the saw is high the transistor is shut and
// the collector rests at 5.333 V; as it falls the transistor opens and pulls the collector up to the emitter. The
// emitter's capacitor settles where the current through the transistor makes up for what the 22 k lets in, which moves the
// point where it opens. The transistor is Ebers and Moll's: two diodes and what each passes on to the other.

constexpr double thermalVoltage = 0.02585;
constexpr double saturationCurrent = 1.0e-14;
constexpr double forwardGain = 200.0;
constexpr double reverseGain = 2.0;

constexpr double baseResistor = 100.0e3;
constexpr double edgeResistor = 10.0e3;
constexpr double edgeCapacitor = 10.0e-9;
constexpr double emitterResistor = 22.0e3;
constexpr double emitterCapacitor = 1.0e-6;
constexpr double collectorResistor = 10.0e3;
constexpr double supply = 12.0;
constexpr double collectorSupply = 5.333;

// The saw's top and bottom. The bottom is the synth's; the top is set so that the square's width comes out as published.
constexpr double sawTop = 11.5;
constexpr double sawBottom = 5.5;
constexpr double sawReset = 0.005;

constexpr double lowestNote = 32.703;
constexpr double noteOctaves = 4.0;

class AcidShaper
{
public:
    // Solves until the cycle repeats, from where the last solution left the capacitors.
    void solve (double frequency, std::vector<double>& cycle)
    {
        constexpr int mostCycles = 400;
        constexpr double settled = 2.0e-5; // volts, on the emitter's capacitor
        const auto steps = static_cast<double> (cycle.size());
        m_step = 1.0 / (frequency * steps);

        auto lastChange = 0.0;

        for (int n = 1; n <= mostCycles; ++n)
        {
            const auto before = m_emitterCharge;

            for (size_t i = 0; i < cycle.size(); ++i)
            {
                advance (sawAt (static_cast<double> (i) / steps));
                cycle[i] = m_volts[1];
            }

            const auto change = m_emitterCharge - before;

            if (n > 1 && std::abs (change) < settled)
                break;

            // On a high note the emitter's capacitor needs many cycles, each a like share of what is left. Every third time
            // it goes straight to where that leads.
            const auto share = n % 3 == 0 ? change / lastChange : 0.0;

            if (share > 0.0 && share < 0.98)
                m_emitterCharge += change * share / (1.0 - share);

            lastChange = change;
        }
    }

private:
    using Row = std::array<double, 4>;

    [[nodiscard]] static double sawAt (double phase) noexcept
    {
        return phase < sawReset ? std::lerp (sawBottom, sawTop, phase / sawReset)
                                : std::lerp (sawTop, sawBottom, (phase - sawReset) / (1.0 - sawReset));
    }

    // One implicit Euler step: the voltages at base, collector and emitter at which every node's currents add up to
    // nothing, found by Newton's method.
    void advance (double input) noexcept
    {
        constexpr int mostTries = 60;
        constexpr double longestMove = 0.1;
        constexpr double nearEnough = 1.0e-8;
        const auto edge = 1.0 / (edgeResistor + m_step / edgeCapacitor);

        for (int n = 0; n < mostTries; ++n)
        {
            const auto move = solveRows (rowsAt (input, edge));
            const auto longest = std::max ({ std::abs (move[0]), std::abs (move[1]), std::abs (move[2]) });

            // A diode's current explodes with a long move, so it goes there in short ones.
            const auto scale = longest > longestMove ? longestMove / longest : 1.0;

            for (size_t i = 0; i < m_volts.size(); ++i)
                m_volts[i] += scale * move[i];

            if (longest < nearEnough)
                break;
        }

        m_edgeCharge += (input - m_volts[0] - m_edgeCharge) * edge * m_step / edgeCapacitor;
        m_emitterCharge = m_volts[2];
    }

    // How each node's current changes with the three voltages, and what is left of it now.
    [[nodiscard]] std::array<Row, 3> rowsAt (double input, double edge) const noexcept
    {
        const auto [base, collector, emitter] = m_volts;
        const auto forward = saturationCurrent * std::exp (std::min (emitter - base, 0.9) / thermalVoltage);
        const auto reverse = saturationCurrent * std::exp (std::min (collector - base, 0.9) / thermalVoltage);
        const auto intoBase = (forward - saturationCurrent) / forwardGain + (reverse - saturationCurrent) / reverseGain;
        const auto intoCollector = forward - reverse - (reverse - saturationCurrent) / reverseGain;
        const auto forwardSlope = forward / thermalVoltage;
        const auto reverseSlope = reverse / thermalVoltage;
        const std::array baseSlopes { -forwardSlope / forwardGain - reverseSlope / reverseGain,
                                      reverseSlope / reverseGain, forwardSlope / forwardGain };
        const std::array collectorSlopes { -forwardSlope + reverseSlope + reverseSlope / reverseGain,
                                           -reverseSlope - reverseSlope / reverseGain, forwardSlope };
        const auto held = emitterCapacitor / m_step;

        const auto baseRest = (input - base) / baseResistor + (input - base - m_edgeCharge) * edge + intoBase;
        const auto collectorRest = intoCollector - (collector - collectorSupply) / collectorResistor;
        const auto emitterRest =
            (supply - emitter) / emitterResistor - intoBase - intoCollector - held * (emitter - m_emitterCharge);

        return { { { baseSlopes[0] - 1.0 / baseResistor - edge, baseSlopes[1], baseSlopes[2], -baseRest },
                   { collectorSlopes[0], collectorSlopes[1] - 1.0 / collectorResistor, collectorSlopes[2],
                     -collectorRest },
                   { -baseSlopes[0] - collectorSlopes[0], -baseSlopes[1] - collectorSlopes[1],
                     -baseSlopes[2] - collectorSlopes[2] - 1.0 / emitterResistor - held, -emitterRest } } };
    }

    // Three equations with three unknowns, by elimination.
    [[nodiscard]] static std::array<double, 3> solveRows (std::array<Row, 3> rows) noexcept
    {
        for (size_t r = 0; r < rows.size(); ++r)
        {
            const auto rest = std::span (rows).subspan (r);
            std::swap (rest.front(),
                       *std::ranges::max_element (rest, {}, [r] (const Row& row) { return std::abs (row[r]); }));

            for (size_t below = r + 1; below < rows.size(); ++below)
            {
                const auto share = rows[below][r] / rows[r][r];

                for (size_t c = r; c < rows[r].size(); ++c)
                    rows[below][c] -= share * rows[r][c];
            }
        }

        std::array<double, 3> out {};
        out[2] = rows[2][3] / rows[2][2];
        out[1] = (rows[1][3] - rows[1][2] * out[2]) / rows[1][1];
        out[0] = (rows[0][3] - rows[0][1] * out[1] - rows[0][2] * out[2]) / rows[0][0];
        return out;
    }

    double m_step = 0.0;
    std::array<double, 3> m_volts { 8.0, collectorSupply, 8.0 }; // base, collector, emitter
    double m_edgeCharge = 0.0;
    double m_emitterCharge = 8.0;
};

//==============================================================================
// Folded sine

// Each stage holds a node between two diodes, fed through 33 k, and gives twice that node less its input.
constexpr double foldResistor = 33.0e3;
constexpr double diodeCurrent = 2.52e-9;
constexpr double diodeVoltage = 1.752 * 0.025864;
constexpr int foldStages = 6;

// The sine's peak in the first and last frame, in volts.
constexpr double quietest = 0.15;
constexpr double loudest = 3.9;
} // namespace

std::vector<float> analogWaveCycles (int frames)
{
    return tableOf (frames, Level::even, analogWave);
}

std::vector<float> choppedSawCycles (int frames)
{
    return tableOf (frames, Level::asSolved, choppedSaw);
}

std::vector<double> acidSquareCycle (double frequency, int steps)
{
    std::vector<double> cycle (static_cast<size_t> (steps));
    AcidShaper().solve (frequency, cycle);
    return cycle;
}

std::vector<float> acidSquareCycles (int frames)
{
    return tableOf (frames, Level::even, [shaper = AcidShaper()] (double position, std::vector<double>& cycle) mutable
                    { shaper.solve (lowestNote * std::exp2 (noteOctaves * position), cycle); });
}

double foldStage (double volts) noexcept
{
    // The diode takes u, in units of its own voltage, with u + ln u = this.
    const auto size = std::abs (volts);
    const auto target = size / diodeVoltage + std::log (foldResistor * diodeCurrent / diodeVoltage);
    auto u = target > 1.0 ? target : std::exp (target);

    for (int n = 0; n < 8; ++n)
    {
        const auto next = u * (1.0 + target - std::log (u)) / (1.0 + u);
        const auto near = std::abs (next - u) < 1.0e-10 * u;
        u = next;

        if (near)
            break;
    }

    return std::copysign (1.0, volts) * (size - 2.0 * diodeVoltage * u);
}

std::vector<float> foldedSineCycles (int frames)
{
    return tableOf (frames, Level::even,
                    [] (double position, std::vector<double>& cycle)
                    {
                        const auto peak = std::lerp (quietest, loudest, position);
                        fill (cycle,
                              [peak] (double t)
                              {
                                  auto volts = peak * std::sin (twoPi * t);

                                  for (int stage = 0; stage < foldStages; ++stage)
                                      volts = foldStage (volts);

                                  return volts;
                              });
                    });
}

} // namespace dawg::wavetable
