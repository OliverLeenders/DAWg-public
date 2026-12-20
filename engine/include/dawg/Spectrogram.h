#pragma once

#include <juce_dsp/juce_dsp.h>

#include <complex>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <vector>

// The Spectrogram's analysis (docs/design/spectrogram.md): a time-frequency picture of a signal on a grid of columns
// (time) by log-spaced rows (frequency), computed on the message thread from what the node's analyser tap recorded.

namespace dawg
{

/**
    How the Spectrogram turns short-time spectra into its picture (docs/design/spectrogram.md, S2).
*/
enum class SpectrogramMethod
{
    /** Each bin's power where the bin is: the ordinary STFT spectrogram, for comparison. */
    stft = 0,
    /** Each bin's energy moved to its instantaneous frequency and group-delay time, from the phase
        (Auger and Flandrin 1995; Fulop and Fitz 2006). */
    reassigned = 1,
    /** Each bin's complex value moved to its instantaneous frequency only and summed there (synchrosqueezing,
        Daubechies, Lu and Wu 2011; Oberlin, Meignen and Perrier 2014). */
    synchrosqueezed = 2,
};

/**
    Which reassigned points the Spectrogram keeps, by how the reassigned frequency changes from bin to bin
    (docs/design/spectrogram.md, S3). Along a steady tone every bin of the main lobe moves to the same frequency, so
    the change is about 0; for a click every bin stays where it is, so it is about 1. Interference between close
    components and noise give other values.
*/
enum class SpectrogramCleanup
{
    /** Keep every point. */
    off = 0,
    /** Keep points that look like tones or clicks. */
    linesAndHits = 1,
    /** Keep only points that look like tones. */
    lines = 2,
};

/**
    The Spectrogram's settings. Changing any of them starts the picture afresh.
*/
struct SpectrogramSettings
{
    /** The input's sample rate, Hz. */
    double sampleRate = 48000.0;
    /** log2 of the long window's size in samples (10 to 15). */
    int fftOrder = 14;
    /** How each window's bins are placed: as they are, reassigned or synchrosqueezed (S3). */
    SpectrogramMethod method = SpectrogramMethod::reassigned;
    /** Which points are kept, by how much they look like tones or clicks (S3). */
    SpectrogramCleanup cleanup = SpectrogramCleanup::linesAndHits;
    /** Whether rows above the crossover come from a window a quarter as long (docs/design/spectrogram.md, S4). */
    bool multiResolution = true;
    /** Columns per second. */
    double columnsPerSecond = 100.0;
    /** The bottom row's centre, Hz. */
    double lowHz = 20.0;
    /** The top row's centre, Hz. */
    double highHz = 20000.0;
    /** Rows, log-spaced from lowHz to highHz. */
    int rows = 512;

    /** Whether every setting matches, so the picture can carry on. */
    [[nodiscard]] bool operator== (const SpectrogramSettings& other) const noexcept
    {
        return juce::exactlyEqual (sampleRate, other.sampleRate) && fftOrder == other.fftOrder && method == other.method
               && cleanup == other.cleanup && multiResolution == other.multiResolution
               && juce::exactlyEqual (columnsPerSecond, other.columnsPerSecond)
               && juce::exactlyEqual (lowHz, other.lowHz) && juce::exactlyEqual (highHz, other.highHz)
               && rows == other.rows;
    }
};

/**
    One bin of a frame after reassignment, for the tests and the design doc's measurements.
*/
struct ReassignedPoint
{
    /** Bin index. */
    int bin = 0;
    /** Normalised power: a full-scale sine's main lobe sums to 1. */
    double power = 0.0;
    /** Instantaneous frequency, Hz. */
    double frequency = 0.0;
    /** Group-delay time relative to the frame's centre, seconds. */
    double time = 0.0;
    /** d(frequency)/d(bin frequency): about 0 along a tone, about 1 at a click. */
    double slope = 0.0;
};

/**
    Short-time spectra of one window size with the three windows reassignment needs: the window h, its derivative h'
    and the time-weighted window t·h (Auger and Flandrin 1995). Message thread; allocates only when constructed.
*/
class ReassignmentFrame
{
public:
    /**
        @param order  log2 of the window size in samples.
    */
    explicit ReassignmentFrame (int order);

    /** Window size in samples. */
    [[nodiscard]] int size() const noexcept { return m_size; }

    /**
        Analyses the frame centred on samples[size / 2].

        @param samples     size() samples.
        @param sampleRate  For the frequencies and times.
        @param lastBin     The highest bin to reassign (the rest keep their power only); -1 for all.
    */
    void analyse (std::span<const float> samples, double sampleRate, int lastBin = -1);

    /** Bins analysed: size() / 2 + 1. */
    [[nodiscard]] int bins() const noexcept { return m_size / 2 + 1; }

