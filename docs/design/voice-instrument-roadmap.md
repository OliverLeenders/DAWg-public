# Plan: what the Voice Instrument is missing

Status: **in progress** (2026-12-07). A1–A8, phase B and C1–C4 are built; the rest is a proposal. The architecture items, A1–A8,
come first; the features in phases B–E are built on them. Each item is sized S (a day or less), M (two to four days)
or L (a week or more).

## 1. Where it stands

A Voice Instrument (phase12-voice-scope.md) runs its voice graph once per note, 16 voices, stealing the oldest. In
the graph:

* **Oscillator:** sine, triangle, saw, pulse (polyBLEP) and white noise; pitch, coarse, fine, pulse width, level,
  unison up to 8 with detune and spread, start phase, random phase, free phase. It has no inputs but the modulation
  pool.
* **Note Expression:** pitch, pressure, timbre, velocity and gate, as modulation outputs.
* **ADSR** with curved segments; **LFO** with a drawn one-cycle shape, free or tempo-synced, retrigger and phase.
* The **Filter** (low-pass, high-pass, band-pass, notch, 12–48 dB), Faust, and most built-in effects.

What limits the features below:

* **Modulation inputs are parameter slots only** (modulation.md, M2). A node can't take a modulation signal as a
  signal, so there can be no node that adds, multiplies or reshapes modulation.
* **Modulation is applied at block rate**, with per-sample values only for the filter's cutoff, the gain, the utility
  and the oscillator's pitch, fine, pulse width and level (M5). Audio-rate parameter modulation is a non-goal.
* **Controller events never reach a voice:** the Voice Instrument drops them ("for plugins only",
  `VoiceNodes.cpp`), so the mod wheel, other CCs and channel pressure can't modulate anything in a voice.
* **The engine has no randomness policy.** Each node that randomises (the oscillator's random phase, the Sampler's
  takes) keeps its own generator.
* **The voice allocator is fixed:** 16 voices, steal the oldest, no mono, legato or unison modes.
* **The oscillator is two-point polyBLEP without oversampling:** a saw aliases at −28 dB at 1.7 kHz. That is fine
  for virtual analogue, but FM, hard sync and wavefolding alias much more.

## 2. Architecture (first)

**(A1) Signal inputs for modulation.** Add a second kind of modulation input: a **signal port**, read by the node as
its value per sample, beside the parameter slots of M2. A node declares signal ports in its `PortInfo` list (a flag on
`PortInfo`); several sources on one signal port sum, as on a slot. The compiler gives each signal port a per-sample
buffer, filled from its sources at their per-sample values. The graph view draws a signal port like a modulation
port, labelled by name rather than by the parameter it targets. This is what every modulation utility (B3), the
random node's trigger and value inputs (B1) and the envelope follower's output path need. **M.**

*Built:* `PortInfo::signal`. The compiler already summed every modulation port's sources into a per-sample buffer in
`ProcessContext::audioInputs`, for slots and signal ports alike, so it needed no new buffers: a signal port is only
kept out of what treats a port as a slot (assigning a parameter, a source dropped on a knob, compiling a slot). The
port list sent to the UI carries `signal: true`, and the graph view always shows such a port, by its name, without a
target picker. No built-in node has one yet; the first come with phase B.

**(A2) Audio inputs on sources.** Sound generators may take audio inputs: the oscillator gets **FM** and **Sync**
inputs (C2, C3), and a two-input **Ring Mod** node multiplies its inputs (C4). These are ordinary audio ports, so the
voice graph's per-voice cables already carry them; what's new is a generator with inputs, and the compiler ordering
an oscillator after the one that drives it. Audio-rate modulation stays limited to these dedicated inputs: there is
still no audio-rate modulation of arbitrary parameters (M5 stays). A cycle (two oscillators modulating each other)
stays impossible, as everywhere in the graph; the oscillator gets its own **Feedback** amount for self-modulation
instead. **S** (the ports and ordering); the features are in phase C.

*Built, by what was there:* the graph compiler orders every node after the sources of all its inputs, in voice graphs
as in track graphs, so a generator with an audio input needs no engine change. The FM, Sync and Ring Mod ports are
added with their features (C2–C4).

**(A3) Randomness that repeats.** One rule for every random source: a generator per node instance, seeded from the
node's id, the voice's note id and a per-node **Seed** parameter. So a note gets the same random values every time
the project plays or exports, and changing the seed gives new ones. A **New per play** toggle on a node opts out (a
seed from the clock). The oscillator's random phase and the Sampler's random takes move to the same generator
(`dawg/Random.h`: a small, allocation-free generator, xoshiro128 or PCG32). **S.**

