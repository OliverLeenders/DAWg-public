#include "dawg/CycleCutter.h"

#include "dawg/Wavetable.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <optional>
#include <span>

// A held note cut at each of its cycles (docs/design/analog-tables.md, AT7).
//
// The period comes from the audio's likeness to itself a lag later: 1 where it repeats exactly, by McLeod and Wyvill's
// normalisation. The note's period is the median over the recording, and each place then looks for its own near that, so one
// that is misheard an octave off doesn't get into the table.

namespace dawg::wavetable
{

namespace
{
constexpr double lowestPitch = 20.0;
constexpr double highestPitch = 2000.0;

// How alike two cycles in a row have to be. Noise is below 0.3.
constexpr double leastLikeness = 0.7;

// The first peak that is nearly as high as the highest is the period; the others are its multiples. A filter that rings on
// one harmonic makes peaks of nine tenths and more at that harmonic's own period.
constexpr double firstPeakShare = 0.97;

// A place's period lies within about six semitones of the note's.
constexpr double widestDrift = 1.4;

// Without this share of the places the recording has no one pitch.
constexpr double leastPitched = 0.25;

// Places this much quieter than the loudest are left out: brought up, they would be mostly noise.
constexpr double quietest = 0.01; // -40 dB

constexpr auto length = static_cast<size_t> (frameLength);

using Audio = std::span<const float>;

[[nodiscard]] double sampleAt (Audio audio, std::ptrdiff_t index) noexcept
{
    return index >= 0 && index < std::ssize (audio) ? static_cast<double> (audio[static_cast<size_t> (index)]) : 0.0;
}

// The height and place of the top of a parabola through a peak and its neighbours, the place relative to the peak's.
struct Top
{
    double offset = 0.0;
    double height = 0.0;
};

[[nodiscard]] Top topOf (double before, double peak, double after) noexcept
{
    const auto bend = before - 2.0 * peak + after;

    if (bend >= 0.0)
        return { 0.0, peak };

    const auto offset = std::clamp (0.5 * (before - after) / bend, -0.5, 0.5);
    return { offset, peak - 0.25 * (before - after) * offset };
}

// How alike the audio around a place is to itself, at every lag up to the longest period.
class Likeness
{
public:
    explicit Likeness (double sampleRate)
        : m_shortest (std::max<size_t> (2, static_cast<size_t> (sampleRate / highestPitch))),
          m_longest (static_cast<size_t> (std::ceil (sampleRate / lowestPitch))),
          m_window (2 * m_longest),
          m_order (static_cast<int> (std::ceil (std::log2 (static_cast<double> (m_window + m_longest + 1))))),
          m_fft (m_order),
          m_data (size_t { 2 } << m_order),
          m_values (m_longest + 1)
    {
    }

    void measure (Audio audio, double place)
    {
        const auto start =
            static_cast<std::ptrdiff_t> (std::llround (place)) - static_cast<std::ptrdiff_t> (m_window / 2);
        auto mean = 0.0;

        for (size_t i = 0; i < m_window; ++i)
            mean += sampleAt (audio, start + static_cast<std::ptrdiff_t> (i));

        mean /= static_cast<double> (m_window);
        std::ranges::fill (m_data, 0.0f);

        for (size_t i = 0; i < m_window; ++i)
            m_data[i] = static_cast<float> (sampleAt (audio, start + static_cast<std::ptrdiff_t> (i)) - mean);

        // Twice the energy of what overlaps at a lag. It loses a sample at each end with every step.
        auto energy = 0.0;

        for (size_t i = 0; i < m_window; ++i)
            energy += 2.0 * square (m_data[i]);

        const auto total = energy;
        std::vector<double> energies (m_values.size());

        for (size_t lag = 0; lag < energies.size(); ++lag)
        {
            energies[lag] = energy;
            energy -= square (m_data[lag]) + square (m_data[m_window - 1 - lag]);
        }

        m_fft.performRealOnlyForwardTransform (m_data.data(), true);

        for (size_t k = 0; k < m_data.size() / 4 + 1; ++k)
        {
            m_data[2 * k] = static_cast<float> (square (m_data[2 * k]) + square (m_data[2 * k + 1]));
            m_data[2 * k + 1] = 0.0f;
        }

        m_fft.performRealOnlyInverseTransform (m_data.data());

        for (size_t lag = 0; lag < m_values.size(); ++lag)
            m_values[lag] = energies[lag] > 1.0e-9 * total && total > 0.0
                                ? 2.0 * static_cast<double> (m_data[lag]) / energies[lag]
                                : 0.0;
    }

