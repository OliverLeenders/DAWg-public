#include "dawg/BuiltinNodes.h"
#include "dawg/NodeRegistry.h"
#include "dawg/Spectrogram.h"
#include "dawg/VarUtils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>

// The Spectrogram node (docs/design/spectrogram.md): passes its input through untouched. While its panel is shown, the
// analyser tap records its output and panelMeters() (message thread) turns what arrived since the last frame into
// finished spectrogram columns, or waveform columns, for the panel to scroll in. The audio thread does nothing but
// copy, as for every node's tap.

namespace dawg
{

namespace
{
constexpr std::array<PortInfo, 1> spectrogramPort { { { PortType::audio, "Audio" } } };

constexpr std::array<const char*, 2> viewChoices { "Spectrogram", "Waveform" };
constexpr std::array<const char*, 3> methodChoices { "STFT", "Reassigned", "Synchrosqueezed" };
constexpr std::array<const char*, 6> sizeChoices { "1024", "2048", "4096", "8192", "16384", "32768" };
constexpr std::array<const char*, 3> cleanupChoices { "Off", "Lines and hits", "Lines" };
// The panel's colour maps (SpectrogramPanel): the app's own, then Magma, Viridis and grey.
constexpr std::array<const char*, 4> colourChoices { "DAWg", "Magma", "Viridis", "Grey" };

enum Param : size_t
{
    view,
    method,
    fftSize,
    multiRes,
    cleanup,
    speed,
    low,
    high,
    floorDb,
    ceilingDb,
    colours,
};

// None of these change the sound, so none is a modulation target.
constexpr std::array<ParamInfo, 11> spectrogramParams { {
    { "view", "View", 0.0f, 1.0f, 0.0f, ParamKind::choice, "", 0.0f, viewChoices, ModulationPolarity::bipolar, false },
    { "method", "Method", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, methodChoices, ModulationPolarity::bipolar,
      false },
    { "fftSize", "FFT size", 0.0f, 5.0f, 4.0f, ParamKind::choice, "", 0.0f, sizeChoices, ModulationPolarity::bipolar,
      false },
    { "multiRes",
      "Multi-resolution",
      0.0f,
      1.0f,
      1.0f,
      ParamKind::toggle,
      "",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "cleanup", "Clean-up", 0.0f, 2.0f, 1.0f, ParamKind::choice, "", 0.0f, cleanupChoices, ModulationPolarity::bipolar,
      false },
    { "speed",
      "Speed",
      20.0f,
      200.0f,
      80.0f,
      ParamKind::continuous,
      "/s",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "low",
      "Low",
      20.0f,
      2000.0f,
      20.0f,
      ParamKind::continuous,
      "Hz",
      200.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "high",
      "High",
      200.0f,
      24000.0f,
      20000.0f,
      ParamKind::continuous,
      "Hz",
      2000.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "floor",
      "Floor",
      -150.0f,
      -30.0f,
      -100.0f,
      ParamKind::continuous,
      "dB",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "ceiling",
      "Ceiling",
      -60.0f,
      12.0f,
      0.0f,
      ParamKind::continuous,
      "dB",
      0.0f,
      {},
      ModulationPolarity::bipolar,
      false },
    { "colours", "Colours", 0.0f, 3.0f, 0.0f, ParamKind::choice, "", 0.0f, colourChoices, ModulationPolarity::bipolar,
      false },
} };

const NodeDescriptor spectrogramDescriptor { nodetype::spectrogram, "Spectrogram",     spectrogramPort,
                                             spectrogramPort,       spectrogramParams, true,
                                             NodeCategory::utility };

// Rows of the picture, log-spaced from Low to High: about 4.5 per semitone over the full range.
constexpr int pictureRows = 512;

// dB to a byte for the panel: -150 dB (0) to +12.5 dB (255) in steps of about 0.64 dB, which covers every Floor and
// Ceiling.
constexpr double byteFloorDb = -150.0;
constexpr double byteStepDb = (12.5 - byteFloorDb) / 255.0;

// A panel frame this long after the last one finds the tap's ring stale (the panel was hidden): start afresh.
constexpr double staleMs = 500.0;

class SpectrogramNode final : public Node
{
public:
    SpectrogramNode()
        : Node (spectrogramDescriptor)
    {
    }

    void prepare (const ProcessSpec& spec) override { m_sampleRate.store (spec.sampleRate); }

    void configure (const GraphNode&) override {}

    void process (const ProcessContext& context) noexcept override
    {
        const auto& in = context.audioInputs[0];
        const auto& out = context.audioOutputs[0];

        for (size_t ch = 0; ch < 2; ++ch)
            if (in[ch] != out[ch])
                juce::FloatVectorOperations::copy (out[ch], in[ch], context.numSamples);
    }

