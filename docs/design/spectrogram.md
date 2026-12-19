# Design: the Spectrogram

Status: **implemented**. The decisions are numbered S1–S11. Measurements are in section 6.

## 1. Goals

* A utility node (`dawg.spectrogram`, "Spectrogram") that passes its input through untouched and shows, in its
  device panel, the signal's spectrum over time as a scrolling heatmap; or, switched over, a scrolling waveform.
* A heatmap as precise as we can make it, above all in the bass: the energy of each component drawn where the
  component is, in frequency and in time, not smeared over a window's main lobe.
* Real-time safe: the audio thread only copies, as it does for every analysed node. The heavy work is bounded and
  measured.
* Adjustable FFT size, speed, frequency range and colour range, and a hover read-out of frequency, note and level.

Non-goals for v1: a side or per-channel picture (the mid, (L + R) / 2, is analysed), exporting the
picture, and analysing a voice graph's voices (S1).

## 2. Why reassignment beats a plain STFT

A plain STFT spectrogram draws each FFT bin's power at the bin's own frequency and the frame's own time. A window of
N samples has bins fs / N apart and, for the Hann window, a main lobe four bins wide: a pure tone lights up four bins,
and two tones closer than about two bins merge into one blob. Making N longer narrows the bins but smears every onset
over N samples. The phase of each bin, which a plain spectrogram throws away, says where the energy really is:

* the rate at which a bin's phase turns is the **instantaneous frequency** of whatever dominates that bin, and
* the rate at which the phase changes across bins is the **group delay**: when, within the frame, that energy
  happened.

**Time-frequency reassignment** (Kodera, Gendrin and de Villedary 1976; Auger and Flandrin 1995; Fulop and Fitz 2006)
moves each bin's energy to that point. Computed with three windows (the window h, its derivative h' and the
time-weighted window t·h) it is exact and cheap:

    instantaneous frequency  ω̂ = ω − Im( X_h'(t, ω) / X_h(t, ω) )
    group-delay time         t̂ = t + Re( X_th(t, ω) / X_h(t, ω) )

For a pure tone every bin of the main lobe moves to the tone's frequency (the tests check to a hundredth of a bin);
for a click every bin moves to the click's time (to a hundredth of a sample). The picture stays the energy of the
signal (the main lobe's power sums to the tone's power), only concentrated where it belongs.

**Synchrosqueezing** (Daubechies, Lu and Wu 2011; Oberlin, Meignen and Perrier 2014) is the frequency-only variant:
it moves each bin's complex value to its instantaneous frequency and sums them there, so the bins of one component
add in phase while interference and noise partly cancel. It keeps the frame's time.

What reassignment cannot do is separate two components that one window cannot tell apart. Two tones 5 Hz apart beat
5 times a second; a window much shorter than the 200 ms beat sees one tone at 52.5 Hz whose level swings, and its
phase honestly says 52.5 Hz. So the bass needs a long window (S4), and reassignment is what makes the long window
usable: the plain STFT of that window is still a blob (section 6), its onsets smeared over the window; reassigned,
the tones are two lines and the onsets are put back in time.

## 3. Decisions

**(S1) A utility node with a pass-through.** `NodeCategory::utility`, one stereo audio input and output, no modulation
inputs; `process()` copies input to output and nothing else. None of its parameters is a modulation target
(they change only the picture). It is left out of voice graphs (`nodetype::allowedInVoiceGraph`, and `TRACK_ONLY` in
`ui/src/graph/voice.ts`): a picture per voice is not what anyone wants from it, and each instance holds about 1 MB
of analysis buffers once its panel is shown (none before, see S6).

**(S2) The analysis runs in the engine, on the message thread, from the node's analyser tap.** The existing panels
already work this way (docs/design/phase11-faust-panels.md, P2): the audio thread writes the node's output into a
lock-free ring (`AnalyserTap`), only while a panel shows the node, and the message thread's 30 Hz timer
(`MainComponent::emitAnalysis`) turns it into `dawg_analysis` frames. The alternative, shipping samples to the UI and
doing the FFTs in TypeScript, was rejected:

* the samples are 96 000 floats a second per channel as JSON, against ~40 kB/s of finished columns;
* the maths is C++ we can test with the engine's tests (the reassignment's correctness is the point of the feature);
* JUCE's FFT in C++ is several times faster than a JavaScript FFT.

