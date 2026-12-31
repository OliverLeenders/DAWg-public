# Design: graph modulation

Status: **implemented, recorded after the fact, for review**. Modulation was built without a proposal being approved
first. This document records the decisions as the code implements them, numbered M1–M8, so the code's references
resolve and the owner can review them. The open questions are in section 4.

## 1. Goals

* Low-frequency control of parameters inside a track's graph: an LFO wobbling a filter cutoff, an ADSR ducking a
  plugin's volume from the track's notes or from an audio trigger.
* The same mechanism for built-in nodes and for hosted plugins.
* Patches survive chain edits in the inspector and round-trip through project files.

Non-goals (for now): per-note (polyphonic) modulation, which belongs to the voice-scope phase (phase12-voice-scope.md);
audio-rate parameter modulation; modulating toggles and choices without an order; modulation sources outside the track.

## 2. Decisions

**(M1) A modulation port type.** `PortType::modulation` carries a mono control signal, nominally -1..1, in an
ordinary audio buffer (both channels hold the same values). It connects only modulation outputs to modulation inputs.
The graph view draws it in its own colour with a dotted edge.

**(M2) Every effect and instrument has a pool of modulation inputs.** `withModulationInputs()` appends
`maxModulationInputs` (8) ports after a node's ordinary inputs, for every built-in effect, the synth, Faust nodes and
both plugin types. The pool is fixed so a connection's port index stays stable while slots are used and freed. Each
port is a **slot**, `GraphNode::modulations[port]`: a target parameter id (built-in or plugin), a depth -1..1 and an
active flag. The source is whatever is connected to the port; several sources on one port sum. A slot exists only
while something is connected (`pruneModulationSlots`); `setModulation` with an empty parameter removes it. New slots
start at depth 0, so assigning a target does not change the sound until the depth is raised. The graph view shows the
used slots plus the first free one.

A node may also declare **signal ports** among its ordinary inputs (`PortInfo::signal`; voice-instrument-roadmap.md,
A1): modulation ports it reads itself, per sample, from `ProcessContext::audioInputs`, where the engine sums their
sources as it does a slot's. A signal port is never a slot: it has no target, and the graph view always shows it, by
its name.

A built-in parameter can be a target unless it is a toggle, a choice without an order or marked not modulatable
(`ParamInfo::modulatable`, `ParamInfo::ordered`, `acceptsModulation()`). The LFO's Cycle is a choice with an order, from short to long
notes, and moves in whole steps (modern-bass.md, MB8). The gain's dB is such a trim: its Amplitude, 0..200 % around a
default of 100 %, is the one target, so tremolo, ducking and an amp envelope all use it. An envelope that opens a gain
from silence starts at Amplitude 0 % with a depth of +100 %. Format version 10 (`migrate9To10`) moves old slots on
the gain's dB to its Amplitude.

The graph view shows a depth as the amount a full-scale source moves the parameter, in the parameter's units:
"+100%" on the Amplitude, "+2.40 st" on an oscillator's pitch. A plugin parameter's depth shows as a share of its
range.

**(M3) The ADSR.** A modulation source with a note input and an audio trigger input (the trigger is also its key
input, so key sends from other tracks can drive it). One added in the graph or the dock is connected to the notes at once,
where there are any: the Sequencer, the Voice Input, or the note input of the component it is in (2026-12-31). Attack, decay and release in ms, sustain in percent. Attack,
decay and release are each a free curve segment like the LFO shape's (CurveShape::free): a cubic Bezier whose
handles point at one tension point, anywhere in the rectangle between the segment's ends (each handle as long as the
way to it, scaled by how far it lies along the line from the handle's node to the rectangle's opposite side:
`freeSegment` in `Curve.h`, since 2026-11-04), stored as two percentages across
it (50 % and 50 % is straight); a retriggered attack rises from the current level along its curve. Its dock panel
draws the envelope with draggable corners and handles, over its knobs; the inspector leaves the handles to the dock,
as it leaves the LFO's shape and zero position. It is
gated while any note is held (or the sustain pedal is down) or while the trigger is above -40 dB; overlapping notes
release only when the last one ends. One envelope per track (see the non-goals). Since B6
(voice-instrument-roadmap.md) a **Delay** holds the level before the attack, a **Hold** stays at the top before the
decay, and **Loop** starts the attack again from the sustain level each time the decay ends, while the gate is held;
the dock's graph draws the delay and hold flat, in narrower slots. An envelope with four levels and
four times is a node of its own, Stages (sound-nodes.md, ND1); one that goes through a row of values is Steps (ND17).