    [[nodiscard]] juce::var panelMeters() const override
    {
        const auto started = juce::Time::getHighResolutionTicks();
        auto* tap = activeTap();

        if (tap == nullptr)
            return {};

        const auto sampleRate = m_sampleRate.load();
        const auto spectrogramView = params().get (view) < 0.5f;
        const auto columnsPerSecond = static_cast<double> (params().get (speed));

        SpectrogramSettings settings;
        settings.sampleRate = sampleRate;
        settings.fftOrder = 10 + static_cast<int> (std::lround (params().get (fftSize)));
        settings.method = static_cast<SpectrogramMethod> (std::lround (params().get (method)));
        settings.cleanup = static_cast<SpectrogramCleanup> (std::lround (params().get (cleanup)));
        settings.multiResolution = params().get (multiRes) >= 0.5f;
        settings.columnsPerSecond = columnsPerSecond;
        settings.lowHz = static_cast<double> (params().get (low));
        settings.highHz = std::max (static_cast<double> (params().get (high)), settings.lowHz * 1.5);
        settings.rows = pictureRows;

        // A new or stale tap (the panel was hidden and shown again), other settings or the other view start the
        // picture afresh.
        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto stale = tap != m_tap || now - m_lastCallMs > staleMs;
        const auto restarted = stale || ! (settings == m_spectrogram.settings()) || spectrogramView != m_wasSpectrogram;
        m_lastCallMs = now;

        if (stale)
        {
            m_tap = tap;
            m_position = tap->written();
        }

        m_left.resize (AnalyserTap::capacity);
        m_right.resize (AnalyserTap::capacity);
        const auto frames = tap->readSince (m_position, m_left, m_right);
        m_mid.resize (frames);

        for (size_t i = 0; i < frames; ++i)
            m_mid[i] = 0.5f * (m_left[i] + m_right[i]);

        if (restarted)
        {
            m_waveColumn = {};
            m_wasSpectrogram = spectrogramView;
        }

        juce::var result;

        if (spectrogramView)
        {
            m_spectrogram.configure (settings);

            if (restarted)
                m_spectrogram.restart();

            m_spectrogram.push (m_mid);
            m_columns.clear();
            const auto count = m_spectrogram.takeColumns (m_columns);
            m_bytes.resize (m_columns.size());

            for (size_t i = 0; i < m_columns.size(); ++i)
                m_bytes[i] = static_cast<juce::uint8> (
                    std::clamp (std::lround ((m_columns[i] - byteFloorDb) / byteStepDb), 0L, 255L));

            result = makeObject (
                { { "view", "spectrogram" },
                  { "count", count },
                  { "rows", pictureRows },
                  { "columns", juce::Base64::toBase64 (m_bytes.data(), m_bytes.size()) }, // standard base64, for atob()
                  { "byteFloor", byteFloorDb },
                  { "byteStep", byteStepDb },
                  { "latency", m_spectrogram.latencySeconds() },
                  { "crossover", m_spectrogram.crossoverHz() } });
        }
        else
        {
            result = waveform (sampleRate / columnsPerSecond);
        }

        // Time spent here, smoothed, for the panel's read-out and the design doc's measurements.
        const auto ms =
            juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - started) * 1000.0;
        m_cost = m_cost * 0.9 + ms * 0.1;

        if (auto* object = result.getDynamicObject())
        {
            object->setProperty ("rate", columnsPerSecond);
            object->setProperty ("restart", restarted);
            object->setProperty ("ms", std::round (m_cost * 100.0) / 100.0);
        }

        return result;
    }

private:
    // The scrolling waveform: per column the lowest and highest sample of the mid and its RMS, [min, max, rms, ...].
    [[nodiscard]] juce::var waveform (double columnWidth) const
    {
        juce::Array<juce::var> values;
        auto& c = m_waveColumn;

        for (const auto x : m_mid)
        {
            c.low = std::min (c.low, x);
            c.high = std::max (c.high, x);
            c.squares += static_cast<double> (x) * x;
            ++c.count;
            c.position += 1.0;

            if (c.position >= columnWidth)
            {
                c.position -= columnWidth;
                const auto round = [] (double v) { return std::round (v * 10000.0) / 10000.0; };
                values.add (round (c.low));
                values.add (round (c.high));
                values.add (round (std::sqrt (c.squares / std::max (c.count, 1))));
                const auto position = c.position;
                c = {};
                c.position = position;
            }
        }

        return makeObject ({ { "view", "waveform" }, { "count", values.size() / 3 }, { "wave", values } });
    }

    struct WaveColumn
    {
        float low = std::numeric_limits<float>::max();
        float high = std::numeric_limits<float>::lowest();
        double squares = 0.0;
        int count = 0;
        double position = 0.0;
    };

    std::atomic<double> m_sampleRate { 48000.0 };

    // Message thread only (panelMeters() is const for the panels' sake).
    mutable Spectrogram m_spectrogram;
    mutable const AnalyserTap* m_tap = nullptr;
    mutable size_t m_position = 0;
    mutable bool m_wasSpectrogram = true;
    mutable std::vector<float> m_left, m_right, m_mid, m_columns;
    mutable std::vector<juce::uint8> m_bytes;
    mutable WaveColumn m_waveColumn;
    mutable double m_cost = 0.0;
    mutable double m_lastCallMs = 0.0;
};
} // namespace

void registerSpectrogram (NodeRegistry& registry)
{
    registry.add (spectrogramDescriptor, [] { return std::make_unique<SpectrogramNode>(); });
}

} // namespace dawg