    // The period at the place, or nothing if it has none.
    [[nodiscard]] std::optional<double> period() const
    {
        // Lag 0 is alike by nature, and so is what lies on the way down from it.
        size_t from = 1;

        while (from < m_longest && m_values[from] > 0.0)
            ++from;

        const auto highest = highestPeak (std::max (from, m_shortest), m_longest);

        if (! highest.has_value() || m_values[*highest] < leastLikeness)
            return std::nullopt;

        for (auto lag = std::max (from, m_shortest); lag <= *highest; ++lag)
            if (isPeak (lag) && m_values[lag] >= firstPeakShare * m_values[*highest])
                return refined (lag);

        return refined (*highest);
    }

    // The most likely period near another one.
    [[nodiscard]] std::optional<double> periodNear (double other) const
    {
        const auto from = std::max (m_shortest, static_cast<size_t> (other / widestDrift));
        const auto to = std::min (m_longest, static_cast<size_t> (other * widestDrift));
        const auto best = highestPeak (from, to);

        if (! best.has_value() || m_values[*best] < leastLikeness)
            return std::nullopt;

        return refined (*best);
    }

private:
    [[nodiscard]] static double square (float value) noexcept
    {
        return static_cast<double> (value) * static_cast<double> (value);
    }

    [[nodiscard]] bool isPeak (size_t lag) const noexcept
    {
        return lag > 0 && lag < m_longest && m_values[lag] > 0.0 && m_values[lag] >= m_values[lag - 1]
               && m_values[lag] > m_values[lag + 1];
    }

    [[nodiscard]] std::optional<size_t> highestPeak (size_t from, size_t to) const noexcept
    {
        std::optional<size_t> best;

        for (auto lag = from; lag <= to; ++lag)
            if (isPeak (lag) && (! best.has_value() || m_values[lag] > m_values[*best]))
                best = lag;

        return best;
    }

    [[nodiscard]] double refined (size_t lag) const noexcept
    {
        return static_cast<double> (lag) + topOf (m_values[lag - 1], m_values[lag], m_values[lag + 1]).offset;
    }

