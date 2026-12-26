# Node displays

Status: **implemented** for the modulation sources (LFO, ADSR, Curve, Random, Slew), the Filter and EQ, the shapers
(Saturator, Clipper, Waveshaper, Bit Crusher), the dynamics (Compressor, Gate, Expander) and the patterns (Arpeggiator,
Step Sequencer). The Oscillator's node shows its cycle with a few controls (OscillatorStrip, from its own work). The decisions are numbered D1–D6.

## 1. Why

A graph full of modulation sources reads badly: three LFOs and two envelopes look the same, so telling the slow sine
from the snappy pluck means opening each one. A small picture on the node, under its ports, shows what it does at a
glance. The voice graph gains most, since that is where modulation is wired.

## 2. Decisions

**(D1) A display shows a shape that reads at node size and is drawn from the node's settings.** About 100 × 30 units,
stretched to the node's width. Static pictures cost nothing while the graph is open (the Filter's and EQ's ask the
engine for their curve once, and again only when a parameter changes). A live picture would keep the
node's analysis feed running for as long as the graph shows it, so live ones (a level bar, a phase dot) are left for
nodes where they pay for that, and each needs its own decision.

**(D2) The node and its panel draw from the same geometry.** `ui/src/graph/modShapes.ts` holds the shapes as pure
functions into a unit box. The ADSR's dock editor and its node display both lay out the stages with `adsrStages` and
draw them with `adsrLine`; the LFO and the Curve sample the same curve (`node.modulationShape`, or the Sine and the
straight line their engine nodes play with none). The Filter and EQ show the response curve their panels draw, asked of the engine with the same `nodes.response`
call (`useResponse`), so there is no second filter model in the UI; the Saturator, Clipper, Waveshaper and
Compressor likewise show the transfer curve the engine gives their panels. The Gate, Expander and Bit Crusher draw from
the functions their panels use (`dynamicsCurves.ts`, `bitCrusher.ts`). So the node never disagrees with its panel.

**(D3) What each source shows.**

| Node | Picture |
|---|---|
| LFO | One cycle of its shape, its zero line where Zero puts it; in Envelope mode a mark at the sustain point |
| ADSR | The envelope, filled to its floor: delay, attack, hold, decay, sustain and release, curves bent as set; stretched to the node's width, where the panel keeps room for each stage at its longest |
| Curve | Its input across, its output up, with the centre lines |
| Random | An example of its values: held steps (Stepped), steps at uneven times (On trigger) or glides (Smooth), snapped to its Steps, with Smoothing rounding the corners; the values come from its seed, so the picture is stable, though not what a performance plays |
| Filter, EQ | The frequency response, 20 Hz to 20 kHz on the panels' log axis, ±24 dB (the panels' range) with 0 dB across the middle and filled to it, faint lines at 100 Hz, 1 kHz and 10 kHz; an EQ with bands on the mid or side only draws the side faint behind |
| Saturator, Clipper, Waveshaper | The transfer curve, input -1..1 across and output up, the output axis following the curve's peak as on the panels (the Saturator's zooming in below 1 too), the identity dashed and the centre lines faint |
| Bit Crusher | Its staircase over -1..1, each value held until the next, the identity dashed |
| Compressor | Its curve over -60..6 dB in and out, the identity dashed |
| Gate, Expander | Their curves over -80..6 dB: the Gate stepping up at its (open) threshold from its floor, the Expander bending under its threshold with the knee |
| Arpeggiator | Its pattern from C E G, as its panel shows until keys are held: a little piano roll, time across and pitch up, with its mode, octaves, gate and swing; laid out by `arpBars`, which the panel now draws from too |
| Step Sequencer | Its first pattern (A) as its panel's grid: rows down, steps across over the steps the panel shows, each as long as its length and as bright as its velocity; faint lines on the beats (`stepBars`) |
| Slew | A jump up and back down (faint, dashed) and its output, climbing in the Rise time and falling in the Fall time at the engine's constant rate |

A transfer curve or a pattern gets a taller box (48 px against 30) so its slopes or rows read. The Step Sequencer shows
pattern A, since which pattern plays depends on the clip under the playhead; its tooltip says how many there are. Nodes whose panel draws no curve (the
Limiter's shows gain reduction over time; Math and Quantise have knobs only) get no display: the node shows what its
panel shows, never a second model.

Random's smoothing is drawn as a share of a step: of the rate when it runs free, of a nominal half second when synced.

**(D4) Colours from the tokens.** A modulation shape in `--mod`, the colour of modulation curves throughout; a
response in `--accent`, as its panel draws it; the box in
`--lcd`, the display well; the zero line in `--border-strong` and marks dashed in `--text-faint`.

**(D5) Left out when unreadable.** Below a zoom of 0.55 the node draws no display, so a zoomed-out graph stays a clean
map of boxes and cables. Its place stays, so a node has the same size, and its cables the same ends, at every zoom.

**(D6) No interaction.** The display is a picture: editing stays in the panel, which has the room for handles. The
node's tooltip says what the picture shows.

## 3. Next

The proposed set is done.
A live phase dot on the LFO and a stage marker on the ADSR need the engine to report them; they would come with a
telemetry entry for modulation sources.

## 4. Tests

`ui/src/graph/modShapes.test.ts`: curve sampling and zero heights; the ADSR's layout matching its editor's (three
slots and the plateau fill the width, a delay and a hold narrow the rest) and its corners; Random snapped to its levels,
stable for a seed, glides in order; the Slew's rise and fall in proportion; which nodes have a display; the LFO's
envelope mark and zero; the ADSR drawn from its parameters; a response on the log axis, clipped at the range, with an
M/S EQ's side behind; which nodes have a display (not the Limiter, Math or Quantise); the shapers scaled to their peak as
their panels are; the Compressor over its dB range; the Gate's step and the Expander's 1:ratio under the threshold; the
Bit Crusher's few levels; the arpeggio's notes placed by step, gate, swing and pitch; the Arpeggiator's rows over its
octaves; the step sequencer's lit cells with their velocity and length, its beat lines, and none without patterns.