**(M4) The LFO.** A modulation source with the same two inputs. It runs free at a rate in ms, or tempo-synced with a
cycle picked as a note length: straight, dotted and triplet values from a 64th note to four whole notes. With sync on
and retrigger off it follows the timeline; otherwise note-ons (when retrigger is on) and the audio trigger restart it
at its phase. While the song is stopped a synced LFO runs on at the tempo there, so a wobble moves when one plays the
keys: with retrigger from the note, without it from where the song stopped (in a voice, from the note as well). When the
song plays again, one without retrigger goes straight to its place on the timeline. A synced Random keeps the tempo in
the same way. Its one-cycle shape is a curve over `modulationShapeTicks`, values -1..1 (`setModulationShape`),
edited in its device dock panel with sine, triangle, saw, ramp and square presets. The editor
(`ui/src/graph/CurveEditor.tsx`) is the one every one-cycle curve uses: the LFO's shape, the Oscillator's drawn cycle, the
Curve utility's remapping and the Waveshaper's drawn curve. A point that is added or dragged snaps, within 6 px, to the
quarter grid of both axes, the other points' heights and the neutral line (zero, or for the Curve and the Waveshaper
the diagonal where output equals input); the lines that hold it light up, and Ctrl/Cmd places it freely. Dragging
the line itself pulls a new point out of it, and the cursor shows what a press would take, over the whole area that
takes it: a point, a bend handle or the line. A drag
sends the curve at every step, so it sounds as it moves: the steps share a gesture id, which makes them one undo step,
and the command queue keeps only the newest step still waiting (a shape change only reconfigures the node, it never
recompiles). There is one mental model, the
curve: the Sine preset is four free segments each bent as close to a quarter sine as one tension point allows
(`lfoSineShape`, within 0.4 %), and an LFO with no shape plays that same curve rather than a true sine. A zero
position maps the shape onto -1..0, -1..1 or 0..1. The inspector shows the plain parameters; both show only the
rate or the cycle, whichever the sync mode uses. Early builds stored the cycle as `syncBeats`, a number of beats;
format version 8 (`migrate7To8`) turns it into the nearest note length. Its **Envelope** mode (B6) plays the shape
once from each note-on or trigger, over the rate or synced cycle, and stops at **Sustain** (a position across the shape,
marked in the editor) while the gate is held; let go, it plays on to the end and holds there, and before its first
trigger it rests at the start. At 100 % it plays through. Retrigger and Phase are the looping mode's and are dimmed.
**Delay** and **Fade** (B7) bring the output in after each note-on that isn't tied and each trigger: at its zero
position for the delay, then rising linearly to full depth over the fade.

The **Controller** (`dawg.controller`; voice-instrument-roadmap.md, A4) follows one controller from the controller
events on its note input: a CC (0..1), pitch bend (-1..1) or channel pressure (0..1), smoothed by a one-pole filter
of 0–500 ms so a 7-bit CC doesn't zipper. In a voice graph it starts each note from the controller's value when the
note started, which the Voice Instrument keeps for every controller.

**Random** (`dawg.random`; voice-instrument-roadmap.md, B1) takes notes and an audio trigger like the LFO. **On
trigger** draws a value at each note start or rising trigger edge; **Stepped** draws one per period, at a rate in ms or
a synced note length, restarting the period on a note; **Smooth** joins values by a Catmull-Rom curve at that rate.
**Steps** quantises to 2–24 levels across -1..1, **Smoothing** (0–2000 ms, one-pole) glides the stepped modes' jumps,
and **Zero** maps -1..1 as the LFO's does. Its values come from the node's seed (A3), so a note gets the same ones on
every play unless **New per play** is on.

The **modulation utilities** (B3) read modulation on signal inputs (A1) and give one modulation output, clamped to
-1..1 where they compute: **Math** (`dawg.math`) scales, offsets and inverts In, then adds, multiplies, or takes the
minimum or maximum with B (Off by default, since an unconnected B reads 0); **Curve** (`dawg.modCurve`) remaps In from
-1..1 across its drawn curve (`modulationShape`, not cyclic), a straight line when none is drawn; **Quantise**
(`dawg.quantise`) rounds to steps per unit, or treats In as a pitch signal (240 semitones a unit around C4) and moves it
to the nearest key of a scale and root; **Slew** (`dawg.slew`) limits how fast its output follows, a whole swing from
-1 to 1 taking the rise or fall time. All are modulation sources to the chain: they sit outside it, and the modulation
column adds them.

**Voice Info** (`dawg.voiceInfo`; B5) tells a voice where it is: **Voice** is the slot's index among the Voice
Instrument's voices, **Round robin** counts the notes the instrument started modulo a cycle of 2–16 (each note into the
one voice of Mono and Legato counts), and **Unison** is the slot's place among the copies one note starts. Each output
steps at the note-on and is scaled to 0..1 or -1..1 (**Range**); a lone index is 0 either way. Outside a Voice
Instrument it counts the notes it sees itself and the other two read 0. Its three outputs are chips in its panel, each
dragged onto a knob, as Note Expression's are.