    /** The reassigned point of a bin (analyse() first; a bin above its lastBin stays where it is). */
    [[nodiscard]] ReassignedPoint point (int bin) const noexcept;

    /** The bin's complex value, its phase referred to the frame's centre, scaled so that a full-scale sine's main
        lobe sums to amplitude 1. */
    [[nodiscard]] std::complex<double> value (int bin) const noexcept;

    /** A bin's power scaled so that a full-scale sine's peak bin reads 1 (the ordinary spectrogram's scale). */
    [[nodiscard]] double peakPower (int bin) const noexcept;

    /** Whether the bin is loud enough to reassign: within 110 dB of the frame's loudest. */
    [[nodiscard]] bool audible (int bin) const noexcept { return m_power[static_cast<size_t> (bin)] > m_gate; }

private:
    int m_size;
    juce::dsp::FFT m_fft;
    std::vector<float> m_timed;                         // (m - N/2) h(m) / (N/2), rotated to start at the centre
    std::vector<juce::dsp::Complex<float>> m_in, m_out; // the frame plus i times the time-weighted frame, and its FFT
    std::vector<std::complex<double>> m_x;              // the unwindowed spectrum, bins -1 to N/2 + 1
    std::vector<std::complex<double>> m_h;              // the Hann-windowed spectrum
    std::vector<std::complex<double>> m_t;              // the time-weighted window's spectrum, over N / 2
    std::vector<double> m_power, m_frequency, m_time;
    double m_sampleRate = 48000.0;
    double m_energyScale = 1.0; // power to "main lobe sums to 1"
    double m_peakScale = 1.0;   // power to "peak bin reads 1"
    double m_valueScale = 1.0;
    double m_gate = 0.0;
};

/**
    The Spectrogram's analysis: takes the signal as it comes and gives finished columns, each `rows` values in dB
    (a full-scale sine at 0 dB), bottom row first. Message thread; the work per call is bounded (see push()).
*/
class Spectrogram
{
public:
    Spectrogram();
    ~Spectrogram();

    Spectrogram (const Spectrogram&) = delete;
    Spectrogram& operator= (const Spectrogram&) = delete;

    /**
        Applies settings, starting afresh if they changed.
    */
    void configure (const SpectrogramSettings& settings);

    /**
        Starts the picture afresh: drops the signal received and the columns not taken yet.
    */
    void restart() { reset(); }

    /** The settings in use. */
    [[nodiscard]] const SpectrogramSettings& settings() const noexcept { return m_settings; }

    /**
        Adds samples, analysing every frame they complete. If more than maxBacklogSeconds arrive at once (the message
        thread was held up), only the newest are analysed and the picture jumps.
    */
    void push (std::span<const float> samples);

    /**
        Moves the finished columns into `out` (appended, rows values each) and returns how many there were.
    */
    int takeColumns (std::vector<float>& out);

    /** How far the picture lags the signal, seconds. */
    [[nodiscard]] double latencySeconds() const noexcept;

    /** The row whose centre is `hz`, fractional. */
    [[nodiscard]] double rowOf (double hz) const noexcept;

    /** The frequency at the long and short windows' crossover with multiResolution, Hz; 0 without. */
    [[nodiscard]] double crossoverHz() const noexcept;

    /** The longest stretch of signal analysed per push(), seconds. */
    static constexpr double maxBacklogSeconds = 0.5;

private:
    enum class Band
    {
        all,
        below,
        above
    };

    // One window size and its frames: centred every hop (an eighth of the window), each due once the signal reaches
    // half a window past its centre.
    struct Analyser
    {
        std::unique_ptr<ReassignmentFrame> frame;
        Band band = Band::all;
        double hop = 1.0;
        std::int64_t nextCentre = 0;
        std::vector<std::complex<double>> rowSums; // synchrosqueezing's per-frame sums
    };

    void rebuild();
    void reset();
    void analyse (Analyser& analyser);
    void finishColumns();
    void splat (double row, double time, double power, double width, double hop);
    [[nodiscard]] double weight (Band band, double hz) const noexcept;
    [[nodiscard]] double reach (const Analyser& analyser) const noexcept;

    SpectrogramSettings m_settings;
    std::vector<Analyser> m_analysers; // the long window first
    std::vector<float> m_history;      // the newest long window's worth of samples, oldest first
    std::int64_t m_received = 0;       // samples pushed since the reset
    double m_columnWidth = 1.0;
    double m_logLow = 0.0;
    double m_rowsPerLog = 1.0;
    std::int64_t m_firstPending = 0; // the column index of m_pending.front()
    std::deque<std::vector<double>> m_pending;
    std::vector<float> m_finished;
    int m_finishedCount = 0;
};

} // namespace dawg