    size_t m_shortest;
    size_t m_longest;
    size_t m_window;
    int m_order;
    juce::dsp::FFT m_fft;
    std::vector<float> m_data;
    std::vector<double> m_values;
};

// The period right at a place: the lag at which one and a half cycles before it are most like those after it. The first
// measurement looks at a longer stretch, over which the pitch may move.
[[nodiscard]] double periodAt (Audio audio, double place, double roughly)
{
    const auto reach = std::max (2, static_cast<int> (0.03 * roughly));
    const auto middle = static_cast<int> (std::lround (roughly));
    const auto count = static_cast<std::ptrdiff_t> (1.5 * roughly);
    std::vector<double> likeness;

    for (auto lag = middle - reach - 1; lag <= middle + reach + 1; ++lag)
    {
        const auto start = static_cast<std::ptrdiff_t> (std::llround (place)) - (count + lag) / 2;
        auto product = 0.0;
        auto energy = 0.0;

        for (std::ptrdiff_t i = 0; i < count; ++i)
        {
            const auto a = sampleAt (audio, start + i);
            const auto b = sampleAt (audio, start + i + lag);
            product += 2.0 * a * b;
            energy += a * a + b * b;
        }

        likeness.push_back (energy > 0.0 ? product / energy : 0.0);
    }

    const auto best = std::max_element (likeness.begin() + 1, likeness.end() - 1);
    return middle - reach - 1 + static_cast<double> (best - likeness.begin())
           + topOf (*(best - 1), *best, *(best + 1)).offset;
}

// The audio between its samples, by a windowed sinc.
[[nodiscard]] double between (Audio audio, double at) noexcept
{
    constexpr int side = 16;
    const auto first = static_cast<std::ptrdiff_t> (std::floor (at));
    const auto fraction = at - static_cast<double> (first);

    if (fraction < 1.0e-9)
        return sampleAt (audio, first);

    // The window's angle at each sample, turned by the fraction below.
    static const auto turns = []
    {
        std::array<std::complex<double>, size_t { 2 } * side> table;

        for (int i = 0; i < 2 * side; ++i)
            table[static_cast<size_t> (i)] = std::polar (1.0, std::numbers::pi * (1 - side + i) / side);

        return table;
    }();

    // sin (pi (x - n)) only changes its sign from one sample to the next.
    const auto sine = std::sin (std::numbers::pi * fraction) / std::numbers::pi;
    const auto turned = std::polar (1.0, std::numbers::pi * fraction / side);
    auto sum = 0.0;

    for (int n = 1 - side; n <= side; ++n)
    {
        const auto x = fraction - n;
        const auto& turn = turns[static_cast<size_t> (n + side - 1)];
        const auto window = 0.5 + 0.5 * (turned.real() * turn.real() + turned.imag() * turn.imag());
        sum += (n % 2 == 0 ? sine : -sine) / x * window * sampleAt (audio, first + n);
    }

    return sum;
}

// The cycle around a place. It fades from what follows the place to what came one cycle before, so its end leads into its
// start even if the two cycles differ.
[[nodiscard]] std::vector<float> cycleAt (Audio audio, double place, double period)
{
    std::vector<float> cycle (length);

    for (size_t i = 0; i < length; ++i)
    {
        const auto phase = static_cast<double> (i) / static_cast<double> (length);
        const auto after = 0.5 + 0.5 * std::cos (std::numbers::pi * phase);
        cycle[i] = static_cast<float> (after * between (audio, place + phase * period)
                                       + (1.0 - after) * between (audio, place + (phase - 1.0) * period));
    }

    return cycle;
}

// Takes out the offset and brings a cycle to an RMS level of 1. Returns the level it had.
double even (std::vector<float>& cycle)
{
    auto sum = 0.0;

    for (const auto value : cycle)
        sum += static_cast<double> (value);

    const auto offset = sum / static_cast<double> (length);
    auto power = 0.0;

    for (const auto value : cycle)
        power += (static_cast<double> (value) - offset) * (static_cast<double> (value) - offset);

    const auto level = std::sqrt (power / static_cast<double> (length));
    const auto gain = 1.0 / std::max (level, 1.0e-10);

    for (auto& value : cycle)
        value = static_cast<float> (gain * (static_cast<double> (value) - offset));

    return level;
}

// Turns cycles to lie on the one before.
class Aligner
{
public:
    Aligner()
        : m_fft (static_cast<int> (std::lround (std::log2 (frameLength)))),
          m_last (2 * length),
          m_data (2 * length)
    {
        // The first cycle's fundamental starts as a sine does.
        m_last[3] = -1.0f;
    }

    void turn (std::vector<float>& cycle)
    {
        std::ranges::fill (m_data, 0.0f);
        std::ranges::copy (cycle, m_data.begin());
        m_fft.performRealOnlyForwardTransform (m_data.data(), true);

        // How alike the two are with this cycle read from each of its samples: a correlation.
        for (size_t k = 0; k <= length / 2; ++k)
        {
            const std::complex here { m_data[2 * k], m_data[2 * k + 1] };
            const std::complex last { m_last[2 * k], m_last[2 * k + 1] };
            const auto product = here * std::conj (last);
            m_data[2 * k] = product.real();
            m_data[2 * k + 1] = product.imag();
        }

        m_fft.performRealOnlyInverseTransform (m_data.data());
        const auto best = std::max_element (m_data.begin(), m_data.begin() + frameLength) - m_data.begin();
        std::ranges::rotate (cycle, cycle.begin() + best);

        std::ranges::fill (m_last, 0.0f);
        std::ranges::copy (cycle, m_last.begin());
        m_fft.performRealOnlyForwardTransform (m_last.data(), true);
    }

private:
    juce::dsp::FFT m_fft;
    std::vector<float> m_last; // the last cycle's harmonics
    std::vector<float> m_data;
};

// The recording's level over about a cycle of the lowest note, in steps of the same length.
struct Levels
{
    size_t step = 1;
    std::vector<double> power;
    double loudest = 0.0;