The **Envelope Follower** (`dawg.envelopeFollower`; B8) turns audio into modulation: it follows the louder of its
**In** (wired in the graph, a voice's own sound in a voice graph) and its **Key**, the key input other tracks' key
sends feed (sidechain.md, K4), with a one-pole **Attack** and **Release** and a **Gain** in dB; the output is 0..1.

**(M5) Applying modulation.** Once per block, just before the target node runs, the engine samples each slot's
source at the middle of the block, applies the target's polarity, multiplies by the depth and adds the result,
scaled by the target's range or, for a very wide one, a smaller span it declares (plugin parameters are normalised 0..1), to a **base** value. Since 2026-11-09 a frequency is modulated in octaves and another skewed parameter along its knob (macros-and-modulation-column.md, MC1 to MC3); linear parameters keep this rule. Slots on one parameter sum
before it is written once. The base is the parameter's unmodulated value: when the parameter differs from what
modulation last wrote (a manual edit or automation), that value becomes the new base, so automation and modulation
combine. The base belongs to the slot and is kept across recompilations, and so is its depth: changing a depth only
stores it in the slot's shared state, without a recompile, so dragging a depth stays cheap (2026-11-15). A slot at depth 0, or inactive, writes the
base; a removed slot hands a plugin parameter back at its base once (built-in parameters are set from the model on
every compilation anyway). A built-in target also gets its modulated value at every sample of the block
(`ProcessContext::modulatedParams`), around the same base. A node can follow that instead of the block-rate value:
the filter does for its cutoff, with 1 ms of smoothing instead of the 20 ms it gives manual and automated changes,
so a ramp LFO's or an envelope's jump stays a sharp attack. The gain (gain and amplitude) and the utility (gain, pan
and width) follow it the same way (`modulationSmoothingSeconds`), so an ADSR on a gain is a sample-accurate amp
envelope. The gain's Exact switch leaves the smoothing out, for a drum's first moment (drum-synth.md, DR19).

**(M6) Modulation polarity.** A built-in parameter declares which half of a source it accepts
(`ParamInfo::modulationPolarity`): bipolar, positive or negative. A unipolar target ignores the other half and uses
the depth's magnitude. The Loop Reverb passes its parameters' own declarations through; the gain's Amplitude, which
once accepted only the negative half, is bipolar since format 10, so it can rise to 200 %. Plugin parameters are
always bipolar.

Note Expression (phase12-voice-scope.md, V2) is a third source: a note's pitch, pressure, timbre, velocity and
gate as five outputs.

**(M7) Sources are extras in the chain view.** The inspector's chain ignores modulation sources and modulation edges:
a track with an LFO still shows a simple chain, and rewiring the chain (insert, reorder, remove) keeps modulation
connections and slots. Sources are added in the graph view, not as chain inserts; a custom graph lists them in their
own inspector section.

**(M8) The ADSR's own parameters are targets (2026-12-19).** The ADSR has the pool of modulation inputs (M2) after its
two inputs, so velocity can set its attack, or an LFO its release. Its times and the sustain follow their modulation at
every sample, so a value that arrives with a note counts from that note's first sample, per voice in a voice graph; the
curve handles follow once per block. A longer attack for harder notes is Note Expression's Velocity on Attack with a
positive depth, a shorter one a negative depth. An ADSR with such modulation that drives a CLAP plugin's parameter runs
once for the track rather than per note (clap-hosting.md, C10), as its sources do.

**(M9) Long and constant-rate releases (2026-12-27).** Decay and Release reach a minute, not 10 s: a low note of an
electric piano takes that long to fade, and Pitch on the Decay lengthens it further. The knobs' middle moved to 1.26 s,
which keeps their curve below 10 s what it was, so 10 s now lies 76.7 % of the way along. Project format 19 scales the
modulation depths, automation lanes and parameter links on the two by that, and the depths in saved components, so they
reach the same times. Two things differ: modulation that was stopped by the end at 10 s goes on past it, and a MIDI
controller sweeps the whole minute. **Rate** (`constantRate`, off by default) makes the release fall at a constant rate:
Release is then the time of a fall from the top, and one from a lower level takes its share of it, as FM synths' and many
analogue envelopes do. With its handle bent, the whole bend is played in the shorter time.

## 3. Limits

* Block rate: apart from the parameters that read the per-sample values (the filter's cutoff, the gain, and the
  utility's gain, pan and width), the applied value steps once per block, so a fast LFO on a sensitive parameter can
  zipper at large buffer sizes, and a jump in the source lands up to a block early or late and is then smoothed.
  Built-in nodes smooth most parameters; plugins do their own smoothing or not.
* One LFO or ADSR state per node, not per note, until the voice scope (phase12-voice-scope.md) runs them per voice.
* A tempo-synced LFO without retrigger switches to its free-running phase while an audio trigger is held, then back to
  the timeline, which can jump.

## 4. Questions for the owner

1. Are the decisions above the intended behaviour, in particular depth scaled by the whole parameter range (M5) and
   the per-parameter polarity (M6)?
2. Should modulation be smoothed or run at a finer rate than per block for built-in nodes?
3. ADSR sustain changed from 0..1 to 0..100 % to match the other percent parameters; ADSR sustain values saved by
   earlier development builds now read as a hundredth of what they were.
