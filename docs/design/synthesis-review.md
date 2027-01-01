# Review: what voice graphs can synthesise, next to famous synths

Status: **a review with proposals** (2026-12-29). Grains (SR1), the Low-pass Gate (SR2), Reed and Lips (SR3), the Filter's FM input (SR9), the Oscillator's phase shapes (SR10), Steps (SR5), Partials (SR7) and the Pitch Shifter (SR8) are built since. It compares a voice graph's nodes with some thirty synths by method
of synthesis, and derives which nodes are missing. The proposals are numbered SR1 to SR13 and summarised in section 6.

## 1. In short

* **Covered well:** subtractive, FM and phase modulation, wavetables, sync and ring modulation, plucked and struck strings, struck bars, bells
  and plates, blown flutes, distortion, and modulation in general. Here a voice graph does what the synths known for it do, and often more, as
  any node can follow any other.
* **Missing altogether:** granular synthesis, reeds and brass as physical models, and a vocoder. (All but the vocoder are built since.)
* **Only by a detour:** vector mixing. Additive synthesis with a life of its own for each partial, wave sequences, low-pass gates, the resonant
  waveforms of phase distortion and formants made by the oscillator were on this list and are built since.
* **A gap in a node we have:** the Filter's cutoff can't be modulated by audio. Several classic analog synths can do that.
* **Not a matter of nodes:** instruments known for their recordings (M1, Fairlight, Mellotron) need recordings.

**The largest gap is granular synthesis.** Nearly every flagship software synth of today has it, and none of its sounds can be made here.

## 2. What there is

| Group | Nodes in a voice graph |
|---|---|
| Sources | Oscillator (13 built-in tables, drawn, or a file; unison, FM and sync inputs, feedback, fold, phase distortion in four shapes), Partials (up to 64 sines), Noise, Sampler, Faust |
| Models | String, Pipe, Reed, Lips, Resonators (7 models, up to 64 partials), Comb, Formant, and loops with Feedback |
| Filters | Filter (low-pass, high-pass, band-pass, notch, Ladder, Diode, Sallen-Key, Notches, Disperser, Comb +, Comb -, Peak, Band-reject), EQ |
| Shaping | Waveshaper, Saturator, Clipper, Bitcrusher, Ring Mod, Frequency Shifter, OTT, dynamics |
| Space and movement | Delay, Loop Reverb, Chorus, Flanger, Phaser, Rotary |
| Modulation | ADSR, Stages, Steps, LFO (also a drawn envelope), Random, Note Expression, Controller, Voice Info, Envelope Follower, Math, Curve, Quantise, Slew |
| Voices | 1 to 32, mono, legato, glide, unison; pressure, timbre and release velocity for each note |

After the voices, a track adds the convolution reverb, plugins and MIDI effects such as the Arpeggiator.

Two rules of the engine matter below. The Filter's cutoff, the Oscillator's pitch and Position and many other parameters follow a
modulation cable at every sample, the rest once per block. But an audio cable can't go into a modulation input: a node that wants
audio there gets an input for it (voice-instrument-roadmap.md, A2), as the Oscillator has for FM and Sync.

**Faust is the way around every gap.** It runs in each voice, and its own library, which ships with DAWg, has models of a clarinet, a brass
instrument and a violin, and parts for a vocoder. So most of what is missing can be tried without a new node. A script is no substitute for one,
though: its panel is only the sliders it declares, its parameters follow the block, and it can't read a recording from the project.

## 3. By method of synthesis

**Yes** means the method works with today's nodes; **detour**, that the result comes close with extra nodes or a loss; **no**, that it can't be
made without Faust or a plugin.

