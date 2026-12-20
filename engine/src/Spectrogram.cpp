#include "dawg/Spectrogram.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

// The Spectrogram's analysis (docs/design/spectrogram.md). Reassignment follows Auger and Flandrin (1995): with the
// STFTs X_h, X_dh and X_th of the window h, its derivative h' and the time-weighted window t·h, a bin's energy moves
// to the instantaneous frequency  w - Im(X_dh / X_h)  and the group-delay time  t + Re(X_th / X_h).

namespace dawg
{

namespace
{
constexpr double pi = std::numbers::pi;

// How far below the frame's loudest bin a bin is still reassigned: quieter ones have noisy phase and cost time.
constexpr double gateRatio = 1.0e-11; // 110 dB

// The clean-up's tolerances on the reassigned frequency's slope across bins (S3): about 0 along a tone, 1 at a click.
constexpr double lineTolerance = 0.4;
constexpr double hitTolerance = 0.12;

// A point whose slope is below this is drawn as part of a line, spread over its frame's hop so that a steady tone fills
// every column; others (clicks, onsets) keep their reassigned time, one column wide.
constexpr double lineSlope = 0.5;

// The quietest value a row can hold, as power: -140 dB.
constexpr double floorPower = 1.0e-14;

// The long window is reassigned up to this factor above the crossover (its weight is 0 from sqrt(2) times it), and
// every window up to this factor above the top row (energy from a little above can move into the picture).
constexpr double crossoverMargin = 1.5;
constexpr double topMargin = 1.1;
} // namespace

// ---------------------------------------------------------------------------------------------------------
// ReassignmentFrame

ReassignmentFrame::ReassignmentFrame (int order)
    : m_size (1 << order),
      m_fft (order)
{
    const auto n = static_cast<size_t> (m_size);
    const auto half = n / 2;
    m_timed.resize (n);

    // In the rotated frame (sample i is i samples after the centre, modulo N) the periodic Hann window is
    // 0.5 + 0.5 cos(2 pi i / N). The time-weighted window is scaled by 1 / (N / 2) so that the imaginary part packed
    // with the frame has the same order of magnitude (analyse() undoes it).
    for (size_t i = 0; i < n; ++i)
    {
        const auto offset = i < half ? static_cast<double> (i) : static_cast<double> (i) - static_cast<double> (n);
        const auto window = 0.5 + 0.5 * std::cos (2.0 * pi * static_cast<double> (i) / static_cast<double> (n));
        m_timed[i] = static_cast<float> (offset * window / static_cast<double> (half));
    }

    m_in.resize (n);
    m_out.resize (n);
    m_x.assign (half + 3, {});
    m_h.assign (half + 1, {});
    m_t.assign (half + 1, {});
    m_power.assign (half + 1, 0.0);
    m_frequency.assign (half + 1, 0.0);
    m_time.assign (half + 1, 0.0);

    // A sine of amplitude A gives a peak of (A / 2) * sum(h) = A * N / 4, and its main lobe holds
    // (A / 2)^2 * N * sum(h^2) = (A / 2)^2 * N * 3N / 8 (Parseval). The bins' sum is (A / 2) * N * h(centre).
    const auto size = static_cast<double> (m_size);
    m_peakScale = 16.0 / (size * size);
    m_energyScale = 32.0 / (3.0 * size * size);
    m_valueScale = 2.0 / size;
}

void ReassignmentFrame::analyse (std::span<const float> samples, double sampleRate, int lastBin)
{
    jassert (samples.size() >= static_cast<size_t> (m_size));
    m_sampleRate = sampleRate;
    const auto n = static_cast<size_t> (m_size);
    const auto half = n / 2;

    // One complex FFT: the frame, rotated so that its centre is sample 0 (the phases then refer to the centre, so the
    // bins of one sine add up in phase), plus i times the frame through the time-weighted window.
    for (size_t i = 0; i < n; ++i)
    {
        const auto x = samples[(i + half) & (n - 1)];
        m_in[i] = { x, x * m_timed[i] };
    }

    m_fft.perform (m_in.data(), m_out.data(), false);

    // The two real signals' spectra from the packed one: X(k) = (Z(k) + Z*(N - k)) / 2, T(k) = (Z(k) - Z*(N - k)) / 2i.
    // m_x[k + 1] holds X(k) for k from -1 to N / 2 + 1.
    const auto z = [this, n] (size_t k)
    {
        const auto& v = m_out[k & (n - 1)];
        return std::complex<double> (v.real(), v.imag());
    };

    for (size_t k = 0; k <= half + 1; ++k)
    {
        const auto zk = z (k);
        const auto mirror = std::conj (z (n - k));
        m_x[k + 1] = 0.5 * (zk + mirror);

        if (k <= half)
            m_t[k] = std::complex<double> (0.0, -0.5) * (zk - mirror) * static_cast<double> (half);
    }

    m_x[0] = std::conj (m_x[2]); // X(-1) = X*(1) for a real signal

    // The Hann window is a three-tap kernel on the unwindowed spectrum, and so is its derivative:
    //   X_h(k)  = X(k) / 2 + (X(k - 1) + X(k + 1)) / 4
    //   X_dh(k) = (pi / N) * i * (X(k - 1) - X(k + 1)) / 2
    // so the three spectra cost one complex FFT. Both are exact for the periodic Hann window.
    double loudest = 0.0;

    for (size_t k = 0; k <= half; ++k)
    {
        m_h[k] = 0.5 * m_x[k + 1] + 0.25 * (m_x[k] + m_x[k + 2]);
        m_power[k] = std::norm (m_h[k]);
        loudest = std::max (loudest, m_power[k]);
    }

    m_gate = std::max (loudest * gateRatio, 1.0e-30);
    const auto toBins = static_cast<double> (m_size) / (2.0 * pi);
    const auto binHz = sampleRate / static_cast<double> (m_size);
    const auto derivativeScale = std::complex<double> (0.0, 0.5 * pi / static_cast<double> (m_size));
    const auto last = lastBin < 0 ? half : std::min (static_cast<size_t> (lastBin), half);

    for (size_t k = 0; k <= half; ++k)
    {
        const auto power = m_power[k];

        if (k > last || power <= m_gate)
        {
            m_frequency[k] = static_cast<double> (k) * binHz;
            m_time[k] = 0.0;
            continue;
        }

        const auto conjugate = std::conj (m_h[k]);
        const auto derivative = derivativeScale * (m_x[k] - m_x[k + 2]);
        // Instantaneous frequency in bins, and the group delay in samples from the frame's centre.
        const auto frequency = static_cast<double> (k) - toBins * (derivative * conjugate).imag() / power;
        const auto delay = (m_t[k] * conjugate).real() / power;
        m_frequency[k] = frequency * binHz;
        m_time[k] = std::clamp (delay, -static_cast<double> (half), static_cast<double> (half)) / sampleRate;
    }
}

ReassignedPoint ReassignmentFrame::point (int bin) const noexcept
{
    const auto k = static_cast<size_t> (std::clamp (bin, 0, bins() - 1));
    const auto binHz = m_sampleRate / static_cast<double> (m_size);
    const auto below = k > 0 ? k - 1 : k;
    const auto above = std::min (k + 1, static_cast<size_t> (bins() - 1));
    const auto span = static_cast<double> (above - below) * binHz;

    return { static_cast<int> (k), m_power[k] * m_energyScale, m_frequency[k], m_time[k],
             span > 0.0 ? (m_frequency[above] - m_frequency[below]) / span : 0.0 };
}

std::complex<double> ReassignmentFrame::value (int bin) const noexcept
{
    return m_h[static_cast<size_t> (std::clamp (bin, 0, bins() - 1))] * m_valueScale;
}

double ReassignmentFrame::peakPower (int bin) const noexcept
{
    return m_power[static_cast<size_t> (std::clamp (bin, 0, bins() - 1))] * m_peakScale;
}

// ---------------------------------------------------------------------------------------------------------
// Spectrogram

// Nothing is allocated until the first configure() or push(): a node whose panel is never shown costs no memory.
Spectrogram::Spectrogram() = default;

Spectrogram::~Spectrogram() = default;

void Spectrogram::configure (const SpectrogramSettings& settings)
{
    auto clamped = settings;
    clamped.fftOrder = std::clamp (clamped.fftOrder, 10, 15);
    clamped.rows = std::max (clamped.rows, 2);
    clamped.columnsPerSecond = std::clamp (clamped.columnsPerSecond, 1.0, 1000.0);
    clamped.lowHz = std::max (clamped.lowHz, 1.0);
    clamped.highHz = std::max (clamped.highHz, clamped.lowHz * 1.01);

    if (clamped == m_settings && ! m_analysers.empty())
        return;

    m_settings = clamped;
    rebuild();
}

void Spectrogram::rebuild()
{
    const auto order = m_settings.fftOrder;
    const auto shortOrder = order - 2;
    const auto multi = m_settings.multiResolution && shortOrder >= 9;
    m_analysers.clear();

    // Each window's frames come every eighth of it: enough overlap for the reassignment to see every component.
    const auto add = [this] (int frameOrder, Band band)
    {
        Analyser analyser;
        analyser.frame = std::make_unique<ReassignmentFrame> (frameOrder);
        analyser.band = band;
        const auto eighth = analyser.frame->size() / 8; // a power of two, so whole
        analyser.hop = static_cast<double> (eighth);
        analyser.rowSums.assign (static_cast<size_t> (m_settings.rows), {});
        m_analysers.push_back (std::move (analyser));
    };

    add (order, multi ? Band::below : Band::all);

    if (multi)
        add (shortOrder, Band::above);

    m_columnWidth = m_settings.sampleRate / m_settings.columnsPerSecond;
    m_logLow = std::log (m_settings.lowHz);
    m_rowsPerLog = static_cast<double> (m_settings.rows - 1) / std::log (m_settings.highHz / m_settings.lowHz);
    reset();
}

void Spectrogram::reset()
{
    if (m_analysers.empty())
        return;

    m_history.assign (static_cast<size_t> (m_analysers.front().frame->size()), 0.0f);
    m_received = 0;

    for (auto& analyser : m_analysers)
        analyser.nextCentre = 0;

    m_firstPending = 0;
    m_pending.clear();
    m_finished.clear();
    m_finishedCount = 0;
}

double Spectrogram::reach (const Analyser& analyser) const noexcept
{
    // How far before its centre a frame's energy can land: half a window when reassigned in time, and half the widest
    // spread (a hop).
    const auto half = static_cast<double> (analyser.frame->size()) / 2.0;
    return (m_settings.method == SpectrogramMethod::reassigned ? half : 0.0) + analyser.hop / 2.0;
}

double Spectrogram::latencySeconds() const noexcept
{
    // A column waits for every frame that may still reach it, and a frame for half a window after its centre; the
    // next frame, from which finishColumns() counts, is on average half a hop ahead of the signal's end less that.
    double latest = 0.0;

    for (const auto& analyser : m_analysers)
        latest = std::max (latest,
                           static_cast<double> (analyser.frame->size()) / 2.0 + reach (analyser) - analyser.hop / 2.0);

    return latest / m_settings.sampleRate;
}

double Spectrogram::rowOf (double hz) const noexcept
{
    return (std::log (hz) - m_logLow) * m_rowsPerLog;
}

double Spectrogram::crossoverHz() const noexcept
{
    // Sixteen of the short window's bins: above it, the short window's bins are narrow enough relative to the
    // frequency that its sharper timing matters more than the long window's extra detail.
    return m_analysers.size() > 1 ? 16.0 * m_settings.sampleRate / static_cast<double> (m_analysers[1].frame->size())
                                  : 0.0;
}

double Spectrogram::weight (Band band, double hz) const noexcept
{
    // The long window covers the frequencies below the crossover and the short one those above, crossfading (a cosine,
    // so the weights sum to 1) over the octave around it.
    if (band == Band::all)
        return 1.0;

    const auto x = std::clamp (std::log2 (std::max (hz, 1.0) / crossoverHz()) + 0.5, 0.0, 1.0);
    const auto below = 0.5 + 0.5 * std::cos (pi * x);
    return band == Band::below ? below : 1.0 - below;
}

void Spectrogram::push (std::span<const float> samples)
{
    if (m_analysers.empty())
        rebuild();

    const auto backlog = static_cast<size_t> (maxBacklogSeconds * m_settings.sampleRate);

    if (samples.size() > backlog)
    {
        // The message thread was held up: start afresh from the newest samples.
        reset();
        samples = samples.subspan (samples.size() - backlog);
    }

    while (! samples.empty())
    {
        // Samples until the next frame of any window is due.
        auto needed = std::numeric_limits<std::int64_t>::max();

        for (const auto& analyser : m_analysers)
            needed = std::min (needed, analyser.nextCentre + analyser.frame->size() / 2 - m_received);

        const auto count =
            static_cast<size_t> (std::clamp<std::int64_t> (needed, 0, static_cast<std::int64_t> (samples.size())));

        if (count > 0)
        {
            // Keep the newest long window's worth, oldest first.
            const auto keep = m_history.size() - std::min (count, m_history.size());
            std::copy (m_history.end() - static_cast<std::ptrdiff_t> (keep), m_history.end(), m_history.begin());
            const auto copied = std::min (count, m_history.size());
            std::copy (samples.begin() + static_cast<std::ptrdiff_t> (count - copied),
                       samples.begin() + static_cast<std::ptrdiff_t> (count),
                       m_history.begin() + static_cast<std::ptrdiff_t> (keep));
            m_received += static_cast<std::int64_t> (count);
            samples = samples.subspan (count);
        }

        for (auto& analyser : m_analysers)
            while (analyser.nextCentre + analyser.frame->size() / 2 <= m_received)
            {
                analyse (analyser);
                analyser.nextCentre += static_cast<std::int64_t> (analyser.hop);
            }

        finishColumns();
    }
}

void Spectrogram::splat (double row, double time, double power, double width, double hop)
{
    // Adds power to the two rows nearest a fractional row, spread over `width` samples about `time`. Every frame adds
    // its power times hop / columnWidth in all, so a column of steady signal holds its power.
    const auto rows = m_settings.rows;

    const auto onPicture = row > -1.0 && row < static_cast<double> (rows); // not for NaN either

    if (! onPicture || power <= 0.0)
        return;

    const auto lower = static_cast<int> (std::floor (row));
    const auto upperShare = row - lower;
    const auto start = time - width / 2.0;
    const auto end = time + width / 2.0;
    const auto firstColumn = static_cast<std::int64_t> (std::floor (start / m_columnWidth));
    const auto lastColumn = static_cast<std::int64_t> (std::floor (end / m_columnWidth));
    const auto scale = power * hop / (m_columnWidth * width);

    for (auto column = std::max (firstColumn, m_firstPending); column <= lastColumn; ++column)
    {
        const auto from = std::max (start, static_cast<double> (column) * m_columnWidth);
        const auto to = std::min (end, static_cast<double> (column + 1) * m_columnWidth);

        if (to <= from)
            continue;

        const auto index = static_cast<size_t> (column - m_firstPending);

        while (m_pending.size() <= index)
            m_pending.emplace_back (static_cast<size_t> (rows), 0.0);

        const auto share = scale * (to - from);
        auto& cells = m_pending[index];

        if (lower >= 0)
            cells[static_cast<size_t> (lower)] += share * (1.0 - upperShare);

        if (const auto upper = lower + 1; upper < rows)
            cells[static_cast<size_t> (upper)] += share * upperShare;
    }
}

namespace
{
// Whether the cleanup keeps a point whose reassigned time changes by `slope` from bin to bin.
[[nodiscard]] bool kept (SpectrogramCleanup cleanup, double slope)
{
    switch (cleanup)
    {
        case SpectrogramCleanup::off:
            return true;
        case SpectrogramCleanup::lines:
            return std::abs (slope) < lineTolerance;
        case SpectrogramCleanup::linesAndHits:
            return std::abs (slope) < lineTolerance || std::abs (slope - 1.0) < hitTolerance;
    }

    return true;
}

// The spectrum's power in a row from bin `low` to `high`, fractional: the loudest bin within it where it spans two or
// more, else interpolated between the bins around its centre (as power).
[[nodiscard]] double powerIn (const ReassignmentFrame& frame, double low, double centre, double high)
{
    const auto first = static_cast<int> (std::ceil (low));
    const auto last = static_cast<int> (std::floor (high));

    if (last - first >= 1)
    {
        double power = 0.0;

        for (int bin = first; bin <= std::min (last, frame.bins() - 1); ++bin)
            power = std::max (power, frame.peakPower (bin));

        return power;
    }

    const auto bin = static_cast<int> (std::floor (centre));
    const auto t = centre - bin;
    return frame.peakPower (bin) * (1.0 - t) + frame.peakPower (bin + 1) * t;
}
} // namespace

void Spectrogram::analyse (Analyser& analyser)
{
    auto& frame = *analyser.frame;
    const auto size = frame.size();
    const auto sampleRate = m_settings.sampleRate;
    const auto binHz = sampleRate / static_cast<double> (size);
    const auto rows = m_settings.rows;
    const auto centre = static_cast<double> (analyser.nextCentre);
    const auto hop = analyser.hop;
    const auto band = analyser.band;

    // Only the bins that can reach the picture are reassigned.
    const auto top = band == Band::below ? std::min (crossoverHz() * crossoverMargin, m_settings.highHz * topMargin)
                                         : m_settings.highHz * topMargin;
    const auto lastBin = std::min (static_cast<int> (std::ceil (top / binHz)) + 2, frame.bins() - 2);
    const auto start = static_cast<std::int64_t> (m_history.size()) - (m_received - (analyser.nextCentre - size / 2));
    frame.analyse (std::span<const float> (m_history).subspan (static_cast<size_t> (start), static_cast<size_t> (size)),
                   sampleRate, lastBin);

    const auto cleanup = m_settings.cleanup;
    const auto rowHz = [this, rows] (int row)
    {
        return m_settings.lowHz
               * std::pow (m_settings.highHz / m_settings.lowHz,
                           static_cast<double> (row) / static_cast<double> (rows - 1));
    };

    switch (m_settings.method)
    {
        case SpectrogramMethod::stft:
        {
            const auto ratio = std::pow (m_settings.highHz / m_settings.lowHz, 0.5 / static_cast<double> (rows - 1));

            for (int row = 0; row < rows; ++row)
            {
                const auto hz = rowHz (row);
                const auto w = weight (band, hz);

                if (w <= 0.0)
                    continue;

                const auto power = powerIn (frame, hz / ratio / binHz, hz / binHz, hz * ratio / binHz);
                splat (static_cast<double> (row), centre, power * w, hop, hop);
            }

            break;
        }

        case SpectrogramMethod::reassigned:
            for (int bin = 1; bin <= lastBin; ++bin)
            {
                if (! frame.audible (bin))
                    continue;

                const auto point = frame.point (bin);

                if (point.frequency <= 0.0 || ! kept (cleanup, point.slope))
                    continue;

                // Lines spread over the hop; clicks stay a column wide where the reassignment put them.
                const auto width = std::abs (point.slope) < lineSlope ? hop : std::min (hop, m_columnWidth);
                splat (rowOf (point.frequency), centre + point.time * sampleRate,
                       point.power * weight (band, point.frequency), width, hop);
            }

            break;

        case SpectrogramMethod::synchrosqueezed:
        {
            // The bins' complex values summed in the row of their instantaneous frequency: the bins of one component
            // add up in phase, interference and noise less so.
            auto& sums = analyser.rowSums;
            std::fill (sums.begin(), sums.end(), std::complex<double>());

            for (int bin = 1; bin <= lastBin; ++bin)
            {
                if (! frame.audible (bin))
                    continue;

                const auto point = frame.point (bin);

                if (point.frequency <= 0.0 || ! kept (cleanup, point.slope))
                    continue;

                const auto row = static_cast<int> (std::lround (rowOf (point.frequency)));

                if (row >= 0 && row < rows)
                    sums[static_cast<size_t> (row)] += frame.value (bin);
            }

            for (int row = 0; row < rows; ++row)
                if (const auto power = std::norm (sums[static_cast<size_t> (row)]); power > 0.0)
                    splat (static_cast<double> (row), centre, power * weight (band, rowHz (row)), hop, hop);

            break;
        }
    }
}

void Spectrogram::finishColumns()
{
    // A column is finished once no frame still to come can reach it.
    auto settled = std::numeric_limits<double>::max();

    for (const auto& analyser : m_analysers)
        settled = std::min (settled, static_cast<double> (analyser.nextCentre) - reach (analyser));

    const auto rows = static_cast<size_t> (m_settings.rows);

    while (static_cast<double> (m_firstPending + 1) * m_columnWidth <= settled)
    {
        for (size_t row = 0; row < rows; ++row)
        {
            const auto power = m_pending.empty() ? 0.0 : m_pending.front()[row];
            m_finished.push_back (static_cast<float> (10.0 * std::log10 (std::max (power, floorPower))));
        }

        if (! m_pending.empty())
            m_pending.pop_front();

        ++m_firstPending;
        ++m_finishedCount;
    }
}

int Spectrogram::takeColumns (std::vector<float>& out)
{
    const auto count = m_finishedCount;
    out.insert (out.end(), m_finished.begin(), m_finished.end());
    m_finished.clear();
    m_finishedCount = 0;
    return count;
}

} // namespace dawg
