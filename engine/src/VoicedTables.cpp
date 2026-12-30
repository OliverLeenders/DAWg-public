#include "dawg/VoicedTables.h"

#include "dawg/Vowels.h"
#include "dawg/Wavetable.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>

// The Growl and Vowels wavetables (docs/design/modern-bass.md, MB6).

namespace dawg::wavetable
{

namespace
{
constexpr double twoPi = 2.0 * std::numbers::pi;

// The cycles are worked out at four times the stored length, so what the distortion adds beyond it doesn't fold back.
constexpr int workOrder = 13;
constexpr size_t workLength = size_t { 1 } << workOrder;
constexpr size_t oversampling = workLength / static_cast<size_t> (frameLength);

// A wavetable's formants move with the note. They stand where they should at these notes: C2 for the bass, and about E2 for
// the voice, whose vowels are a low man's.
constexpr double growlNote = 65.406;
constexpr double vowelNote = 82.0;

// One resonance: its centre and width in harmonics, and its gain.
struct Peak
{
    double centre = 1.0;
    double width = 1.0;
    double gain = 1.0;

    [[nodiscard]] double at (double harmonic) const noexcept
    {
        const auto detuned = (harmonic * harmonic - centre * centre) / (harmonic * width);
        return gain / std::sqrt (1.0 + detuned * detuned);
    }
};

// One cycle as it is worked out, and its harmonics.
class Work
{
public:
    Work()
        : m_fft (workOrder),
          m_data (2 * workLength)
    {
    }

    template <typename Shape>
    void fill (Shape shape)
    {
        for (size_t i = 0; i < workLength; ++i)
            m_data[i] = static_cast<float> (shape (static_cast<double> (i) / static_cast<double> (workLength)));
    }

    template <typename Curve>
    void shape (Curve curve)
    {
        for (size_t i = 0; i < workLength; ++i)
            m_data[i] = static_cast<float> (curve (static_cast<double> (m_data[i])));
    }

    // Sine harmonics of these levels, from the fundamental.
    void setHarmonics (std::span<const double> levels)
    {
        std::ranges::fill (m_data, 0.0f);

        for (size_t n = 1; n <= levels.size() && n < workLength / 2; ++n)
            m_data[2 * n + 1] = static_cast<float> (-0.5 * levels[n - 1] * static_cast<double> (workLength));

        m_fft.performRealOnlyInverseTransform (m_data.data());
    }

    // Scales every harmonic by gain (harmonic), keeping its phase, and drops the offset and what a table doesn't store.
    template <typename Gain>
    void filter (Gain gain)
    {
        std::fill (m_data.begin() + static_cast<std::ptrdiff_t> (workLength), m_data.end(), 0.0f);
        m_fft.performRealOnlyForwardTransform (m_data.data(), true);
        m_data[0] = 0.0f;
        m_data[1] = 0.0f;

        for (size_t n = 1; n <= workLength / 2; ++n)
        {
            const auto g =
                n <= static_cast<size_t> (topHarmonics) ? static_cast<float> (gain (static_cast<double> (n))) : 0.0f;
            m_data[2 * n] *= g;
            m_data[2 * n + 1] *= g;
        }

        m_fft.performRealOnlyInverseTransform (m_data.data());
    }

    // Scales the cycle to an RMS level.
    void level (double rms)
    {
        auto sum = 0.0;

        for (size_t i = 0; i < workLength; ++i)
            sum += static_cast<double> (m_data[i]) * static_cast<double> (m_data[i]);

        const auto gain = rms / std::sqrt (std::max (sum / static_cast<double> (workLength), 1.0e-20));
        shape ([gain] (double x) { return gain * x; });
    }