| Method | Known from | Voice graph | What is missing |
|---|---|---|---|
| Subtractive | Minimoog, Prophet-5, Jupiter-8, OB-X, Juno | Yes | ~~the cutoff modulated by audio~~ (built, SR9); a filter that sweeps between its modes |
| Aggressive filters | TB-303, MS-20 | Yes | |
| Detuned stacks | JP-8000, Virus | Yes | |
| FM and phase modulation | DX7, SY77, Synclavier | Yes | |
| Phase distortion | Casio CZ | Yes | ~~the resonant waveforms~~ (built, SR10), with one of the CZ's three windows |
| Wavetable | PPG, Microwave, Serum, Vital, Massive | Yes | two warps at once from a longer list; warps that work on the partials |
| Vector | Prophet VS, Wavestation | Detour | one control that crossfades four sources |
| Wave sequence | Wavestation, Wavestate | Yes | ~~steps with their own lengths and values~~ (built, SR5) |
| West coast | Buchla, Make Noise | Yes | ~~the low-pass gate~~ (built, SR2); the folder and FM are there |
| Additive | Kawai K5000, Synclavier, Fairlight | Yes | ~~partials that each have their own envelope or pitch~~ (built, SR7); no envelope drawn for a single one |
| Resynthesis | Synclavier, Alchemy, Serum 2 | Detour | sounds that aren't one steady note |
| Sampled attack, synthesised rest | Roland D-50 | Yes | recordings of attacks |
| Sample playback | M1, Triton, Omnisphere | Yes | recordings; a start that velocity or an LFO can move |
| Granular | Omnisphere, Quantum, Pigments, Serum 2, Phase Plant | **No** | everything |
| Formants from the oscillator | FS1R, Virus, Massive X | Yes | the oscillator's Formant shape (built, SR10) and the Formant node give vowels, but no consonants or speech |
| Physical models: strings | VL1, Pigments, Plaits | Yes | |
| Physical models: flutes | VL1 | Yes | |
| Physical models: reeds and brass | VL1 | Reeds, brass | ~~a reed, a cone, a player's lips~~ (built, SR3) |
| Modal | Plaits, Pigments | Yes | |
| Vocoder | Virus, microKORG | **No** | everything (planned as ND10) |

## 4. By brand

What each is known for beyond two oscillators, a filter and envelopes, and how a voice graph answers it.