The other analysers read the ring's newest frames each tick. A spectrogram needs every sample once, so the ring gets
`readSince (position, …)`: the frames written since the last read, oldest first. `SpectrogramNode::panelMeters()`
(message thread) reads them, analyses them and returns the finished columns in the analysis frame's `meters`.

**(S3) Three methods and a clean-up.** Method: **STFT** (for comparison), **Reassigned** (the default) and
**Synchrosqueezed**. The clean-up looks at how the reassigned frequency changes from bin to bin, the slope
dω̂/dω (a finite difference across the frame's bins, which needs no extra FFT). Along a steady tone every bin of the
main lobe moves to the same frequency, so the slope is about 0; at a click every bin stays at its own frequency, so
it is about 1 (Fulop and Fitz's mixed partial derivative criterion says the same). Interference between components
and noise give other values. **Off** keeps every point; **Lines and hits** (the default) keeps points with
|slope| < 0.4 or |slope − 1| < 0.12; **Lines** keeps only |slope| < 0.4, for tonal material.

**(S4) A long window for the bass, a short one above: multi-resolution.** FFT size (1024 to 32768, default 16384)
sets the long window. With **Multi-res** on (the default) a window a quarter as long covers the frequencies above a
crossover at sixteen of its bins (187.5 Hz for 4096 at 48 kHz), crossfading with a cosine over the octave around it,
so the weights sum to 1 and a tone in the crossfade still reads its level. The long window gives the bass its
detail; the short one keeps the highs sharp in time even before reassignment. The crossover is drawn as a short
dashed mark at the picture's right edge.

**(S5) A log-frequency grid of 512 rows, Low to High.** Rows are log-spaced from Low (20 Hz) to High (20 kHz): 4.5
rows a semitone over the full range, 7 rows between 50 Hz and 55 Hz. Narrowing the range gives the same 512 rows to
fewer octaves (the engine regrids, so zooming loses no precision). Reassigned energy is added to the two rows nearest
its fractional row (linear split), so a line between rows keeps its level. Rows hold energy, not density, so pink
noise reads flat, as in the other analysers.

**(S6) Frames every eighth of a window; lines spread over a hop, hits a column wide.** Each window has its own frames,
centred every N / 8 samples (87.5 % overlap, enough for the reassignment to see every component). A reassigned point
that looks like a line (|slope| < 0.5) is spread over its frame's hop, so a steady tone fills every column; a point
that looks like a hit keeps its reassigned time and is spread over one column only. Every frame adds its power times
hop / column width, so a column of steady signal holds its power: a full-scale sine reads 0 dB. A column is finished
once no frame still to come can reach it, which makes the picture lag the sound by half a window plus, when
reassigned, the half window by which energy can move back (341 ms at 16384, 48 kHz; the panel's header says so and
the read-out's times count it). Analysis buffers are made only when the panel first asks for a picture.

**(S7) One complex FFT a frame.** The Hann window and its derivative are three-tap kernels on the unwindowed
spectrum X: X_h(k) = X(k)/2 + (X(k−1) + X(k+1))/4 and X_h'(k) = (π/N)·i·(X(k−1) − X(k+1))/2, exact for the periodic
Hann window. The time-weighted frame is packed in as the imaginary part (scaled by 2/N to keep magnitudes alike) and
the two real spectra separated by conjugate symmetry. One complex FFT instead of three real ones cut the cost of a
16384-point frame from 895 µs to 360 µs. Only the bins that can reach the picture are reassigned (the long window up
to 1.5 times the crossover).

**(S8) Work is bounded.** A panel frame analyses what arrived since the last one (about 1600 samples). If more than
half a second arrives at once (the message thread was held up) only the newest half second is analysed and the
picture starts afresh. A panel frame more than 500 ms after the last (the panel was hidden) also starts afresh.
Changing a setting or the view restarts the picture. In the waveform view no FFT runs at all.

**(S9) The picture is drawn in the UI: one column per CSS pixel, rows pooled by their loudest.** The engine sends each
frame's columns as bytes (−150 dB to +12.5 dB in 0.64 dB steps, base64), and the panel keeps the newest 2048 in a ring.
It paints each new column once into an offscreen canvas as tall as the panel in device pixels and as wide as the
ring, then draws the newest columns into view with at most two `drawImage` calls, newest on the right. Each pixel row
shows the **loudest** of the grid rows it covers, so a line one row thin never falls between pixels when 512 rows
are shown in 200. The colours run from Floor (the map's darkest) to Ceiling (its lightest); changing either, or the
map, recolours the ring from the stored bytes. **Colours** picks the map. The default, **DAWg**, is built from the
app's tokens (design-system.md): the display well's dark (`--lcd`) rising to the accent's blue (`--accent`), which
the Ceiling reaches and nothing passes, so the picture sits in the app's palette and never goes white. It grows
lighter all the way, so it reads as level the way a perceptual map does. **Magma** and **Viridis** are the perceptually uniform
maps from matplotlib (Viridis also for any colour vision), with more hues to tell close levels apart; **Grey** runs
black to white. The choice is a parameter of the node, saved with the project, though it never changes the analysis.

The controls sit in one narrow column beside the picture, so the picture gets the card's width: View (View, Colours,
Speed) on top, where it stays when the waveform view hides the rest, then Analysis and Range. Every choice is a menu,
never a row of segments, to keep the column narrow. A dock too short for the column folds it into two columns, and a
shorter one into a single row. The frequency marks name only what fits, decades first, then fives, then twos. The panel subscribes to the analysis store so that
it sees every frame, not only those a render happens to see.

**(S10) The hover read-out snaps onto the line.** Under the pointer the panel finds the loudest grid row within the
pixel, refines it between rows with a parabola through its neighbours' levels, and shows that frequency (two decimals
below 100 Hz), the nearest note and its offset in cents, the level in dB and how long ago that column was heard. The
waveform view shows the column's peak and RMS. **Freeze** holds the picture to read it.

**(S11) The wheel zooms in time, down to single samples (2026-12-19).** Each panel frame also carries every sample of the
mid since the last one (base64 of 32-bit floats, about 260 kB/s at 48 kHz), in both views; the panel keeps 20 seconds
and draws the waveform from them (`dock/samples.ts`): a range and RMS per column, or a line through the samples below two
a pixel. Running, the wheel changes **Speed**, now up to 20 000 pixels a second. Frozen, it zooms what is held, about the
pointer and up to 500 000 pixels a second, without touching the parameter, and dragging moves along it; switching the view
while frozen shows the same moment as a waveform. Leaving Freeze starts the picture afresh, since nothing is kept
meanwhile.

The spectrogram itself has at most 1000 columns a second: a Speed past that, or a frozen zoom, stretches its columns. A
hit is one column wide, so for fine detail in time raise Speed before freezing.

## 4. Parameters

| id | name | range | default |
|---|---|---|---|
| view | View | Spectrogram, Waveform | Spectrogram |
| method | Method | STFT, Reassigned, Synchrosqueezed | Reassigned |
| fftSize | FFT size | 1024 … 32768 | 16384 |
| multiRes | Multi-resolution | off/on | on |
| cleanup | Clean-up | Off, Lines and hits, Lines | Lines and hits |
| speed | Speed | 20–20 000 pixels/s (columns, up to 1000/s) | 80 |
| low, high | Low, High | 20–2000 Hz, 200–24 000 Hz | 20 Hz, 20 kHz |
| floor, ceiling | Floor, Ceiling | −150 to −30 dB, −60 to +12 dB | −100 dB, 0 dB |
| colours | Colours | DAWg, Magma, Viridis, Grey | DAWg |

## 5. Data flow

    audio thread:    node output ──copy──▶ AnalyserTap (ring, while the panel shows the node)
    message thread:  30 Hz timer ─▶ panelMeters(): readSince ─▶ Spectrogram::push ─▶ finished columns
                     ─▶ dawg_analysis { meters: { view, count, rows, columns (base64), samples (base64),
                                             latency, crossover, ms } }
    UI:              useAnalysis.subscribe ─▶ ColumnRing ─▶ offscreen heatmap ─▶ canvas; hover read-out

## 6. Measurements

From `dawg_tests "[spectrogram][measure]"` (Release, 48 kHz). The two-tone signal is 50 Hz + 55 Hz at −6 dBFS each,
4 s; the profile is the power per row averaged over the second half of the picture. The figure is how far the
quieter of the two true lines (the loudest row within 0.6 Hz of each) stands above anything in the middle fifth
between them (51.5 to 53.5 Hz), in dB. Zero or less means one blob, or a false line in the middle.

| N | method | clean-up off | lines and hits | lines |
|---|---|---|---|---|
| 4096 | STFT | −0.1 | −0.1 | −0.1 |
| 4096 | reassigned | −11.1 | −11.1 | −11.1 |
| 8192 | STFT | −0.7 | −0.7 | −0.7 |
| 8192 | reassigned | −4.1 | −3.4 | −3.4 |
| 16384 | STFT | 0.2 | 0.2 | 0.2 |
| 16384 | reassigned | 2.0 | 9.5 | 33.9 |
| 16384 | synchrosqueezed | 3.7 | 10.3 | 34.4 |
| 32768 | STFT | 2.3 | 2.3 | 2.3 |
| 32768 | reassigned | 28.7 | 53.8 | 53.8 |
| 32768 | synchrosqueezed | 66.6 | 63.8 | 63.8 |

Read it this way:

* At **16384 points** (2.93 Hz bins, the tones 1.7 bins apart) the plain STFT shows one blob: nothing between the
  tones is even 1 dB below them. Reassigned with the default clean-up, the two lines stand 9.5 dB above the gap; with
  Lines, 34 dB. What the default leaves in the gap is the beat: once every 200 ms the two tones add up, and that
  energy at 52.5 Hz looks like a hit to the clean-up (its slope is 0.8 to 0.9). In the picture it is a row of short
  dots between two continuous lines, which is a fair picture of a beating pair.
* At **32768 points** the plain STFT only begins to separate them (2.3 dB); reassignment separates them by 54 dB.
* With windows **shorter than the beat** (4096, 8192) reassignment, rightly, puts the energy at 52.5 Hz: one window
  cannot tell the tones apart, so there is nothing to resolve. That is why the default window is long and
  multi-resolution keeps the highs sharp in time.

The engine tests assert the 16384-point case (STFT < 3 dB; reassigned and synchrosqueezed > 6 dB with the default
clean-up, > 25 dB with Lines) and the 32768-point one (STFT < 6 dB, reassigned > 40 dB).

**Cost**, analysis time per second of white noise (the worst case: every bin is audible), one core:

| setting | ms per second | share of a core |
|---|---|---|
| 16384 + multi-res, 80 columns/s (default) | 21.8 | 2.2 % |
| 16384 + multi-res, 200 columns/s | 23.8 | 2.4 % |
| 32768 + multi-res, 200 columns/s | 27.6 | 2.8 % |
| 4096, no multi-res, 80 columns/s | 14.5 | 1.5 % |

One frame's FFT and ratios: 78 µs at 4096, 360 µs at 16384, 840 µs at 32768. About 0.7 ms per panel frame at the
default, on the message thread, only while the panel is shown; the panel's header shows the live figure. The first
version (three real FFTs a frame, frames a column apart) cost 13 % of a core; S6 and S7 brought it down.

## 7. Tests

Engine (`tests/SpectrogramTests.cpp`): a pure tone's main-lobe bins land on its frequency within 0.01 bin, at the
frame's centre, with slope 0, and hold its energy (and synchrosqueezing's sum its amplitude); a click's bins land on
its time within 0.01 sample with slope 1; a tone draws one line at 0 dB with nothing a semitone away, where the plain
STFT smears; the 50 Hz + 55 Hz cases above; columns keep time with the signal; at most half a second is analysed per
push; the node passes its input through, gives nothing before its tap runs, then columns (with the tone's row the
loudest) and the mid's samples; it never allocates while processing.

UI (`ui/src/dock/spectrogram.test.ts`): decoding, the column ring (including frames longer than the ring), the row
grid against the engine's, pixel pooling (every row lands in a pixel and a one-row line survives), the colour maps
(each grows lighter with level, the app's map runs from its well to its accent, floor darkest, ceiling lightest), the read-out's frequency, note, level and time, and the frequency marks.

## 8. Later

* A side picture, or left and right, like the EQ's mid/side analyser.
* Zoom and scroll back through the history while frozen; a longer history.
* Moving the analysis to a worker thread if many Spectrograms are shown at once (each is ~2 % of a core).
* Chirp-aware clean-up (slopes between 0 and 1 belong to glides; they are kept by Off).