    void appendTo (std::vector<float>& cycles) const
    {
        for (size_t i = 0; i < workLength; i += oversampling)
            cycles.push_back (m_data[i]);
    }

private:
    juce::dsp::FFT m_fft;
    std::vector<float> m_data;
};

[[nodiscard]] double gainOf (double decibels) noexcept
{
    return std::pow (10.0, decibels / 20.0);
}

[[nodiscard]] double positionOf (int frame, int frames) noexcept
{
    return frames > 1 ? static_cast<double> (frame) / static_cast<double> (frames - 1) : 0.0;
}
} // namespace

std::vector<float> growlCycles (int frames)
{
    // The mouth's first three formants in Hz: "ee", "o", "a", "e" and "ee" again, a little further open.
    constexpr std::array<std::array<double, 3>, 5> mouth {
        { { 270, 2300, 3000 }, { 380, 800, 2350 }, { 780, 1250, 2600 }, { 480, 1850, 2700 }, { 300, 2350, 3300 } }
    };
    constexpr std::array<double, 3> levels { 0.0, 1.0, -7.0 };
    constexpr std::array<double, 3> sharpness { 5.0, 9.0, 8.0 };
    Work work;
    std::vector<float> cycles;
    cycles.reserve (static_cast<size_t> (std::max (frames, 1)) * static_cast<size_t> (frameLength));

    for (int frame = 0; frame < std::max (frames, 1); ++frame)
    {
        const auto at = positionOf (frame, frames);
        const auto place = at * static_cast<double> (mouth.size() - 1);
        const auto from = std::min (static_cast<size_t> (place), mouth.size() - 2);
        const auto x = place - static_cast<double> (from);
        const auto mix = x * x * (3.0 - 2.0 * x); // it rests a little at each vowel
        std::array<Peak, 3> peaks;

        for (size_t i = 0; i < peaks.size(); ++i)
        {
            const auto centre =
                std::exp (std::lerp (std::log (mouth[from][i]), std::log (mouth[from + 1][i]), mix)) / growlNote;
            peaks[i] = { centre, centre / sharpness[i], gainOf (levels[i]) };
        }

        // The rough saw: its phase is pushed about by a sine an octave up, more so while the mouth is open.
        const auto depth = 0.05 + 0.09 * std::sin (std::numbers::pi * at);
        work.fill (
            [depth] (double t)
            {
                const auto phase = t + depth * std::sin (2.0 * twoPi * t) + 0.5;
                return 2.0 * (phase - std::floor (phase)) - 1.0;
            });
        work.shape ([] (double v) { return std::tanh (10.0 * v); });

        // The mouth, with a little of what goes past it, and a light distortion that ties the two together.
        work.filter (
            [&peaks] (double harmonic)
            {
                auto sum = 0.06;

                for (const auto& peak : peaks)
                    sum += peak.at (harmonic);

                return sum;
            });
        work.level (0.5);
        work.shape ([] (double v) { return std::tanh (1.6 * v); });

        // What OTT would do to it: the highs come up.
        work.filter ([] (double harmonic) { return std::pow (std::min (harmonic, 64.0), 0.35); });
        work.level (1.0);
        work.appendTo (cycles);
    }

    return cycles;
}

std::vector<float> vowelCycles (int frames)
{
    Work work;
    std::vector<double> levels (static_cast<size_t> (topHarmonics));
    std::vector<float> cycles;
    cycles.reserve (static_cast<size_t> (std::max (frames, 1)) * static_cast<size_t> (frameLength));

    for (int frame = 0; frame < std::max (frames, 1); ++frame)
    {
        const auto vowel = formantsAt (100.0 * positionOf (frame, frames), 0.0);

        for (size_t n = 0; n < levels.size(); ++n)
        {
            const auto harmonic = static_cast<double> (n + 1);

            // What the vocal cords make reaches past the formants, the fundamental most of all.
            levels[n] = 0.25 / harmonic;

            for (size_t i = 0; i < formantCount; ++i)
            {
                // A peak narrower than the harmonics are apart would come and go as it passes them.
                const Peak peak { vowel.frequencies[i] / vowelNote, std::max (vowel.bandwidths[i] / vowelNote, 1.2),
                                  gainOf (vowel.levels[i]) };
                levels[n] += peak.at (harmonic);
            }
        }

        // A mouth lets little through beyond the last formant.
        for (size_t n = 0; n < levels.size(); ++n)
            levels[n] /= 1.0 + std::pow (static_cast<double> (n + 1) * vowelNote / 5000.0, 2.0);

        work.setHarmonics (levels);
        work.level (1.0);
        work.appendTo (cycles);
    }

    return cycles;
}

} // namespace dawg::wavetable