| Synth | Known for | Here |
|---|---|---|
| Moog Minimoog, Matriarch | Ladder filter; the third oscillator as a modulator of pitch and filter [1][2] | Ladder, and FM of the oscillator. ~~No audio into the cutoff~~ (built, SR9) |
| Sequential Prophet-5 | Poly-Mod: envelope and oscillator B onto A's pitch, A's pulse width and the filter [3] | the envelope anywhere; B onto A's pitch as linear FM. B onto the filter since SR9. **B onto the pulse width is missing** |
| Sequential Prophet VS | four waves and a joystick between them [4] | four Oscillators into a Mix, its four levels each through a Curve |
| Oberheim SEM, Xpander | a filter that sweeps from low-pass through notch to high-pass; 15 modes [5] | the modes one at a time. **No sweep between them** |
| Roland Jupiter-8 | cross modulation, which is exponential FM [6]; a high-pass before the low-pass | two Filters; the FM is linear only, as the owner chose |
| Roland TB-303 | its filter and slides | Diode, Legato, glide; two sounds in the library |
| Roland JP-8000 | Super Saw, Feedback Oscillator, Triangle Mod [7] | unison; feedback and fold in the Oscillator |
| Roland D-50 | a sampled attack, a synthesised rest, ring modulation between two partials [8] | all of it. Attacks need recordings |
| Yamaha DX7 | six operators, envelopes with four levels | all of it (Stages, Feedback follows Level) |
| Yamaha CS-80 | two layers with high-pass and low-pass, pressure for each note, a ring modulator with its own envelope [9] | all of it. No sound in the library shows it |
| Yamaha FS1R | eight voiced and eight unvoiced formant operators, sequences that speak [10] | vowels by the Formant node. **No speech** |
| Yamaha VL1 | a driver, a resonator and modifiers, for winds and strings [11] | strings, flutes, reeds and brass (built, SR3) |
| Korg MS-20 | two rough filters | Sallen-Key; its high-pass is only the plain one |
| Korg M1, Triton | recordings | the Sampler, without the recordings |
| Korg Wavestation | sequences of up to 255 waves, each step with its length and pitch, under a joystick [4] | Steps on Position (built, SR5), sixteen at the most; the joystick by a Macro on four levels |
| Korg microKORG | an eight-band vocoder [12] | **none** |
| Casio CZ-101 | eight waveforms, three of them resonant, and long envelopes [13] | the saw's and the pulse's bend, Stages. ~~No resonant waveforms~~ (built, SR10) |
| Kawai K5000 | 64 partials to a source, each with a looping envelope, and a formant filter of 128 bands [14] | Partials (built, SR7), whose levels a few controls shape and not one envelope each; the Harmonics table and files |
| Fairlight CMI, Synclavier | sampling; resynthesis in frames that fade into each other [15] | a file cut at each cycle, with an envelope on Position, does that for one steady note |
| Buchla Music Easel | wave folding, two low-pass gates [16] | Fold, FM. ~~No low-pass gate~~ (built, SR2) |
| Mutable Instruments Plaits | many small models: grains, particles, speech, strings, bars, a low-pass gate [17] | the pitched ones and the drums. **No grains, particles or speech** |
| Access Virus TI | HyperSaw with nine saws, grain and formant tables, vocoder [18] | eight saws. **No grains, no vocoder** |
| Waldorf Quantum, Iridium | five engines: wavetable, classic, granular, resonator, and Kernel, up to six operators in one oscillator [19] | all but the **granular** one |
| ASM Hydrasynth | morphing through a list of eight waves, a second filter like the SEM's, a low-pass gate as a filter mode [20] | waves morph within one table. **No sweep, no gate** |
| Native Instruments Massive X | ten ways to read a wavetable, Formant and Hardsync among them [21] | sync, fold, bend. **A shorter list** |
| u-he Zebra | effects on the partials in each oscillator; four noises, Crackles and Digital among them [22] | **neither** |
| Spectrasonics Omnisphere | a large library, granular, FM, ring modulation [23] | **no granular** |
| Arturia Pigments | analog, wavetable, sample and granular, harmonic, modal [24] | **no granular, no harmonic** |
| Kilohearts Phase Plant | generators in any order: analog, wavetable, sample, noise, granular [25] | the same idea. **No granular** |
| Xfer Serum 2 | wavetable, multisample, sample, granular, spectral; two warps to an oscillator [26] | **no granular, no spectral** |
| Vital | stretching, shifting and smearing a wavetable's partials [27] | **none** |
| Apple Alchemy | additive, spectral, formant, granular; resynthesis; morphing between sources [28] | **no granular, no spectral** |

The rows without a number are described from general knowledge and from what earlier documents found (sound-nodes.md, analog-tables.md), and were
not looked up again.

## 5. The missing nodes

Ranked by how much new sound each brings for its size. **S**, **M** and **L** are small, medium and large, as in
voice-instrument-roadmap.md. Each node is to be proved by sounds, as before: a node stays only if the owner likes what was made with it (ND11).

### New nodes

**(SR1) Grains, `dawg.grains`. L.** Plays a recording as a cloud of short pieces, so time and pitch come apart: a sound can stand still, creep, or
scatter.

* Controls: Position, Speed (0 % stands still), Size, Density, Pitch, Spray in time and in pitch, Spread, window shape, direction. The recording
  comes from the project's pool, as the Oscillator's file does, and the scatter is seeded and repeatable (A3).
* Everything is open to modulation, Position above all.
* *Proved by:* a frozen choir pad, a cloud that an LFO drags through a recording, a glitching pluck.
* *Risk:* the cost, as each voice plays many grains. Measure a sketch before settling how many a voice may have. A stock sound also needs a
  recording that we may ship, though it could be rendered from one of our own sounds.