    Levels (Audio audio, double sampleRate)
        : step (static_cast<size_t> (std::ceil (sampleRate / lowestPitch)))
    {
        for (size_t from = 0; from < audio.size(); from += step)
        {
            const auto part = audio.subspan (from, std::min (step, audio.size() - from));
            auto sum = 0.0;

            for (const auto value : part)
                sum += static_cast<double> (value) * static_cast<double> (value);

            power.push_back (sum / static_cast<double> (step));
        }

        loudest = power.empty() ? 0.0 : std::ranges::max (power);
    }

    [[nodiscard]] bool isLoud (double value) const noexcept
    {
        return value > quietest * quietest * loudest && value > 0.0;
    }

    [[nodiscard]] bool loudAt (size_t index) const noexcept { return isLoud (power[index]); }
};

[[nodiscard]] double medianOf (std::vector<double> values)
{
    const auto middle = values.begin() + std::ssize (values) / 2;
    std::ranges::nth_element (values, middle);
    return *middle;
}

// `count` places evenly from one to another.
[[nodiscard]] std::vector<double> placesBetween (double from, double to, size_t count)
{
    std::vector<double> places (count);

    for (size_t i = 0; i < count; ++i)
        places[i] = count > 1 ? std::lerp (from, to, static_cast<double> (i) / static_cast<double> (count - 1))
                              : 0.5 * (from + to);

    return places;
}
} // namespace

std::vector<float> cutAtCycles (std::span<const float> audio, double sampleRate)
{
    if (audio.empty() || ! (sampleRate > 2.0 * highestPitch))
        return {};

    const Levels levels (audio, sampleRate);
    size_t first = 0;
    auto last = levels.power.size();

    while (first < last && ! levels.loudAt (first))
        ++first;

    while (last > first && ! levels.loudAt (last - 1))
        --last;

    if (first == last)
        return {};

    const auto start = static_cast<double> (first * levels.step);
    const auto end = static_cast<double> (std::min (last * levels.step, audio.size()));

    // The note's period, from places all through it.
    constexpr size_t mostPlaces = 100;
    Likeness likeness (sampleRate);
    std::vector<double> periods;
    const auto tried = std::clamp<size_t> (last - first, 1, mostPlaces);

    for (const auto place : placesBetween (start, end, tried + 2))
    {
        likeness.measure (audio, place);

        if (const auto period = likeness.period(); period.has_value())
            periods.push_back (*period);
    }

    if (static_cast<double> (periods.size()) < leastPitched * static_cast<double> (tried))
        return {};

    const auto usual = medianOf (periods);

    // A cycle is made from what lies a period to each side of its place.
    const auto count = static_cast<size_t> (std::max ((end - start) / usual - 1.0, 0.0));

    if (count == 0)
        return {};

    std::vector<float> cycles;
    Aligner aligner;

    for (const auto place :
         placesBetween (start + usual, end - usual, std::min (count, static_cast<size_t> (maxFrames))))
    {
        likeness.measure (audio, place);
        const auto near = likeness.periodNear (usual);

        if (! near.has_value())
            continue;

        auto cycle = cycleAt (audio, place, periodAt (audio, place, *near));

        if (const auto level = even (cycle); ! levels.isLoud (level * level))
            continue;

        aligner.turn (cycle);
        cycles.insert (cycles.end(), cycle.begin(), cycle.end());
    }

    return cycles;
}

} // namespace dawg::wavetable