*Built:* `dawg/Random.h` holds a PCG32 generator and `mixSeed()`. The graph compiler gives each node instance an
identity from its track and node ids (every voice slot's copy the same one), and a voice slot tells its nodes the id of
the note it starts before it resets them (`Node::seedForNote`). `Node::randomSeed()` mixes the two with the node's
own seed. The Oscillator (random phase, free phases, noise) and the Sampler (random takes) have **Seed** (0–999) and
**New per play** parameters; the Sampler on a track, which plays all the notes itself, mixes in each note's id too.
The take after the last still depends on the take before it, as before (TL2), so takes repeat from one play to the
next when it starts at the same place.

**(A4) Controllers in voices.** The Voice Instrument passes `controller` and `sustain` events to every voice slot,
sounding or not, and remembers each controller's last value, so a voice that starts later reads the current value. A
new **Controller** source reads one of them: a CC number, pitch bend or channel pressure, as a modulation output in
voice and track graphs. Release velocity goes into the voice events too, for a **Release velocity** output on Note
Expression (appended as port 5, so the existing port indexes stay). **M.**

*Built:* the Voice Instrument keeps every controller's last value (`VoiceSlotInfo::controllers`, which a slot's nodes
read through `ProcessContext::voiceInfo`) and routes each controller event to every voice that sounds; a voice that
starts later starts from the kept values. Controller events are dropped only when a slot's event queue is nearly
full, so they never push out a note event. The **Controller** source (`dawg.controller`) follows a CC (its number a
parameter, the mod wheel by default), pitch bend or channel pressure, with 0–500 ms of smoothing; it is in the
modulation column's Add menu. Release velocity is the released note's `CompiledNote::releaseVelocity`, 0 before any;
to a plugin it goes as the track's value, not per note.

**(A5) Depth modulation through utilities, not through slots.** Velocity scaling an LFO's depth is done with a
**Multiply** utility (B3) between the LFO and the slot, rather than by making a slot's depth a modulation target.
That keeps M2 and M5 unchanged and the graph explicit. If the graph view gets crowded, a shortcut can come later: a
slot's second source multiplies the first. **No new work**; recorded so it isn't designed twice.

*Done:* nothing to build; the Multiply utility comes with B3.

**(A6) Voice modes.** The Voice Instrument gets parameters for how it allocates:

| Parameter | Values |
|---|---|
| Voices | 1–32 (16 by default; the allocator's arrays are sized for 32) |
| Mode | Poly, Mono, Legato |
| Steal | Oldest, Quietest, Same note first |
| Glide | 0–2000 ms, with **Always** or **Legato only** |
| Unison | 1–8 stacked voices per note, with Detune and Spread across them |

Mono and Legato reuse the linked-notes voice hand-over (linked-notes.md): a new note while one is held continues its
voice, and in Legato the envelopes don't restart. Live glide is the same pitch ramp a link draws. Unison starts N
voices per note, each with a **unison index** (B5) and its detune and pan applied around Note Expression's pitch.
`VoiceAllocator` grows from a fixed 16 to a capacity of 32, and the per-voice buffers are allocated for the capacity
at prepare time, not at the count, so changing the count never allocates on the audio thread. **L.**

*Built,* with these choices:

* **Voices** compiles that many voice programs (`CompiledVoice::count`); changing it recompiles, as a structural
  edit does, rather than every slot up to 32 being compiled and prepared for every Voice Instrument. The allocator's
  arrays and the instrument's slots are sized for 32, so the audio thread never allocates.
* **Steal:** Oldest is the released-first order the voice scope had (V9); Quietest takes the voice whose last block was
  quietest, released ones first; Same note first takes a voice on the same key before any other, once no voice is free.
* **Mono and Legato** play every note in one voice (as many slots as Unison). The instrument keeps the notes the voice
  holds; a new note goes into the sounding voice as a note-on that Note Expression follows, and when the newest is
  released, Note Expression goes back to an older one still held. The voice ends when its last note does. A note-on
  carries a `NoteOnset`: in Mono `retrigger`, so the ADSR starts its attack again from its level; in Legato with
  another note held `tied`, so neither the ADSR nor a retriggering LFO restarts. A Mono or Legato voice in its release
  takes the next note as well, so nothing fades out and in.
* **Glide** is Note Expression's: a straight line in semitones over the glide time, from the last note played. In Poly a
  new voice glides from the last note started; in Mono and Legato the voice glides from where its pitch is. Legato only
  glides when another note is held. Linked notes keep their own drawn glide.
* **Unison** starts 1–8 voices per note (`VoiceAllocator::startMany`), each told its place (`VoiceSlotInfo`), which B5's
  unison source can read. Detune spreads them evenly, the outermost the Detune apart in cents, as Note Expression's
  pitch. Spread pans them evenly across the stereo field, as a balance, low and high ones on both sides as the
  Oscillator's unison (`Unison.h`), and each plays at 1/√N so a note keeps its loudness.

No format version change: the new parameters fill in their defaults when a project lacks them.

**(A7) Drawn and table waveforms.** A waveform stored the way the LFO's shape is (a curve over one cycle), and a
**wavetable**: up to 256 single-cycle frames. Neither can be played straight from the model: each change builds
band-limited copies per octave (a mipmap, by FFT and truncation of the harmonics) on a worker thread. The finished set
is handed to the audio thread the way the convolution reverb hands over its built impulses (Convolver.cpp). The curve editor from the LFO panel
is reused for the drawn waveform. **M.**

*Built* (dawg/Wavetable.h), with these choices:

* **Waveforms:** the Oscillator's Waveform gains **Custom** and **Wavetable**. Custom plays one cycle of
  `GraphNode::modulationShape`, set by `setModulationShape` as an LFO's is (a cycle ends where it starts); empty is the
  LFO's sine. Wavetable plays a table, morphing between adjacent frames with **Position** (0–100 %, modulatable).
* **Tables:** four built-ins of 64 frames (**Table**: Basic sine–triangle–saw–square, Pulse width, Harmonics, Sync), or
  an audio file in the node's `fileId` (Oscillators now read a pool file, as the Convolution Reverb does), mixed to
  mono and cut into up to 256 frames of **Frame size** samples (256–4096). Loading a WAV with Serum's `clm ` chunk
  sets Frame size from it. A recording of one held note can be cut at each of its cycles instead (Frame size **Each
  cycle**, analog-tables.md, AT7). Frames of other lengths are moved to 2048 samples through their spectrum. Files and
  built-ins are normalised to a peak of 1; a drawn cycle plays as drawn.
* **Mipmap:** each frame is stored at 2048 samples in ten levels, level k keeping the harmonics up to 512 >> k
  (a quarter of the frame, so linear interpolation reads the highest from four samples a cycle), DC removed. A copy
  plays the level that keeps every harmonic from folding back below 18 kHz, chosen when its pitch changes.
* **Hand-over:** one shared builder thread takes the newest request per node and publishes the finished table into
  the node's `SnapshotExchange`, which the audio thread reads; until then the previous table plays. Equal recipes share
  one table, so a voice graph's oscillator builds once for all its voice slots. A table of 256 frames takes about
  21 MB. Voice slots now get their pool file on compilation and when it changes, as track graph nodes did.

**(A8) Oscillator anti-aliasing for the harder cases.** Before FM, sync and folding: the oscillator renders at 2× or
4× and decimates with a half-band filter when its **Quality** parameter asks for it, or automatically whenever FM,
sync or fold is in use. The Filter's oversampling code is the starting point. Plain waveforms stay on polyBLEP at 1×,
so the cost doesn't change for existing patches. **M.**

*Built:* the Oscillator's **Quality** (1×, 2× or 4×; default 1×) renders every copy at that rate into a
`juce::dsp::Oversampling` buffer (the Filter's polyphase IIR half-bands) and filters it back down; Level is applied
after, at the base rate. Measured on a 1730 Hz saw, what folds back below 18 kHz falls from −38 dB (polyBLEP at 1×) to
−59 dB at 2× and −78 dB at 4×. FM, sync and fold (C2, C3, C7) raise the rate to at least 2× whatever
Quality says.

**Project format.** A1, A4, A6 and A7 add fields; they share one format version bump, in the first of them to land.
Only test projects exist, so the migration fills in defaults and nothing more. *As built,* A1–A8 added only parameters
and a port, which need no migration: a missing parameter takes its default.

## 3. Features, in order

### Phase B: modulation sources and utilities (on A1, A3, A4)

1. **(B1) Random.** One node with three modes:
   * **On trigger:** a new value at each note start or at each rising edge of its trigger input (sample and hold).
   * **Stepped:** a new value at a rate in ms or a synced note length.
   * **Smooth:** values joined by a smooth curve at that rate.

   Each mode has a **Steps** quantiser (off, or 2–24 levels), **Smoothing** in ms for the stepped modes, and a
   **Zero** setting like the LFO's (bipolar or unipolar). In a voice graph every voice has its own generator (A3).
   **M.** *Built* (`dawg.random`, ModulationUtilities.cpp; modulation.md): Steps is a choice of Off or 2–24 levels;
   Smooth is a Catmull-Rom curve through the values; a note start (not a tied one, A6) draws a value and restarts the
   period in every mode. It has the LFO's audio trigger, so a key send can drive it.
2. **(B2) Drift.** Not a separate node: **Smooth** mode with a slow rate and a small depth on the oscillator's pitch is
   analog drift, independent per voice. It gets a preset, **Analog drift** (a rate around 2–5 s and depth around
   ±8 cents), and the voice graph template gains it, at depth 0. **S.** *Built:* the preset is Smooth at 3000 ms; the
   template's Random feeds the oscillator's Fine (its second slot) at depth 0, where 0.04 is ±8 cents.
3. **(B3) Modulation utilities,** each with signal inputs (A1) and one output:
   * **Math:** scale, offset, invert, a second input to add or multiply (A5), min and max.
   * **Curve:** remaps its input through a drawn curve, using the LFO's editor. Key tracking with a bend is Note
     Expression's pitch through a Curve.
   * **Quantise:** to steps, or to the semitones of a scale.
   * **Slew:** separate rise and fall times, for lag and portamento-like smoothing.

   **M** for the four. *Built* (`dawg.math`, `dawg.modCurve`, `dawg.quantise`, `dawg.slew`; modulation.md): Math's
   second input combines by a choice (Off, Add, Multiply, Minimum, Maximum), Off by default since an unconnected
   input reads 0; Curve uses the LFO's editor without its zero position, a straight line until drawn; Quantise's
   Scale mode reads a pitch signal; Slew is a rate limiter, a full swing taking the rise or fall time. They have no
   slot pool of their own; their inputs are the way in. Bypassed, each gives its input out unchanged; the sources
   (Random, Voice Info, the Envelope Follower) give 0.
4. **(B4) Controller source and release velocity** (A4): the node and the Note Expression output, with the graph
   view's labels. **S.** *Built with A4:* the graph view and the modulation column label ports by the engine's names,
   so Release velocity needed nothing more; its range on a knob's ring is 0..1.
5. **(B5) Voice info:** a source with the voice's slot index, an alternating value (round robin) and its unison index
   (once A6 lands; 0 until then), each scaled to −1..1 or 0..1. **S.** *Built* (`dawg.voiceInfo`; modulation.md):
   three outputs (Voice, Round robin, Unison) with a **Range** and a round robin cycle of 2–16 notes. The instrument
   counts the notes it starts and tells each slot its index, the voice count and the count at its note
   (`VoiceSlotInfo`); in Mono and Legato every note into the voice counts. In a track graph it counts its own notes.
6. **(B6) Envelope stages:** the ADSR gains **Delay** and **Hold**, and a **Loop** mode that repeats attack and decay
   while the gate is held. A free multi-stage envelope (MSEG) reuses the LFO's curve, played once from the note-on
   with a sustain point, as an **Envelope** mode of the LFO rather than a new node. **M.** *Built* (modulation.md):
   the delay holds the level where it is, so a retrigger waits too; a loop goes back to the attack from the sustain
   level. The LFO's **Mode** (Loop, Envelope) and **Sustain** (0–100 % across the shape, 100 % plays through) are
   new parameters; a drawn shape may end at another level than it starts, as an envelope does.
7. **(B7) LFO fade-in:** **Delay** and **Fade** times after each retrigger, so vibrato comes in late. **S.**
   *Built:* every note-on that isn't tied, and each rising edge of the trigger, start them again, whether or not
   Retrigger resets the phase, in both modes. The output scales from its zero position to full depth; before the first
   note it plays at full depth, so a free LFO on a track isn't silent.
8. **(B8) Envelope follower:** audio in, modulation out, with attack and release in ms and a gain in dB. In a track
   graph it also works as a sidechain source. **S.** *Built* (`dawg.envelopeFollower`): an **In** wired in the graph
   and a **Key** that other tracks' key sends feed (its Sidechain picker), following the louder of the two by a
   one-pole attack and release (0–1000 and 0–5000 ms); the level times the gain (±24 dB) is clamped to 0..1.

### Phase C: the oscillator (on A2, A7, A8)

1. **(C1) Oversampling and new sources:** the A8 core with its **Quality** parameter. Also **pink** and **brown**
   noise. **S.** *Quality came with A8.* A built-in sub-oscillator was dropped (2026-12-07): a second oscillator 12 or
   24 semitones down does the same, and a preset or template can set that up. *Built:* Waveform gains **Pink** (Paul
   Kellet's filter bank, −3 dB an octave) and **Brown** (a leaky integrator, −6 dB an octave), filtered per unison
   copy from the node's seeded white noise; appended after Wavetable, so the earlier indexes stay.
2. **(C2) FM:** the **FM** input as linear through-zero frequency modulation (phase modulation in effect, the way FM
   synths do it), with an **FM amount** that can be modulated, and the oscillator's own **Feedback**. A two-operator
   voice graph template shows the setup. **M.** *Built,* linear only (the owner's choice, 2026-12-07): the
   oscillator's inputs are now **FM** (port 0) and **Sync** (port 1), and its modulation slots start at port 2. Each
   copy is read at its phase plus FM amount × the input × 2 cycles (an index of 4π for a full-scale input at 100 %);
   **Feedback** adds up to half a cycle times the average of the copy's last two outputs, which keeps it from ringing.
   The polyBLEP corrections follow how far the read point moved, backwards included. A constant input only shifts the
   phase, so the pitch holds. The FM input is interpolated to the oversampled rate. The **Two-operator FM** patch has
   a sine modulator into a sine carrier, an envelope on the carrier's FM amount.
3. **(C3) Hard sync:** a rising zero crossing on the **Sync** input restarts the phase, with the polyBLEP correction at
   the reset. The usual sweep is the synced oscillator's pitch under an envelope. **S.** *Built:* the crossing is
   found between samples and placed on the oversampled grid; every copy restarts at its start phase (Phase, the
   unison offsets and random phase as the note began), and the step it makes is measured on the naive waveforms and
   rounded off by polyBLEP in the subsample before and after. Sync is followed one sample late, so that the
   subsample before is still to come, also at the start of a block. Once FM, Feedback or Sync is in use the oscillator
   renders at least at 2×, from then until the voice resets, so the rate doesn't switch while a note plays.
4. **(C4) Ring Mod:** a node multiplying two audio inputs, with a **Mix**. It also works in track graphs. **S.**
   *Built* (`dawg.ringMod`): A × B per channel, mixed with A (100 % by default; bypassed, A passes). In a track's
   chain A is the chain's audio and B, its second input, can take another track's key send.
5. **(C5) Drawn waveform:** a **Custom** waveform from a curve (A7), edited in the oscillator's dock panel. **M.**
   *Built with A7:* the panel shows the LFO's curve editor, without its zero position, under the sections.
6. **(C6) Wavetable:** a **Wavetable** waveform with a **Position** that can be modulated, morphing between frames.
   Tables come from a few built-ins and from audio files cut into frames of 2048 samples (or a length the file names,
   as Serum's do). **L.** *Built with A7:* four built-ins, files loaded or dropped on the panel, Serum's `clm` chunk
   read. A picture of the table (frames stacked, the playing one lit) remains.
7. **(C7) Shaping inside the oscillator:** **Fold** (a sine wavefolder) and **Phase distortion** amounts, both
   oversampled (A8), both modulatable. **M.** *Built:* **Fold** sends each copy through sin(π/2 · g · x), its drive g
   rising from 1 to 8, mixed in over the first quarter of the amount so it starts from the plain wave without a jump.
   **Phase distortion** reads the first half of the cycle in a shorter part of it (down to 2 % at 100 %), Casio's bend,
   so a sine leans towards a saw; the polyBLEP corrections follow the bent read point, as they do under FM. Either one
   in use makes the copies render at least at 2×, as FM and Sync do. The panel has them in a **Shape** section.

8. **(C8) One wavetable oscillator** (2026-12-13). The Oscillator had four ways of making sound behind one Waveform
   choice (polyBLEP shapes with a Pulse width, three noises, the drawn cycle, the wavetable), and its panel dimmed
   what each didn't use. As in Serum and Vital, it now always plays a table. **Table** lists the built-ins (**Basic
   shapes**, whose frames 0, 21, 42 and 63 are the pure sine, triangle, saw and square; Pulse width; Harmonics; Sync)
   and **Drawn**; a loaded file plays instead. **Position** defaults to 66.7 %, the saw, and the panel snaps a dragged
   Position to the four pure shapes. Waveform and Pulse width are gone (the Pulse width table covers PWM), and noise
   is its own node, **Noise** (`dawg.noise`: White, Pink or Brown, Level, Stereo, Seed, New per play). The built-in
   tables are built once, on the first oscillator that asks, and kept, so an oscillator plays from its first block;
   the drawn cycle and files still go through the builder. Projects before format 18 keep their sound: a shape opens
   on Basic shapes at its frame, a pulse on the Pulse width table at its width (slots on the width move to the
   Position), a drawn cycle on Drawn, and a noise oscillator becomes a Noise node of its colour, keeping its level,
   seed and the slots and cables those use. *Measured:* what folds back below 18 kHz is −76 to −119 dB, against −38 dB with
   polyBLEP; what folds above 18 kHz is left, as A7 chose. Each copy works out
   the frames it reads only when its level or the Position changes, so the plain path is faster than polyBLEP was;
   with FM, Sync or shaping the copies' phases still move in the lanes, but the table is read one copy at a time,
   which leaves Unison 8 with Fold at 4× about 25 % dearer (section 7).
9. **(C9) FM operators** (2026-12-27). **Feedback follows Level** (`feedbackLevel`, off by default) scales the Feedback by
   the Level's gain at every sample, so an operator loses its edge as it decays or is played softly, as a DX7's does.
   With it and the ADSR's longer, constant-rate falls (modulation.md, M9) the **FM Electric Piano**
   (`app/sounds/Keys`, sound-library.md) builds the DX7's "E.PIANO 1" from six oscillators: its operator values, turned into this
   oscillator's units. Its levels fall in dB, so each envelope is an ADSR falling to 0, through a Curve into the Level.
   Three pairs, each a modulator into a carrier: operator 2 at fourteen times the pitch makes the tine, 4 and 6 at the
   pitch the body, with 5 and 6 a little out of tune so it beats. The first Curve after an envelope bends where its quicker
   first decay ends; the others are velocity in dB, less of operator 6 up the keyboard, and the detuning by key.
   It has been compared with a rendering computed from the DX7's published tables, not with the instrument itself.
10. **(C10) Phase shapes** (2026-12-30; synthesis-review.md, SR10). **Phase shape** (`phaseShape`) picks what Phase distortion
    does to the cycle, whichever table it comes from. A sine shows each of them best. The panel calls the choice **Distort to**.
    * **Saw** is C7's bend, and the default, so every project sounds as it did.
    * **Pulse** reads the whole cycle in a part of the time, down to 4 % at 100 %, and rests on its first value for the rest.
    * **Resonant** reads the cycle over and over, up to 32 times as fast, under a window that falls from 1 to 0 and starts anew with
      each cycle, as Casio's resonant waveforms do. It starts at a sine's lowest point and is measured from there, so the wave
      begins and ends at the same value and the speed need not be a whole number: a saw whose harmonics end in a peak, as a
      resonant low-pass filter leaves one. It mixes in over the first 12.5 %, so it starts from the plain cycle without a jump.
      Of Casio's three windows, only the falling one is there.
    * **Soft resonant** has a window that opens and closes softly, and its peak at a harmonic as Resonant does, up to the 32nd: a band
      around the peak that moves with the note, so every note plays the wave the panel draws. It mixes in over the first 12.5 %
      as well. Added on 2027-01-01: until then only Fixed formant had this window. Its wave is another at every pitch, so it
      didn't play what the picture showed, and a melody on it hardly seemed to move.
    * **Fixed formant** has the same window, and a peak from 100 Hz to 12.8 kHz that stays at its frequency whatever the note: a
      vowel's formant, or with three oscillators a vowel. A note above the peak plays its own cycle once. It was called Formant
      until 2027-01-01, and keeps its place in the list, so saved sounds play as they did.

    The peaks move by the same share of an octave for each percent, so an envelope sweeps them evenly. The picture in the panel
    names the peak's harmonic or frequency; it draws Fixed formant at C4, and says so. No cycle is read faster than 16 kHz at 2× and 48 kHz, and the
    table's band-limited copy is chosen for the speed it is read at, so what folds back stays 40 dB below the sound even at 1.8 kHz
    and 100 %. Phase Bass, Crossing Peaks and Phase Choir in the library are made with them (sound-library.md, section 6).

### Phase D: voice handling (on A6)

1. **(D1) Voice count and stealing** in the Voice Instrument's inspector and panel. **S** after A6.
2. **(D2) Mono, Legato and live glide,** with the glide's time and mode. Notes linked in the roll keep their own glide
   times. **M.**
3. **(D3) Unison stacking,** with detune, spread and the unison index (B5). **M.**

### Phase E: filters (independent)

1. **(E1) Ladder:** a four-pole mode modelled on the transistor ladder, with its drive and resonance loss at high
   drive, oversampled like the Filter is already. **M.** *Built* as the Filter's fifth mode, **Ladder**: four
   zero-delay one-poles with the feedback solved linearly and then sent through a tanh with the driven input, so Drive
   squashes the resonance (at +24 dB a peak of 17 dB above the passband falls below it). Resonance 0–100 % is feedback
   0 to 4, the edge of self-oscillation; the output is scaled by 1 + k so the passband holds its level. Slope is dimmed
   (always 24 dB/oct), and the panel's curve is the ladder's linear response.
2. **(E2) Comb:** feed-forward and feedback modes, its delay set as a pitch so Note Expression's pitch can tune it.
   **S.** *Built* (`dawg.comb`): **Pitch** in semitones from C4 as the oscillator's, **Fine**, **Amount** (−100 to
   100 %; up to ±99 % fed back), **Damping** (a one-pole low-pass in the loop, so high harmonics die first), **Mix**.
   The line is read with 4-point Hermite interpolation, down to 20 Hz; peaks (feedback) or the sum (feed-forward) are
   normalised to the input's level. In the panel one point on the response is Pitch sideways and Amount up and down, Fine
   is a point along the foot, and Damping and Mix are faders. For sweeps the Filter has two combs of its own, Comb + and
   Comb - (modern-bass.md, MB9).
3. **(E3) Formant:** a vowel morph (A, E, I, O, U) through parallel band-passes, with **Vowel** and **Shift**, both
   modulatable. **M.** *Built* (`dawg.formant`): five band-passes at the bass voice's formants from the Csound
   manual's table, **Vowel** 0–100 % across A, E, I, O and U (frequencies interpolated on a log scale, levels in dB),
   **Shift** ±12 semitones, **Mix**. 18 dB of make-up brings a saw through A back to about its own level. In the
   panel one point is Shift sideways and Vowel up and down, with the five vowels to click up the side at the height that
   plays them; Mix is a fader.

## 4. Why this order

* **A1 to A4 unblock the most,** and are small. A1 alone makes all of B3 possible, and B1 needs A1 and A3. That is
  the first useful slice: Random, Drift and Math within about two weeks.
* **A6 and A7 are the largest architecture items** and only feed phases C and D, so they can run while phase B is
  built. A6 touches the voice allocator, which every voice graph runs on, so it lands behind its own tests (voice
  counts, modes, stealing and glide), not mixed with feature work.
* **A8 before FM and sync,** so they never ship aliasing and the oscillator's processing isn't rewritten twice.
* **Phase E has no dependencies** and can be picked up between the others.

## 5. Open questions for the owner

1. ~~**Repeatable randomness (A3):** should a note get the same random values every play and export by default, with
   "new per play" as the option? Or the reverse?~~ Built repeatable by default, as recommended.
2. ~~**Voice count:** is 32 enough as the maximum? CPU per voice decides whether more is useful.~~ 32 accepted
   (2026-12-07), to be revisited only if measurements show a voice is cheap enough for many more.
3. ~~**FM flavour (C2):** linear through-zero FM only, or exponential FM as a second mode for analogue-style
   sounds?~~ Linear only (2026-12-07).
4. ~~**Generic audio-rate modulation:** this plan keeps it out (A2) and uses dedicated inputs. Is that acceptable for
   the foreseeable future?~~ Accepted (2026-12-07): a node that needs audio-rate input gets a dedicated one, as FM,
   Sync and Ring did.
5. **Wavetable files (C6):** besides plain audio files, should Serum-style wavetable WAVs (frame size in a `clm`
   chunk) be read? *Yes, as built in A7.*

## 6. Decisions

| # | Decision | Status |
|---|---|---|
| A1 | Signal ports for modulation, beside the parameter slots | Built |
| A2 | Audio inputs on generators (FM, sync, ring); no generic audio-rate parameter modulation | Built (no engine change; ports come with C2–C4) |
| A3 | One seeded random generator per node and voice; repeatable by default | Built |
| A4 | Controller events reach every voice; a Controller source; release velocity on Note Expression | Built |
| A5 | Depth modulation by a Multiply utility, not by slot depth as a target | Agreed (no work) |
| A6 | Voice count, modes, stealing, glide and unison in the Voice Instrument; allocator capacity 32 | Built |
| A7 | Curve and wavetable waveforms as band-limited mipmaps built off the audio thread | Built |
| A8 | Oversampled oscillator rendering for FM, sync and folding; plain tables stay at 1× | Built |

## 7. What it costs (measured 2026-12-07)

`dawg_tests "[.voice-bench]"` (tests/VoiceBenchTests.cpp), Release, on an i7-10875H at 48 kHz in 512-sample blocks.
A share of one core; runs vary by about 10–20 %.

**One Oscillator, one voice** (after the plain path, the decimator and the lanes below, and since C8 a table):

| Setting | ns/sample | Share of a core |
|---|---|---|
| Basic shapes on a pure shape (sine, triangle, saw, square) | 11–12 (17–25 with polyBLEP) | 0.05–0.06 % |
| Between two frames (Basic shapes at 80 %, Pulse width) | 13–14 | 0.06 % |
| Saw, Unison 4 / 8 | 27–30 / 48–49 (32 / 63) | 0.13–0.14 / 0.23 % |
| Saw at 2× / 4× | 20 / 33–34 (24 / 43) | 0.09 / 0.16 % |
| Sync or Phase distortion (2×) | 58–74 (59–70) | 0.28–0.35 % |
| Phase shape Pulse / Fixed formant / Resonant (2×; measured 2026-12-30) | 79 / 91 / 96 | 0.38 / 0.44 / 0.46 % |
| FM or Feedback (2×) | 58–61 (88–89) | 0.28–0.29 % |
| Saw, Fold (2×) | 110 (101) | 0.53 % |
| Sine, FM at 4× | 115–118 (169) | 0.55–0.57 % |
| Sine with FM, or Saw with Sync, Unison 4 (2×) | 89–99 (88–101) | 0.43–0.47 % |
| Saw, Unison 8, Fold, 4× | 467–482 (367 with polyBLEP; 940–1070 before the lanes) | 2.2–2.3 % |

Noise, now its own node, is not in this list (C8). The numbers in brackets were measured on the same machine on
2026-12-13, just before C8.

**Effects, one voice, stereo:** the Filter at 2× (its default), Low-pass 12 at 46 ns/sample (49 swept; 77–100 before
the half-bands below) and Ladder at 100–110 (170 before), 11 and 41 at 1×, Ladder at 4× 190 (340); Comb at 32 (47
swept), Formant at 39 (52 swept).

**Patches, held notes** (share of one core; the last column is the share of real time with the voices on every core
of a 16-thread machine, where the engine's pool has 8 threads besides the audio thread):

| Patch | 16 voices | 32 voices | 32 voices, every core |
|---|---|---|---|
| Default voice graph (sine, ADSR, gain) | 3 % | 6 % (7 % just before C8; 16–23 % before the voice-graph work) | 1–2 % |
| Saw, Unison 8, Ladder with the ADSR on its cutoff | 14 % | 29 % (31 % just before C8; 49–54 % before the Ladder work) | 6 % |
| FM pair (a sine modulator, 2×) | 8 % | 16 % (21 % just before C8; 46–49 % before the decimator) | 4 % |
| Wavetable at 4×, Unison 4, Fold, Phase distortion, Comb, Formant | 33 % | 66 % (102 % just before C8; 170–175 % before the lanes) | 14 % |

What follows:

* **32 voices is the right maximum** (open question 2). Cost grows in step with the voice count, and a rich patch
  already takes most of a core at 16 voices; only a plain patch could afford more.
* **The voices render on every core.** A Voice Instrument hands its playing voices to the engine's threads
  (`ProcessContext::parallel`), but the threads only ran with more than one track, so a project of one Voice
  Instrument rendered them all on the audio thread. A track with a Voice Instrument now runs on the threads even
  alone (`CompiledTrack::splitsWork`), and the heaviest patch at 32 voices takes about a quarter of real time instead
  of more than all of it. The voices are summed in slot order either way, so the result is the same to the bit.
* **Unison and oversampling multiply:** every copy is rendered at the oversampled rate, so Unison 8 at 4× costs about
  32 plain copies. A heavy patch's voice count is mostly set by these two.
* **A plain oscillator was slow for what it did:** 40–60 ns a sample for one sine. Without FM, Feedback, Sync or
  shaping, each copy now renders in a loop of its own, its state kept in locals (MSVC reloads members after every store
  to the output, as they could alias it), the level is one multiplication once settled, and the sine is a polynomial
  rather than `std::sin`: 15–25 ns.
* **The voice graph around the oscillator cost more than the oscillator** (`Voice Instrument: what the default voice
  graph's parts cost`): a default voice was about 100 ns a sample, the oscillator 25 of it. Most of the rest was
  filling each modulated parameter's per-sample values: a call into another file per sample, which compared the
  parameter's unit against "Hz" twice to find its scale, and checked each slot's port, depth and polarity again. The
  slots are now read once, slots at no depth skipped, and the scale chosen once, so the linear case is a plain loop.
  The Random node keeps its state in locals for the block. A default voice is now about 66–71 ns: the oscillator with
  its pitch about 35, ADSR and Gain about 15, the Drift source about 15–20, the voice itself about 4.
* **The Drift source plays at depth 0 in every new Voice Instrument,** and cost 15–20 ns a voice for nothing. A
  modulation source whose outputs go only into modulation slots is now skipped, its outputs silent, while every one of
  those slots is at no depth and no device panel watches it (`CompiledStep::skipsAtNoDepth`): one check of the depths
  a block. It picks up where it stopped once a slot has depth again, so a Random's sequence or an LFO's phase pauses
  meanwhile. A block with events still runs, and an envelope runs until it is over (`Node::canPause`), so depth turned
  up during a note, or after its end, plays the envelope where it would be. A default voice is now 45–54 ns,
  the Drift source next to nothing; the default patch at 32 voices takes 8–9 % of a core.
* **The oversampling's filters cost about a fifth of what they did.** JUCE's oversampler upsampled the silence the
  copies rendered into and rounded its latency to whole samples with a further fractional delay; the oscillator now
  only decimates, with the same half-band filters, and filters one channel when every copy sits in the middle. A plain
  saw at 2× went from 85 to 25 ns a sample, and an FM pair at 32 voices from about 46 to 34 % of a core.
* **The Filter's oversampling and Ladder cost about 60 % of what they did.** JUCE's oversampler ran each half-band's
  allpasses with their state behind pointers and rounded its latency up through a delay line. `dawg::Oversampler`
  (dawg/HalfBand.h) has the same filters, the same Thiran allpass for the latency, and so the same output to the bit at
  2×, but runs the four allpass chains of a half-band (two paths, two channels) in the lanes of one register; the
  oscillator decimates with the same half-bands. The Ladder works out what follows from its g once per 16 samples,
  keeps its state in locals, runs both channels in one loop so the processor overlaps their chains, and replaces
  `std::tanh` with a [9/8] Padé approximant within 7e-6 of it; its output stays within 1e-6 of what it was.
* **Twin channels run once, for little.** A centred oscillator puts the same signal on both channels, so the Filter
  checks whether they are equal to the bit, runs the left alone, copies it and gives the right channel the left's
  state, which comes out the same as running both. It saves about 10 % on the Ladder (90 against 100 ns at 2×) and
  nothing on the other modes at 2×: the two channels' chains were already overlapping, so the second came almost free.
  Carrying mono through the voice graph when it compiles would save no more, and would need a recompile whenever
  Unison changes; it was left out, as was the same check in Comb and Formant.
* **Newer instruction sets don't pay yet** (measured 2026-12-08). The engine builds for SSE2. Built with AVX (VEX
  encoding, SSE4.1's rounding), the oscillator and the filters came out the same within the runs' noise (Comb about
  14 % faster, Fold with Unison 8 at 4× about 10 %, the rest within 5 % either way). Fused multiply-adds in the
  half-bands, which are chains of dependent multiply-adds, gained 5–10 % at best, also within the noise. AVX2's other
  gain, eight unison copies in one register, would need JUCE's 8-wide `SIMDRegister` and the oscillator's lanes
  reworked, and the engine compiled twice with a choice at run time; none of it was done.
* **Unison copies with FM, Sync or shaping render four at a time** (SSE on Intel, NEON on ARM): the waveform, its
  polyBLEP, Phase distortion and Fold in float lanes (since C8 the table is read one lane at a time; gathering the
  samples for the lanes and interpolating there measured no faster), the phases still in double so they keep in step with the plain
  path's. Unison 8 with Fold at 4× went from about 950 to 420 ns a sample. Noise and the tables read one lane at a
  time; a Sync restart, one copy at a time; a single copy keeps a scalar route, as it would fill one lane of four.
  The lanes play within 7e-6 of the double path, except for the first few dozen samples of a copy with Phase
  distortion, whose first read-point jump is measured slightly differently.
* **The Ladder costs about twice the Low-pass,** with a tanh and four stages a sample; sweeping its cutoff adds
  nothing measurable.
* **Signals that hold still are worked out once** (2026-12-27). The FM Electric Piano patch (C9) took 21–25 % of a core
  at 16 voices, only about 6 of it in its six oscillators. Half went into Pitch on its envelopes' Decay and Release: a
  time follows its knob's travel, which takes several powers and logarithms, and they were worked out for each at every
  sample although a note's pitch holds still. They now are only when the amount changes. The Curve node does the same with
  its input, and finds a straight segment once while the input moves along it. The patch takes about 9 %, and plays the
  same to the bit.