* *Built* on 2026-12-29 ([grains.md](grains.md)), with three sounds of its own built in instead of a shipped recording.

**(SR2) Low-pass Gate, `dawg.lowPassGate`. S–M.** A gate that closes the highs together with the level, through a light-sensitive part that opens
fast and falls slowly, the slower the darker it gets. It is why Buchla's plucks sound like wood and skin.

* A Filter and a Gain on one envelope come close, but their fall has one shape, and here it depends on how far the gate was opened.
* A published model exists that is cheap enough to run for each voice [29].
* Controls: Strike, Decay, Colour, and a mode for level, tone or both, as on the original. The strike comes from the note or from a cable.
* *Proved by:* a west-coast pluck, a bongo.
* *Built* on 2026-12-30 (sound-nodes.md, ND14).

**(SR3) Reed, `dawg.reed`. L.** Pipe's loop with a reed in place of the jet of air: a cylinder gives a clarinet, a cone a saxophone or an oboe. A
second step could have a player's lips, for a trumpet and a trombone.

* The library has flutes and FM brass, but no clarinet, no saxophone and no brass that behaves as if it were blown.
* The clarinet is well documented [30]. **The saxophone is the harder one,** as a cone doesn't reflect like a straight tube, and lips are hard to
  keep in tune.
* Try Faust's clarinet and brass models in a voice first. That needs no new code and shows whether the sounds are worth it.
* *Proved by:* Clarinet, then Saxophone.
* *Built* on 2026-12-30, after the trial (sound-nodes.md, ND15), and the lips the same day as a node of their own, Lips (ND16).

**(SR4) Vector, `dawg.vector`. S.** Four inputs and a point between them, X and Y, both open to modulation, at equal power. The panel is a square to
drag in. Today this takes a Mix and four Curves, and the Mix's levels are in dB, so a crossfade is hard to draw.

* *Proved by:* a pad whose LFOs circle between four tables.

**(SR5) Steps, `dawg.steps`. M.** A modulation source with up to 16 steps, each with a value, a length and a glide, starting with the note or running
with the song. With Position it is a wave sequence, with pitch an arpeggio inside one voice, with the cutoff a rhythm. An LFO with a drawn
staircase does part of this, but its steps are tedious to draw and to change. *Built 2026-12-30* (sound-nodes.md, ND17).

* *Proved by:* a rhythmic wave sequence as the Wavestation's.

**(SR6) Vocoder, `dawg.vocoder`. M–L.** Planned as ND10, on a track, with the voice as its sidechain. This review changes nothing about it: it
opens a famous group of sounds, but is an effect more than an instrument.

**(SR7) Partials, `dawg.partials`. L.** An oscillator made of up to 64 sines, whose spectrum is shaped by a few controls: tilt, odd and even,
stretch, a decay that grows with the partial's number, a comb across the partials, movement in each. Later, a recording could be taken apart into
them. *Built 2026-12-30* (sound-nodes.md, ND18).

* Much of it can be reached already: a table made of a recording holds a spectrum that changes, up to 256 frames of it, and Resonators ring at
  stretched partials. What only this node could do is to hold partials that are out of tune, and to move each on its own.
* *Proved by:* a glassy pad whose partials drift apart and back.

**(SR8) Pitch Shifter, `dawg.pitchShifter`. M–L.** For loops above all: with a Loop Reverb and a Feedback it makes a shimmer. It is an effect
for tracks more than for voices, and could share its reading of overlapping pieces with Grains, so it comes after that.
*Built 2026-12-30* (sound-nodes.md, ND19). It shares nothing with Grains after all: it has to look for where a piece fits.

### Additions to nodes there are

**(SR9) Filter: an FM input. S.** Audio into the cutoff, with an amount in octaves, as FM and Sync were added to the Oscillator. It is the one thing
that keeps patches of the Minimoog, the Prophet-5 and the MS-20 from being rebuilt. *Proved by:* a Poly-Mod sound, half bell, half growl. The
smallest item here for what it brings.

