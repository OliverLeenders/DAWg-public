# Design: the Oscilloscope

Status: **implemented**. The decisions are numbered O1–O6.

## 1. Goals

* A utility node (`dawg.oscilloscope`, "Oscilloscope") that passes its input through untouched and draws its waveform,
  held still by a trigger: a tone's cycle stands, a drum hit stays on screen.
* From half a millisecond to two seconds across, so both a single cycle of a lead and a whole kick fit.

Non-goals: an external trigger (a key input), an X/Y view, measuring cursors.

The Spectrogram's waveform view (spectrogram.md, S11) is the other way to look at a waveform: it scrolls, and keeps the
last 20 seconds to zoom into.

## 2. Decisions

**(O1) A pass-through utility, in voice graphs too.** One stereo input and output, no modulation inputs. Unlike the
Spectrogram it may sit in a voice graph, after an oscillator or an envelope, where its panel shows one voice: the one
every panel there shows (a sounding voice first; `MainComponent::emitAnalysis`). When the panel moves to another voice
the picture starts afresh, so the first few hundredths of a second of that note can be missing.

**(O2) The engine sends samples, the panel does the rest.** The analyser tap records the node's output while its panel is
shown, and each panel frame carries every sample since the last one, both channels, as base64 of 32-bit floats: about
half a megabyte a second at 48 kHz. Finding the trigger and drawing are in the UI (`dock/oscilloscope.ts`,
`dock/samples.ts`), so the window, the gain and the trigger act on what is already there.

**(O3) Three triggers.**

* **Edge** (the default): the mid rises through **Level**, after having been under half of it, so noise at the level
  doesn't trigger twice. A sweep ends before the next can start. With no edge for 0.3 s the picture runs free, so
  silence isn't a frozen picture.
* **Hit**: the mid passes Level either way after 30 ms under it, longer than half a cycle of any bass note, so a kick
  triggers at its start and not on its own swings. The hit stays until the next one.
* **Free**: the newest samples, always.

A tenth of the window lies before the trigger, whose time is the axis' zero. A window of 150 ms or more is drawn as it
arrives; a shorter one once it's complete, as it would flicker.

**(O4) The wheel zooms in time.** It changes **Time**, one undo step per turn of the wheel. **Freeze** holds what was
caught: the wheel then zooms about the pointer, and dragging moves along the last 10 seconds. Leaving Freeze starts
afresh, since nothing is kept meanwhile.

**(O5) Drawing.** Two samples a pixel or more: each column's range, joined to the next so a steep edge has no gaps.
Fewer: a line through the samples, with a dot on each from six pixels a sample. The line is straight from sample to
sample, not the band-limited curve a converter plays. **Channels** draws the mono sum, or left and right over each
other.

**(O6) The read-out** gives the time from the trigger, and the mono sum's value in percent and dB.

## 3. Parameters

None changes the sound, so none is a modulation target.

| id | name | range | default |
|---|---|---|---|
| time | Time | 0.5–2000 ms | 20 ms |
| gain | Gain | −12 to +48 dB, of the picture only | 0 dB |
| trigger | Trigger | Free, Edge, Hit | Edge |
| level | Level | 0–100 % of full scale | 5 % |
| channels | Channels | Mono, Left and right | Mono |

## 4. Tests

Engine (`tests/SpectrogramTests.cpp`): the input passes through, and the panel gets every sample of both channels once.
UI (`ui/src/dock/oscilloscope.test.ts`, `samples.test.ts`): a tone triggers at the same point of its cycle, short
sweeps wait until complete, silence runs free, each of two kicks triggers once at its start and stays, the ring, column
ranges and time marks.
