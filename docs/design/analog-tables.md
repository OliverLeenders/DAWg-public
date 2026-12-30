# Design: wavetables of analog synths

Status: **the two ladder tables are built** (2026-12-29, `engine/src/LadderTables.cpp`), on the owner's word after hearing sketches of them. The
owner has heard the built ones and found them good. **Four tables of the oscillators' own waves are built too** (section 4,
`engine/src/AnalogTables.cpp`), and the owner has heard them and keeps all four. **A recording can be cut at each of its
cycles** (section 5). None of this has been tried in the running app. The Acid sweep is proposed. The decisions are numbered
AT1 to AT8 and summarised in section 6.

## 1. What a table can hold

A wavetable holds single cycles, and Position moves through them. Of an analog synth it can hold:

* **the shape of its waves,** which are never the textbook's: a Moog's saw bends like a part of a sine and takes a moment to fall back;
* **what its filter and its overload make of a wave that is held,** at every cutoff: the peak, the thinner bass, the harmonics that the
  filter's transistors add.

It can't hold what isn't the same in every cycle or depends on what came before: drift, noise, two oscillators beating against each other, a
filter that sings at its own pitch, or how a filter answers a very fast sweep. DAWg has live nodes for those (Random, Noise, Unison, the
Filter's Ladder, Diode and Sallen-Key modes), and a table doesn't replace them.

What a table is better at:

* **Each unison voice gets a filter of its own,** in one node. Seven copies from the Driven ladder table, moved by an LFO, take 2.4 % of a core;
  seven oscillators with a live Ladder each, held still and not oversampled, take 3.2 %, and seven times the nodes.
* **Distortion inside the filter costs nothing while it plays,** however exact the model is, because it was worked out before.
* **It is an oscillator.** It can be FM source or target, folded, synced, or morphed.

## 2. Three ways to make one

| | How | For | Against |
|---|---|---|---|
| A. Measured formula | Take a published measurement of a wave and build the cycle from its formula | Exact where someone has measured, tiny, no rights in question | Only a few waves are published |
| B. Solved circuit | Write down the circuit's equations and run them on a held wave until each cycle repeats the last | Any setting, clean, no noise, ours; parts can be varied | Right only as far as the model is; needs something to check it against |
| C. Recording | Cut a recording of a real synth at each cycle | The real thing, with every quirk | Needs the synth, a clean recording and the right to use it; brings noise and the recorder's sound with it |

**Recommended (AT1): B, with A for the raw waves, and C as a feature for the user's own recordings, not as a source for the tables we ship.**

* **Rights (AT2).** What we ship is computed by us from published circuits and measurements. A free collection of single cycles exists (Adventure
  Kid), but the places that describe it disagree on whether it is CC0 or CC BY 3.0, so it isn't used before its own page has settled that. Tables cut
  from commercial sample packs or taken from other synths are out. Names describe what a table does ("Ladder sweep") and carry no maker's name.
* **Worked out on first use, not shipped as files (AT3),** as the other built-in tables are. The two ladder tables take about 0.1 s each, once
  while the program runs, on four threads.

## 3. The model

**The saw (AT4).** Pekonen and others recorded a Minimoog Voyager's saw at 47 pitches from 86 Hz to 8.3 kHz, straight from the oscillator. It is close to
a cosine whose phase takes the part P of the cycle for its rise and the rest for its fall, with P = 0.9924 − 0.0000215 f₀ up to 4 kHz: the fall
takes about 1 % of the cycle at 110 Hz and about 5 % at 2 kHz. A table keeps one P, that of its reference note. That is right for a bass and
slightly too bright at the top of the keyboard.

**The ladder (AT5).** Four stages in a row, each of which charges a capacitor through a pair of transistors:

    y₁' = ω (tanh (x − k y₄) − tanh y₁),   yₙ' = ω (tanh yₙ₋₁ − tanh yₙ)

with voltages in units of twice the thermal voltage. The pair's tanh follows from how a transistor's current grows with its voltage; the papers in
section 7 that use the same model couldn't be opened, so it isn't checked against them.

DAWg's live Ladder has one tanh around the whole loop. Here each stage has its own, which rounds the wave between the stages too. The equations are
solved with a Runge-Kutta step of the fourth order, 2048 steps a cycle. Each frame starts from where the last one ended, and runs until two
cycles differ by less than a hundred-thousandth of their level. Below self-oscillation (k = 4) there always is such a cycle. The diode ladder and the
Sallen-Key can be solved the same way from the equations of sound-nodes.md, ND8.

**Checking it (AT6).** Three checks, before a table goes in:

1. With a quiet input the harmonics have to match the ladder's formula, 1 / ((1 + s)⁴ + k), to a tenth of a decibel.
2. Twice as many steps must not change a harmonic that can be heard by more than a tenth of a decibel.
3. By ear, against a recording of the real thing. That needs one from the owner, or one whose terms allow it.

The built tables meet the first within 0.01 dB, and the second within 0.04 dB on every harmonic down to 60 dB below the fundamental, at the
highest cutoff with the hard drive. (The prototype's simpler steps were up to 3 dB out there.) Both are tests. The third is still to be done.

## 4. The tables

| Table | Position | Made with |
|---|---|---|
| **Analog waves** (built) | triangle, shark tooth, saw, square, wide pulse (30 %) and narrow pulse (15 %), one every 20 % | A for the saw; the others from the saw through a model of the wave shapers |
| **Chopped saw** (built) | from the whole saw to two slices that are each on for a tenth of their half | a switch, on and off twice a cycle |
| **Acid square** (built) | the note that the circuit is solved for, C1 to C5 | B |
| **Folded sine** (built) | the sine's level into six fold stages, 0.15 to 3.9 V | B |
| **Ladder sweep** (built) | cutoff from the second harmonic to the hundredth, evenly in pitch; resonance 2.6 of 4, the saw's peak at 1.2 | A + B |
| **Driven ladder** (built) | the same with resonance 3.7 and the saw's peak at 3 | A + B |
| Acid sweep | the diode ladder's cutoff, square wave | B |

What building the two ladder tables showed:

* **They need 128 frames, not 64.** A resonance rings many times within a cycle, so its phase moves quickly with the cutoff, and two neighbours
  cancel in part halfway between them. With 64 frames the driven table lost up to 7 dB there in a third of an octave around the resonance; with
  128 it is 1.2 dB or less in 95 % of the cases and 4.4 dB in the worst, and the whole level moves by less than 0.05 dB. They take 10 MB each
  while a project uses them, twice as much as the others.
* **More drive hides the resonance.** With the saw's peak at 3 the resonance stands 2 to 3 dB above the rest, with it at 5 only 1 dB, because an
  input pair that is bent all the way passes on none of the feedback. A clear resonance needs little drive: Ladder sweep has 4 to 6 dB.
* **The levels stay as the circuit makes them.** The frames aren't evened out as Growl's are; they differ by about 1.5 dB.
* **The cutoff follows the note,** as a synth's filter does with full key tracking.

### The oscillators' own waves

**Analog waves** follows the six waves of a transistor synth. What is known of them, and what is a choice of ours:

* The saw is the measured one (AT4).
* The triangle is that saw's rise, folded at its middle. So it has a pointed top and a round bottom, and even harmonics that a textbook triangle
  lacks. A real shaper leaves a small spike where the saw falls back; ours has none, as no measurement of it was found.
* The shark tooth is halfway between the two. Real ones are described as a mix of saw and triangle, without the shares.
* The square is the saw against a level, with a gain of 40, so its edges take a hundredth of the cycle or more. The Minimoog's service manual gives
  50 % to 15 % for the pulse widths; 30 % for the wide one is ours. A capacitor behind the shaper lets the flat parts sag, with its cutoff at 0.06
  times the note's frequency, which is a choice too.
* It has 61 frames, so that each wave is a frame of its own, and the panel's Position snaps to them and names them.

**Chopped saw** is the wave behind the "hoover" sounds of the early nineties: a pulse an octave above the saw switches it off for a part of the
time. People who looked at the original describe it as the saw let through or pulled to zero, and that is what the table does. How narrow the pulse
gets there is not known. The table gets quieter as more is switched off, by 8 dB at the end. It needs a sub and several voices to sound like
the famous ones.

**Acid square** solves the one-transistor stage that turns the acid synth's saw into a square: the saw goes to a PNP transistor's base through 100 k with
10 k and 10 nF beside it, the emitter hangs on 12 V by 22 k with 1 uF to ground, the collector on 5.333 V by 10 k. The transistor is Ebers and Moll's, each
step is solved with Newton's method, 2048 steps a cycle.

* The parts come from a circuit simulation that a forum member published, not from the service manual itself.
* **The width of the square changes with the note,** because the emitter's capacitor settles elsewhere. Another project's simulation, which uses the
  service manual's values, gives 58 % at C1, 50 % near C2, 41.7 % at C4 and 36 % at C5. Ours gives 57.0, 50.0, 41.4 and 35.8 %. The top of the saw,
  11.5 V, was picked from four tries to match that, so one number was fitted to four; it is no comparison with a real unit.
* On low notes one edge is round and the flat top sinks; on high notes it is closer to a plain pulse. That is why Position is the note. A Note
  Expression on Position makes it follow the keyboard.

**Folded sine** is a sine through six diode stages in a row, each of which turns back what goes past its threshold. The stage is solved exactly, from
the parts and diode constants in the paper of section 7. With alike diodes there are only odd harmonics. It has 128 frames, as the folds move quickly.

The checks of AT6 are tests here too: the acid square with eight times the steps, the fold stage against its diodes' law, the widths of the pulses. The four take
between 1 and 75 ms to work out, once. None has been compared with a recording.

## 5. A user's own recordings (AT7)

**Built** (2026-12-29, `engine/src/CycleCutter.cpp`), and the owner has heard examples and keeps it. The Oscillator cut a loaded file every 2048
samples, so a plain recording of a held note came out as nonsense. **Frame size** has a sixth choice now, **Each cycle**:

1. **The period.** The audio is compared with itself a lag later, at up to 100 places through the recording, between 20 Hz and 2 kHz. The note's
   period is the median of what the places say. The first lag at which the likeness reaches 97 % of its highest counts: with 90 % a filter that
   rings on the fifth harmonic was heard as a note of its own, on a stock sound (Rubber Acid).
2. **The places.** Up to 256, evenly from where the note begins to where it has died away. Each measures its own period again near the note's, so vibrato and
   drift don't blur it. A place without a pitch, or 40 dB below the loudest, is left out.
3. **The cycle.** It is read between the samples and fades from the cycle after the place to the one before it, so its end meets its start.
4. **The turn.** Each cycle is turned to where it is most like the one before, so neighbours don't cancel. The first starts at its fundamental.
5. **The level.** All are brought to the same RMS level.

Three things differ from the proposal:

* **Nothing is written to the project.** The choice is a setting of the node and the recording stays as it is, so it can be changed back. The cut
  takes 0.3 to 0.4 s for a six-second recording, in the background, each time the project is opened. Only the first 60 s are looked at.
* **The pitch editor's detection isn't used,** as it is made for voices and hears nothing below about 40 Hz.
* **A dropped recording sets the choice by itself.** A file that names no frame length and isn't a multiple of 256 samples long is taken for a recording.
  A file that names no length and is a multiple of 256 samples long leaves the setting as it was, so after a recording it has to be set back by hand.

A recording without a steady pitch is cut every 2048 samples, as before; the panel doesn't say so. In a sound with a sub-oscillator the sub is the
first harmonic, so its table plays the rest an octave high: Transpose takes it down.

On held notes of 24 stock sounds at four pitches, the detection found the note in 80 of 96 cases and the octave below it in the other 16. Those are the four
sounds with partials there: Drawbar Organ, Screamer, Slow Sweep and Tubular Bells. The tests cut made-up recordings with known harmonics, with vibrato and drift, and the Driven
ladder table itself played as a slow sweep, whose harmonics come back within 1.5 dB.

A slow filter sweep on any synth the user owns becomes a table this way: record one long low note and drop it on the Oscillator. This is also how our solved
tables can be compared with the real thing (AT6), which is still to be done.

## 6. Decisions

| | |
|---|---|
| AT1 | Solve circuits; use published measurements for the raw waves; recordings are for the user's own tables |
| AT2 | Ship only what we compute ourselves, under names that describe it |
| AT3 | Work tables out on first use |
| AT4 | The saw follows the measured Moog one, at one reference note |
| AT5 | The ladder has a tanh in every stage and runs until its cycles repeat |
| AT6 | Three checks: the formula, twice the steps, a recording |
| AT7 | A recording dropped on the Oscillator is cut at each of its cycles, by a setting and without a new file |
| AT8 | The oscillators' own waves: Analog waves, Chopped saw, Acid square and Folded sine; what isn't measured is written down as a choice |

## 7. Sources

* J. Pekonen, V. Lazzarini, J. Timoney, J. Kleimola, V. Välimäki: [Discrete-Time Modelling of the Moog Sawtooth Oscillator
  Waveform](https://mural.maynoothuniversity.ie/4185/1/VL_Discrete-time.pdf), 2011, equation 6 for P.
* S. D'Angelo, V. Välimäki: [Generalized Moog Ladder Filter](https://aaltodoc.aalto.fi/server/api/core/bitstreams/7ebb6719-8c32-4e23-97ce-b6ebac589990/content),
  2014, for a tanh in each stage. Only its search summary was read: the site refused the paper on 2026-12-29.
* A. Huovilainen: [Non-linear Digital Implementation of the Moog Ladder Filter](https://dafx.de/paper-archive/2004/P_061.PDF), 2004. The site didn't
  answer on 2026-12-29, so this one is still to be read.
* F. Esqueda, H. Pöntynen, J. Parker, S. Bilbao: [Virtual Analog Models of the Lockhart and Serge
  Wavefolders](https://www.mdpi.com/2076-3417/7/12/1328), 2017, for the fold stage and its parts. Read in part, the stage's equation through a summary; the
  test checks it against the diode's law instead.
* The acid square's parts: a netlist in a [KVR forum thread](https://www.kvraudio.com/forum/viewtopic.php?p=7444782). Its widths by note:
  [jc303, pull request 45](https://github.com/midilab/jc303/pull/45), its description only, no code.
* The chopped saw: a [KVR forum thread](https://www.kvraudio.com/forum/viewtopic.php?t=420194) in which the posters don't agree on every detail.
* Pulse widths of 50 % to 15 %: the [Minimoog service manual](https://www.scribd.com/document/471763987/Moog-Minimoog-Service-Manual-pdf), seen only in a
  search result's excerpt.