**(SR10) Oscillator: more ways to bend the phase. M.** A choice beside Phase distortion: the saw's bend there is now, a pulse's, and **Resonant**, a
faster sine restarted by each cycle and faded out within it. The last one gives the CZ's resonant waveforms, and with its peak held at a fixed
frequency, a formant that stays put over the keyboard. That is what Virus, Massive X and, in a much larger form, the FS1R do. *Proved by:* a CZ
sweep without a filter, a choir without a Formant node. *Built* on 2026-12-30 (voice-instrument-roadmap.md, C10), with the peak at a
fixed frequency as a shape of its own, **Fixed formant**.

**(SR11) Filter: a Morph mode. S.** From low-pass through notch to high-pass by a control that can be modulated, as the SEM's.

**(SR12) Noise: Crackle and Digital. S.** Crackle is single clicks at a rate: rain, dust, and a good way to strike Resonators at random. Digital is
the short repeating noise of early game consoles; part of that is a Noise through a Bitcrusher at a note's rate now.

**(SR13) Sampler: a start that can be modulated, and playing backwards. S–M.** Velocity on the start is the classic way to soften an attack.

### Left out

* **An exponential kind of FM** for the Oscillator (Jupiter-8, Prophet-5). The owner chose linear only. Worth asking again only if a sound needs it.
* **More models of analog filters,** such as those of the Juno or the Prophet. They differ from the Ladder by shades. The tables of
  analog-tables.md are a cheaper way to have them.
* **Speech as in the FS1R.** The sounds are few and the data is a large part of the work.
* **A bow as a node.** Bowed String shows that a loop with Feedback does it.
* **Recordings.** Without them there is no M1 piano, Mellotron or orchestra hit, whatever the nodes (sound-library.md, SL12).

## 6. Order and decisions

1. **Filter's FM input (SR9) and Grains (SR1):** the smallest and the largest gap. The first can be slipped in before the second.
2. **Low-pass Gate (SR2)** and the **Oscillator's resonant phase (SR10):** two sounds of their own for moderate work.
3. **Reed (SR3),** if the trial in Faust is worth it.
4. **Vector (SR4) and Steps (SR5)** together, as a Wavestation needs both. The owner chose Steps first.
5. **Vocoder (SR6), Partials (SR7), Pitch Shifter (SR8).** The owner chose Partials first, then the Pitch Shifter.
6. **SR11 to SR13** when a sound asks for them.

| # | Proposal | Size | Status |
|---|---|---|---|
| SR1 | Grains | L | Built (grains.md) |
| SR2 | Low-pass Gate | S–M | Built (sound-nodes.md, ND14) |
| SR3 | Reed, after a trial in Faust | L | Built, as Reed and Lips (sound-nodes.md, ND15 and ND16) |
| SR4 | Vector | S | Proposed |
| SR5 | Steps | M | Built (sound-nodes.md, ND17) |
| SR6 | Vocoder | M–L | Planned as ND10 |
| SR7 | Partials | L | Built (sound-nodes.md, ND18) |
| SR8 | Pitch Shifter, after Grains | M–L | Built (sound-nodes.md, ND19) |
| SR9 | An FM input on the Filter | S | Built (sound-nodes.md, ND13) |
| SR10 | More phase shapes in the Oscillator, a resonant one among them | M | Built (voice-instrument-roadmap.md, C10) |
| SR11 | A Morph mode for the Filter | S | Proposed |
| SR12 | Crackle and Digital in Noise | S | Proposed |
| SR13 | A start that can be modulated in the Sampler | S–M | Proposed |

**Sounds that need no new node** and would show what is there: a CS-80 brass with pressure on each note, and a pad from a recording cut at each
cycle.

## 7. Sources

Read 2026-12-29, as summaries by a web search and not as whole pages. Makers' own pages are preferred where they came up; the rest are reviews and
histories. Counts of modes and engines differ between some of them and may have changed with updates.

1. Minimoog Model D manual: https://cdn.inmusicbrands.com/Moog/Model%20D/Minimoog_Model_D_Manual.pdf
2. Moog Matriarch review, Sound on Sound: https://www.soundonsound.com/reviews/moog-matriarch
3. Prophet-5, Sequential: https://sequential.com/classics-reissued/prophet-5-10/
4. Korg Wavestation: https://en.wikipedia.org/wiki/Korg_Wavestation
   and Synth School part 8, Sound on Sound: https://www.soundonsound.com/techniques/synth-school-part-8
5. Oberheim Xpander, Sound on Sound: https://www.soundonsound.com/reviews/oberheim-xpander
   and Cherry Audio's SEM: https://docs.cherryaudio.com/cherry-audio/sem
6. Jupiter-8, Electric Druid: https://electricdruid.net/category/vintage-synths/roland/jupiter8/
7. Roland JP-8000, Sound on Sound: https://www.soundonsound.com/reviews/roland-jp8000
8. Linear arithmetic synthesis: https://en.wikipedia.org/wiki/Linear_arithmetic_synthesis
9. Yamaha CS-80, Sound on Sound: https://www.soundonsound.com/reviews/yamaha-cs80
   and Reverb Machine: https://reverbmachine.com/blog/exploring-the-yamaha-cs-80
10. Yamaha FS1R, Sound on Sound: https://www.soundonsound.com/reviews/yamaha-fs1r
11. Yamaha VL1, Sound on Sound: https://www.soundonsound.com/reviews/yamaha-vl1
12. microKORG, Korg: https://www.korg.com/uk/products/synthesizers/microkorg/page_2.php
13. Casio CZ synthesizers: https://en.wikipedia.org/wiki/Casio_CZ_synthesizers
14. Kawai K5000, Sound on Sound: https://www.soundonsound.com/reviews/kawai-k5000r-k5000s
15. History of the Synclavier, Perfect Circuit: https://www.perfectcircuit.com/signal/synclavier-history
    and Fairlight CMI: https://www.perfectcircuit.com/signal/fairlight-cmi-history
16. Buchla Music Easel, Sound on Sound: https://www.soundonsound.com/reviews/buchla-music-easel
17. Plaits, Mutable Instruments: https://mutable-instruments.net/modules/plaits/
18. Access Virus TI: https://vintagesynth.com/access/virus-ti
19. Iridium, Waldorf: https://waldorfmusic.com/iridium-en/
20. ASM Hydrasynth, Perfect Circuit: https://www.perfectcircuit.com/signal/asm-hydrasynth-in-depth
21. Massive X's wavetable oscillators, Native Instruments:
    https://native-instruments.com/ni-tech-manuals/massive-x-manual/en/wavetable-oscillators
22. Zebra, u-he: https://u-he.com/products/zebra-legacy/
23. Omnisphere, Spectrasonics: https://www.spectrasonics.net/products/omnisphere/
24. Pigments, Arturia: https://www.arturia.com/products/software-instruments/pigments/overview
25. Phase Plant, Kilohearts: https://kilohearts.com/docs/phase_plant
26. Serum 2, Xfer Records: https://xferrecords.com/products/serum-2
27. Vital: https://vital.audio/
28. Alchemy in Logic Pro, Apple: https://help.apple.com/logicpro/mac/10.4/en.lproj/lgsi2618652a.html
29. J. Parker, S. D'Angelo, "A Digital Model of the Buchla Lowpass-Gate", DAFx-13, 2013:
    https://dafx.de/paper-archive/details/uqLQLFI9j52bBmv10UKKMg
30. J. O. Smith, "Digital Waveguide Single-Reed Implementation", Physical Audio Signal Processing:
    https://ccrma.stanford.edu/~jos/pasp/Digital_Waveguide_Single_Reed_Implementation.html
