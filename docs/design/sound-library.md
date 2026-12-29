# Design: a library of stock sounds

Status: **built** (2026-12-28), steps 1 to 6: instrument components (SL4), sound files (SL2), the menu (SL5), stepping
through sounds (SL6) and thirty-one sounds. A second round has begun, with seven struck bars and metals, six
plucked strings, two bowed sounds, two FM sounds with multi-stage envelopes, two cast metals, a steel-string guitar, an acoustic piano, two sounds with new filters and three flutes (section 6). Not tried yet in the running app or from the installer. The decisions are numbered SL1–SL13
and summarised in section 9; the questions for the owner are in section 10.

## 1. Goals and non-goals

Goals:

* **About thirty playable sounds in the box**, across bass, keys, pads, leads, brass, plucks and bells, so a new project
  makes music without a plugin.
* **A sound is one click away** in the menu that adds an instrument, and another one is just as easy to try.
* **Sounds that behave alike:** about as loud as each other, answering velocity, pitch bend and the mod wheel, with a few
  named controls, and with a known cost.
* **Every sound can be opened and changed.** It is an ordinary graph, so the library also shows what the voice graph does.
* **Your own sounds sit beside them**, made and saved the same way.

Non-goals (for the first version):

* Copies of particular presets. The sounds aim at the kind of sound, not at a machine's exact settings (SL11).
* Sounds that need recordings, such as the Korg M1's piano or the Roland D-50's "Digital Native Dance" (SL12).
* Downloading or sharing sounds, tags and ratings, and hearing a sound before it is chosen.
* Drums: the Drum Synth has its kits (drum-synth.md, DR13).

## 2. What there was before

* **Factory patches** are written in TypeScript (`ui/src/graph/patches.ts`). Three are instruments: Plucked String,
  Two-operator FM and FM Electric Piano. Each is a bare Voice Instrument, without effects or named controls.
* **They are hard to reach.** The menu that adds an instrument leaves them out (`componentItems()` in
  `PluginPicker.tsx` returns nothing for `instrument`). The browser's Plugins tab lists them, but dropping one on a
  track is refused with "Add this in the graph view: it needs wiring" (`chainRole()` in `paletteDrag.ts`). Only the graph
  view adds them, and there they are cabled by hand.
* **Components** (component-nodes.md) can hold a Voice Instrument with effects after it, take notes in, and show inner
  parameters as knobs, also ones inside the voice graph: `exposeParam` finds its node at any depth.
* **A component that takes notes was half an instrument,** until step 1. The engine's `findChain()` counts it as one (N3). Its
  `insertNode` didn't: it went by the node type and treated every component as an effect. Nor did the UI's
  `isInstrument()` (`chain.ts`), so a track with one wasn't shown as a simple chain.
* **Saved components** are `.dawgcomponent` files in the app's data folder, with *Save* on the component's panel. They
  carry the project format's version, and an older one is brought up to date when it is read
  (`migrateSavedComponent()`).
* **Loudness and cost can be measured:** `LoudnessMeter` (Export.h) gives LUFS, and the hidden `[.voice-bench]` tests
  give a share of a core.

## 3. The model

**(SL1) A sound is a component with one note input and one audio output.** Inside are a Voice Instrument and whatever
effects belong to the sound:

```
 Input (notes) ─► Voice Instrument ─► Chorus ─► Loop Reverb ─► Output (audio)
```

A hoover without its chorus isn't the sound, so effects have to come along. Components cost nothing when they run (N4).
A sound without effects is a component too, so that every sound has a name, controls and one place to look. Only DAWg's
own nodes go in: no plugins, no files from the audio pool, and no Macros device, which belongs to the track (MC5).

**(SL2) Sounds are files, in the format of saved components.** They live in `app/sounds/<category>/<name>.dawgcomponent`
and are copied next to the app, as the Faust examples are. That has three advantages over TypeScript:

* **They are made in DAWg.** Build a sound, save the component, listen, and move the file into the repository.
* **Engine tests read the same files** the app ships, so every sound can be rendered and measured (section 7).
* **Old files keep working**, as they go through the project file's migrations.

Each file has one more object, which `components.save` keeps when it is there:

```json
"sound": { "category": "Bass", "description": "Round FM bass that gets brighter with velocity", "effects": true }
```

`components.list` returns the shipped files too, with `source: "factory"` or `"user"` and this object. Factory files can't
be deleted or replaced by *Save*: saving a changed factory sound writes one of your own.

The three instrument patches move to files, and leave `patches.ts`. The effect patches stay there for now: they work.

As built (2026-12-28):

* **To add a sound:** save the component in DAWg, move its file from the app data folder's `Components` into the folder of
  its category, and write the `sound` object into it. The file is named after the sound. The tests of section 7 then cover
  it, and the build copies it.
* **Keeping `sound`:** *Save* takes the object from the file it replaces, or else from the stock sound of the same name. So a
  stock sound can be changed in DAWg and its file moved back without writing it again.
* `components.list` names a stock sound by its path, `Keys/FM Electric Piano.dawgcomponent`. A saved component's name never
  has a slash, so `components.delete` can't reach a stock one.
* The three got named controls and velocity, which two of them ignored. **Tone** and **Release** of FM Electric Piano are
  the Offsets of two Math nodes. Its fifth operator now follows velocity like the other carriers: low notes played hard
  were no louder than soft ones. Plucked String has a slightly longer burst and ring, for its peaks (SL9).

**(SL3) A copy is independent.** A project holds its own copy of the sound, as with any component (N9). Improving a stock
sound in a later version changes no existing project.

## 4. Finding and choosing a sound

**(SL4) An instrument component is an instrument everywhere.** One rule, in the engine and the UI: a component whose first
input takes notes is an instrument. `insertNode` replaces the track's instrument with it, `addTrack` makes an instrument
track for it, and `chainRole()`, `isInstrument()`, the inspector and the instrument's window follow. This fixes your own
saved instruments too, and comes first, since everything else needs it.

As built: the first output has to be audio, and a component that is neither an instrument nor an effect is refused in a
chain and goes in the graph view. One that is a track's instrument keeps its card in the dock's strip, unlike other instruments (MC14),
since its window shows the graph inside and not its knobs.

**(SL5) Sounds come first in the menu.** The menu that adds or replaces an instrument gets a **Sounds** folder at the top,
its sounds under their category. Your own saved instruments appear there under **Yours**. Typing searches names,
categories and descriptions. The browser's Plugins tab lists them with the INS badge, and a drop or double-click works.
In the graph view a sound is added like any component.

As built: the graph's add menu has the same Sounds folder, on instrument tracks, and your own instruments are there under
Your components as well. Start here also holds the Voice Instrument. A category without a sound isn't shown, and one this
version doesn't know comes before Yours. A sound's description is in its tooltip and in search results.

**(SL6) Trying the next one is one click.** Where the inspector shows the track's instrument, a sound shows its name
between two arrows, which step through its category, and the name opens the list. Each step replaces the instrument, as
one undo step per visit to the list, so a loop can go on playing while you look for the right sound. Automation lanes on
the old instrument go, as when any instrument is replaced; if the track has some, stepping asks first.

As built (`SoundStepper.tsx`, `sounds.ts`):

* The arrows go on from the end of a category into the next, and round from the last sound to the first, in the menu's
  order. Within one category they would do nothing in most of them until there are more sounds. Yours come last.
* An instrument is recognised by its component's name, as a project's copy doesn't say where it came from. One that was
  renamed, and a plain Voice Instrument, plugin or other instrument, looks as before, without arrows.
* Everything tried in a row on one track is one undo step, until something else is edited or another track is shown.
  Changes made to a sound before stepping on come back with undo.
* The name opens the instrument menu, so a sound's own panel is opened with **Edit** or in the device strip.
* Quick clicks load only the last sound asked for.
* Replacing an instrument didn't remove its automation lanes and MIDI mappings before; `insertNode` does now.

## 5. What every sound keeps to

**(SL7) Three or four named controls,** shown on the component:

1. **Tone**, always first: how bright it is. The filter's cutoff, or the modulators' level in an FM sound.
2. **One that is the sound's own:** "Growl", "Detune", "Hammer".
3. **Release** or **Decay**: how long it rings.
4. **Space** or **Chorus**, when it has effects: how much of them.

A knob on a component is one inner parameter (N6). Where one control has to move several, a **Math** node in the voice
graph feeds them all and its Scale or Offset is the knob. Nothing new is needed.

**(SL8) Playing.** Velocity always changes the loudness, and the tone too where it would on the real thing. Pitch bend
reaches two semitones each way. The mod wheel adds vibrato, or opens the filter where vibrato makes no sense. Lead and
bass sounds that were monophonic on their models are Mono or Legato, with glide.

As built: every pitch in a voice adds two **Controller** nodes' signals to the note's, one for pitch bend and one for an
LFO turned up by the wheel. The wheel opens the filter, or turns up the modulators, in the three basses and Tubular Bells.
The three sounds of step 2 have bend and vibrato too.

**(SL9) Loudness.** Every sound plays a fixed phrase for its category (section 7) at **−18 LUFS, within 1 LU**, and a
loud four-note chord peaks below −3 dBFS. The figure is a starting point: it has to be checked against the default Voice
Instrument and Drum Synth, so that a sound isn't quieter or louder than what is already there.

Measured (2026-12-28), with the phrases of the Keys, Leads and Bass categories: the MPE Synth, which a new track has, is at
−13.8, −19.3 and −21.9 LUFS, and a new Voice Instrument at −11.2, −16.0 and −17.4. The default drum kit is at −19.8 with a
plain beat. **So −18 stays.** The three patches were at −10.6 (FM Electric Piano), −17.0 (Plucked String) and +0.9
(Two-operator FM). The chord's limit is now **−1 dBFS** and not −3: a pluck is mostly attack, and Plucked String at −18
LUFS peaks at −1.9.

**(SL10) Cost.** At most **10 % of a core at 16 voices**, on the machine of voice-instrument-roadmap.md section 7. A sound
may go to 20 % when it needs to, and its description says so. For comparison: FM Electric Piano takes about 9 %, a saw with
Unison 8 through the Ladder 14 %. A monophonic sound is measured with its one voice.

The vibrato on the wheel costs 1–2 % of a core at 16 voices, also while the wheel is down: Plucked String went from 2.8 to
4.4 %, Two-operator FM from 2.5 to 3.9 %. FM Electric Piano is at the limit, 10–12 %. A Math node that multiplies by a
signal holding still at 0 could itself hold still, which would take this back.

**(SL11) Names and rights.** Sounds are named by character, not after machines, makers, songs or artists, as the drum kits
are. The description may say "1980s FM", not "DX7". They are made from scratch with our own values, and never by
converting a maker's factory data.

This is caution, not legal advice: a search (2026-12-27) found no clear ruling on whether a preset's settings are
protected, only contradicting opinions. **FM Electric Piano is an exception that needs a decision.** Its operator values
were converted from the DX7's own "E.PIANO 1", and `patches.ts` and the roadmap (C9) say so (question 3).

**(SL12) No recordings in the first version.** Sampled sounds need our own recordings or ones with a suitable licence, and
make the download larger. The Sampler could hold them later.

## 6. The sounds

### The pilot: eight

They are chosen so that together they use nearly every part of the voice graph, and the rules above meet real cases.

| Sound | Category | How | What it tests |
|---|---|---|---|
| **Solid FM Bass** | Bass | 3–4 sine operators, a quick modulator envelope | FM, velocity on tone |
| **Tubular Bells** | Bells | 2–3 FM pairs at ratios that aren't whole numbers, long decays | Long releases, voice count |
| **Rave Stab** | Leads | Saw and pulse, Position moved by an LFO, a sub an octave down, pitch envelope, Chorus | Pulse width, effects inside |
| **Seven Saws** | Leads | One saw, Unison 7, free phase, a high-pass that follows the pitch | Unison, cost |
| **Slow Brass** | Brass | Two detuned saws, a filter that opens slowly, late vibrato, Loop Reverb | Filter envelopes, mod wheel |
| **Acid Line** | Bass | Saw, Legato with glide, Ladder with a short envelope, accents from velocity | Mono, glide |
| **Round Mono Bass** | Bass | Three oscillators, Mono, Ladder with some drive | Drive, loudness of low notes |
| **String Machine** | Pads | Saws an octave apart, a slow envelope, Chorus | Many held voices |

Two of them need trying first:

* **Seven Saws:** the Oscillator spreads unison copies evenly. Published analyses of the JP-8000's Supersaw describe uneven
  spacing. Listen to the even one before adding a second way of spreading.
* **Rave Stab:** on its model the saw itself has a pulse-width modulation. A Ring Mod of a saw and a pulse at the same pitch
  may give it; if not, a saw and a pulse side by side.

**What they showed** (2026-12-28). The owner listened to all eight and kept them as they are. Measured:

| Sound | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|
| Solid FM Bass | −18.0 | −11.1 | 1.7 % (1 voice) |
| Acid Line | −18.0 | −7.4 | 1.3 % (1 voice) |
| Round Mono Bass | −18.0 | −8.4 | 1.5 % (1 voice) |
| Tubular Bells | −18.4 | −1.3 | 6.6 % |
| Rave Stab | −18.2 | −1.3 | 7.5 % |
| Seven Saws | −18.8 | −1.3 | 5.0 % |
| Slow Brass | −18.0 | −4.0 | 7.9 % |
| String Machine | −18.0 | −7.5 | 5.1 % |

* **Seven Saws:** seven evenly spaced copies meet again at regular intervals, so a held note swells and drops by over
  10 dB. Two oscillators, with four and three copies at different widths, keep it within 2–4 dB. **No second way of
  spreading is needed.** Its Detune is the Offset of a Math node that feeds both.
* **Rave Stab:** the Ring Mod of a saw and a pulse at one pitch works, but its product has a constant part, which a
  high-pass removes. **Slide** goes down as well as up.
* **Solid FM Bass** is Mono. As a polyphonic sound its loud chord came out near 0 dBFS at the category's loudness.
* **Loud chords** are what limits bright polyphonic sounds, more than their loudness: Rave Stab's oscillators start at
  different phases to keep the peak down.
* Slow Brass has a Loop Reverb, Rave Stab and String Machine a Chorus, each with one control that goes to zero
  (question 4).

### The rest

| Category | Sounds | In all |
|---|---|---|
| Bass | *Solid FM Bass, Acid Line, Round Mono Bass*, Sub, House Bass (FM), Reese | 6 |
| Keys | FM Electric Piano (exists), Tine Piano (softer), Drawbar Organ, Funk Keys (Clavinet-like), House Organ (FM) | 5 |
| Pads | *String Machine*, Warm Pad, Glass Pad (wavetable), Vowel Choir (Formant), Slow Sweep | 5 |
| Leads | *Seven Saws, Rave Stab*, Sync Lead, Soft Square, Whistle | 5 |
| Brass | *Slow Brass*, Poly Brass, FM Brass | 3 |
| Plucks | Plucked String (exists), Marimba, Short Pluck, Phase Pluck (phase distortion) | 4 |
| Bells | *Tubular Bells*, Music Box | 2 |

**Basses** (2026-12-28): Sub, House Bass and Reese are made. The owner listened to them and kept them as they are. All are
at −18.0 LUFS with loud chords below −8 dBFS, have one voice, and get brighter with the mod wheel. They take 1.2, 1.2 and
2.1 % of a core.

* **Sub** has a filtered square under its sine, so that small speakers have something to play, and a drop in pitch at the
  start (Thump).
* **House Bass** is FM with the modulator an octave up. That leaves only the odd harmonics, which makes it hollow, where
  Solid FM Bass has them all.
* **Reese** is one oscillator with three copies and a steady sine under them, so the lowest note never drops out while the
  copies beat. Here the even spacing is what one wants.

**Keys** (2026-12-28): the other four are made. The owner listened to them and kept them as they are.

| Sound | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|
| Tine Piano | −18.0 | −5.9 | 8 % |
| Drawbar Organ | −18.0 | −3.8 | 8 % |
| Funk Keys (the Clavinet-like one) | −18.1 | −1.3 | 7 % |
| House Organ | −18.0 | −6.3 | 6 % |

* **Tine Piano** is one sine that two others bend, more the harder it is struck, with a short tine at 6.27 times the note
  over it. Its mod wheel is a tremolo, and the one on **Funk Keys** a wah: vibrato suits neither.
* **Drawbar Organ** has six sines, a percussion, a key click, then a Saturator and a Rotary (sound-nodes.md, ND9). The mod wheel
  speeds the rotors up, and so does the fourth control, Rotor speed. There is no release control, since an organ has no
  release to speak of. Every note has the percussion, not only the first of a held chord. Until 2026-12-29 a fast, shallow
  Chorus stood in for the rotor and the wheel was a vibrato; the owner heard both and chose the Rotary.
* **Funk Keys** has a Saturator to keep the peaks of its pulses down.

**Pads** (2026-12-28): the other four are made. The owner listened to them and kept them as they are.

| Sound | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|
| Warm Pad | −18.0 | −7.6 | 8 % |
| Glass Pad | −18.0 | −7.0 | 9 % |
| Vowel Choir | −18.0 | −7.9 | 10 % |
| Slow Sweep | −18.0 | −8.4 | 6 % |

* **Glass Pad** moves slowly to and fro in the Harmonics table, so single overtones come and go. **Glint** is how far.
* **Vowel Choir** has a steady saw in the middle and three softer ones around it. The Formant lets only a few overtones
  through, so detuned saws alone made a held note swing by up to 14 dB; now it is about 5. The vibrato is on the middle one
  only: on all of them it brought the sound over the 10 % of SL10, where it still is at the limit.
* **Slow Sweep** needs about two seconds to open, so short chords stay dark.

**Leads** (2026-12-28): Sync Lead, Soft Square and Whistle are made, and the owner keeps them. All are at
−18.0 LUFS with peaks below −12 dBFS, have one voice, slide between tied notes, and take 3–4 % of a core with their reverb.

* **Sync Lead** sweeps the Sync table with an envelope (**Tear**), over a quiet plain saw that keeps the note.
  The owner found its first attack a bit harsh, so the sweep now rises over 35 ms, goes less far, and the filter is lower.
* **Soft Square** has the pulse's **Width** as its own control. Glide would have been the obvious one, but does nothing on
  notes that aren't tied, and the tests of section 7 ask that every control changes a plain note.
* **Whistle** sounds an octave above the key. Breath is noise through a narrow filter that follows the note.

**Brass** (2026-12-28): Poly Brass and FM Brass are made, and the owner keeps them. Both are at −18.0 LUFS,
with loud chords at −6.4 and −3.7 dBFS, and take 5–6 and 8–9 % of a core.

* **Poly Brass** opens its filter in 28 ms (**Bite** is how far), where Slow Brass takes 240.
* **FM Brass** has its modulator at the note's own pitch, which gives every overtone but also a constant part, so a
  high-pass follows. A second carrier a few cents off made a held note swing by 9 dB. It is an octave up instead, in tune,
  and a Chorus gives the width.

**Plucks and Bells** (2026-12-28): the last four are made. The owner listened to them and kept them as they are.

| Sound | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|
| Marimba | −18.0 | −2.3 | 6–7 % |
| Short Pluck | −18.0 | −1.6 | 4–5 % |
| Phase Pluck | −18.0 | −5.7 | 7–8 % |
| Music Box | −18.0 | −2.7 | 6 % |

* A pluck's peak is far over its loudness, and voices that start in step add up to the most. The last three start each note
  at a phase of its own. The peak of a chord then depends on which phases meet: with other seeds, the test's chord came out
  up to 3 dB higher in Music Box and 2 in Short Pluck. A chord other than the test's may do so too.
* **Marimba** has a bar's modes at 1, 4 and about 10 times the note, and a tremolo on the mod wheel. **Music Box** has a
  tongue's, at 1 and 6.27, and its wheel turns those up.
* **Phase Pluck** straightens a bent sine (Phase distortion). **Short Pluck** has a Delay in time with the song.

Those in italics are in the pilot. That is thirty with the two that exist. Two-operator FM stays as a starting point for
making sounds, not as a sound: it moves to a category **Start here**, with the default Voice Instrument.

### The second round: struck bars and metal

Made after the thirty (2026-12-28). The owner listened to them and kept them as they are. Each is a few sines with a decay of its own at the ratios such a
body rings at, and a short noise for what strikes it.

| Sound | Category | Ratios | Its own control | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|---|---|
| Vibraphone | Keys | 1, 4, 10 | Motor, a tremolo | −7.5 | 7 % |
| Toy Piano | Keys | 1 twice, 3, 6.3 | Hammer | −2.7 | 7 % |
| Kalimba | Plucks | 1, 2, 5.9 | Thumb | −3.2 | 8 % |
| Steel Drum | Plucks | 1, 2, 3, 4; the upper ones bloom after the strike | Stick | −2.6 | 9 % |
| Glockenspiel | Bells | 1, 2.76, 5.4, an octave up | Mallet | −2.4 | 7 % |
| Singing Bowl | Bells | 1, 2.71, both twice, and 5.15 | Pulse, how fast the pairs beat | −3.5 | 6–7 % |
| Bronze Bars | Bells | FM at 2.77, two apart in pitch, and 5.43 | Shimmer, how far apart | −2.3 | 8 % |

All are at −18.0 LUFS. The mod wheel is a tremolo in Vibraphone, Kalimba and Steel Drum (a roll), and brightens the others.
Before the last changes, five sets of start phases were tried and not only the one kept: the loud chord then came out between
−7.8 and +0.3 dBFS, highest in Steel Drum.

### The second round: plucked strings

Made 2026-12-28, listened to and all kept, after two corrections (below): notes slid to their pitch, and the Harpsichord beat and
died away too fast. Each is a loop one period long with a low-pass in it (feedback-routing.md, 2.2), as in Plucked String. What differs is how it is plucked, how it dies away, and what comes after.

| Sound | Category | Plucked at | Its own control | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|---|---|---|
| Harp (replaced, see below) | Plucks | 0.42 of the string, softly | Finger | −18.0 | −4.6 | 8–10 % |
| Zither (koto-like) | Plucks | 0.13, hard | Twang | −18.0 | −4.5 | 10–12 % |
| Pizzicato | Plucks | 0.24 | Body | −18.0 | −3.3 | 9–10 % |
| Palm Mute | Plucks | 0.17, then a Saturator | Hand, Drive | −17.9 | −1.4 | 9–10 % |
| Harpsichord | Keys | 0.11 | Quill | −18.0 | −6.1 | 8–10 % |
| Finger Bass | Bass | 0.2 | Finger | −18.0 | −3.8 | 3 % (1 voice) |

* **The pluck** is a few milliseconds of a narrow pulse at the note's pitch, which is the same every time, and of noise, which
  isn't. A Comb takes away the overtones that have a still point where the string is plucked.
* **High strings** lose more in the loop's filter each trip, and died at once. The key's pitch turns the loop's Amount up.
* **Tone** is a filter after the loop. In the loop, as in Plucked String, it would change the pitch, since Trim fits one cutoff.
* **Pitch:** the first three overtones are within 9 cents of the note at C4 and C6 where they are strong enough to measure.
  At C2 the lowest is up to 24 cents sharp and the next two within 7.
* **Notes slid to their pitch from C4,** over some 40 ms: an engine fault, in all six. The pluck's filter oversamples, so the
  compiler delayed the key's pitch to line up with it, and that delay began with zeros, which on a pitch means C4. The loop started
  there and glided over. A delayed control signal now holds its first value instead (phase2-engine.md, 5.4).
  The other 38 sounds are the same to within −71 dB.
* **Twang,** the string starting sharp as a hard pick stretches it, is off until it is turned up, as it too was heard as a glide.
* **Harpsichord** had two strings to a key, 4 cents apart, and the owner heard a chorus. Two strings of the same strength cancel at
  some moment however close they are tuned (20 dB and more at 1 cent), so it has one, as with a single stop drawn. It also died
  away too fast: at C4 it now falls 30 dB in 3.3 s, not 1.1 s, in 5 s at C3 and in 1.5 s at C6.
* **Zither** is over the 10 % of SL10, and its description says so.

### The second round: bowed sounds

Made 2026-12-28. The owner heard rough versions, asked for both to be finished, and kept them.

| Sound | Category | How | Its own control | LUFS | Loud chord, dBFS | Core, 16 notes |
|---|---|---|---|---|---|---|
| Bowed String | Leads | Two loops that meet at the bow | Rosin, the bow's noise | −18.0 | −8.4 | 6 % (1 voice) |
| Bowed Glass | Pads | Three sines, and noise ringing at the note | Finger, that noise | −18.0 | −9.1 | 6–7 % |

* **The bow** is a Waveshaper whose drawn curve is the friction: it grips the string while the two move together and lets go when
  they don't. Its Bias is the bow's speed, which the envelope and the velocity move. One Feedback is the string from the bow to
  the bridge (0.165 of it), the other the rest up to the nut, and each feeds the other through the bow.
* **Pitch:** a Feedback can't be shorter than 18 samples, so in high notes the bridge side stays that long and the nut side makes
  up the difference. A Curve holds that correction for every key, and bend and vibrato go through it too.
* **The octave:** a bowed string can jump to its octave, more so the brighter it is. The filter in the loop is therefore darker in
  high keys (−0.2 of the key) and the rest of the brightness is added after the loop, with the body. With the body off, none of
  196 notes (each key from C2 to C6 at four velocities) and 216 slurs jumped. The weakest are around C2, where three of them were
  rough: their first six overtones held little of the sound.
* **One voice:** notes that overlap are slurred. It speaks in about 0.05 s.
* **Bowed Glass** isn't a model of the friction. The wheel presses harder.

### The second round: FM with Stages

Made 2026-12-28, listened to and both kept: **FM Strings** (Pads) and **Hard FM Bass** (Bass). They are made with the Stages node, and
sound-nodes.md, section 3, says how. FM Strings are at the 10 % of SL10; Hard FM Bass takes 2.5 % with its one voice.

### The second round: cast metal with Resonators

Made 2026-12-28, listened to and both kept. Each is a strike into a bank of ringing partials (sound-nodes.md, ND4), which a few sines
couldn't be: 44 partials in the bell, 88 in the gong.

| Sound | Category | Struck with | Its own control | LUFS | Loud chord, dBFS | Core, 16 voices |
|---|---|---|---|---|---|---|
| Church Bell | Bells | one smooth push of 1–2 ms | Clapper | −18.6 | −1.3 | 3 % |
| Gong | Bells | 30 ms of soft noise | Shimmer | −18.8 | −1.3 | 3–4 % |

* **The bell's strike** is a push and not noise: a few milliseconds of noise excite some partials and miss others, and which ones
  changed from key to key, so that C3 had lost its prime.
* **The gong's wash** is a second plate that a slow swell of noise drives, since in a real one the strike's energy climbs into the high
  partials over some tenths of a second. Harder strikes give more of it.
* **Low keys rang much louder than high ones**, which made the loud chord too loud. The strike's filter follows the key, and in the bell the bank's
  Level does too.

### The second round: a guitar and a harp with String

Made 2026-12-28, listened to and both kept. **Steel Guitar** (Plucks): a pick, stiff wire (String), and a wooden body, which is a bank of Resonators
that stays at its own pitches whatever the key. −18.0 LUFS, loud chord −4.2 dBFS, 7–8 % of a core at 16 voices.

* **The body** first rang for 0.2 s at a few pitches, and keys that met one were 14 dB louder than those that didn't. It now dies in 0.06 s, which
  makes each of its pitches wide: held notes lie within 6 dB from C2 to C6.

A new **Harp** was made with String to compare with the one above: the same fingers, tone and controls. Its strongest partials start within
4 dB of the old one's. Then its overtones die before the note does, where in the old one all die together. The owner preferred it, so it took
the old one's place: −18.0 LUFS, loud chord −4.5 dBFS, 5–6 % of a core. Projects that use the old one keep it, as a project holds its own copy.

### The second round: a piano

Made 2026-12-28, refined five times and kept. **Piano** (Keys): a hammer, three strings to a key (String), a sound board, and strings that ring
along while the pedal is down (Resonators). How it is made, and what each refinement was for, is in sound-nodes.md, section 5. −18.0 LUFS, loud
chord −4.7 dBFS. At about 11 % of a core for 16 voices it is over the usual 10 %, and its description says so. It has 24 voices, for the pedal.
Its controls are Tone, Hammer, Body and Space.

* It is modelled, not sampled, so it isn't what SL12 rules out.

### The second round: two filters

Made 2026-12-29 with the Filter's new modes (sound-nodes.md, ND8); the owner heard several versions of each and
chose these. Both are at −18.0 LUFS and play one voice.

* **Rubber Acid** (Bass): a square through the Diode and then a distortion pedal, where Acid Line is a clean saw through the Ladder. A hard note
  opens the filter further and rings more. Loud chord −14.5 dBFS; it takes 6 % of a core. The first version had no pedal, and the owner remembered
  acid as dirtier: many of its records overdrive the 303. A tube curve alone changed little, because the low bass took all of the curve. With a
  high-pass at 350 Hz before the curve, the filter's strongest overtone went from 11 dB below everything under 250 Hz to 7 dB above it.
* **Screamer** (Leads): a quiet saw, and a pulse an octave below, through a high-pass, then the Sallen-Key at full resonance, then a tube curve.
  The mod wheel opens it and adds vibrato, and both filters follow pitch bend. Loud chord −16.1 dBFS; it costs 1.7 times as much as Sync Lead.
  The first version didn't scream, as the owner heard. It was fed 16 dB hotter with 6 dB of Drive, which holds the resonance back, so its strongest
  overtone lay 10 dB below everything under 700 Hz. Fed quietly it lies 9 dB above, and the curve after the filter roughens it.

### The second round: flutes

Made 2026-12-29 with Pipe (sound-nodes.md, ND12), in a category of their own, **Winds**. The owner heard two versions of the Flute and the Bamboo
Flute and three of the Pan Flute, and kept these. All are at −18.0 LUFS and play one voice.

| Sound | What it is | Loud chord | Cost |
|---|---|---|---|
| Flute | An open pipe, blown gently; an EQ takes a little off its top. Notes that overlap are slurred | −14.3 dBFS | 6 % |
| Pan Flute | A closed pipe with a lot of air. Every note is a new tube, with its own puff | −10.0 dBFS | 8 % |
| Bamboo Flute | An open pipe with more even harmonics and air, which slides up into a note | −7.8 dBFS | 6–7 % |

* **Controls:** Tone, Air, Attack and Space.
* **Vibrato** is in the breath more than in the pitch. It waits 0.75 s (Bamboo Flute 0.9 s) and then takes over a second to grow, on slurred notes
  too, which start no envelope: a slowly following copy of the pitch tells when a note is new. The first versions had it after 0.45 s, which the owner
  found too soon. The mod wheel brings it at once.
* **The Flute's overtones** were too prominent at first. The jet now meets the edge more evenly and is blown less hard.
* **The Pan Flute's breath** was too little, then too much. It was then set by recordings of a siku (sound-nodes.md, ND12), with a stronger attack
  than those have, as the owner asked.

## 7. Tests

An engine test reads **every file in `app/sounds`**, so a new sound is covered by being there:

* It loads, is at the current version after migration, and holds only what SL1 allows.
* It has one note input, one audio output, three or four controls, a category from the list and a description.
* Low, middle and high notes, played softly and loudly: every sample is finite, there is sound, and louder velocity is
  louder.
* It is silent within ten seconds of the note's end, or the time its description gives.
* Every control changes the sound, and nothing breaks at either end of it.
* A note with the pitch bend all the way up or down is the note two semitones away, and the mod wheel changes the sound.
* A sound with a string in it (a Feedback in Note mode) is at the key's pitch from 10 ms after the note starts, to 12 cents.
* The category's phrase is within the loudness of SL9, and the chord under its peak.
* Two renders are the same to the bit (A3), and rendering allocates nothing, where the allocation guard is built in.

Cost is a hidden benchmark, `[.sound-bench]`, which also prints the loudness of the built-in instruments. It is run by
hand, as timings on a build server vary too much to fail on.
The rest of the suite covers SL4: inserting, replacing and undoing an instrument component, and the menu's contents.

None of this says whether a sound is good. **Each one is listened to by the owner before it goes in**, alone and in a
short piece with drums.

## 8. Steps

1. **Instrument components (SL4).** *Done 2026-12-28.* `insertNode`, `addTrack`, and the UI's roles. Useful without the rest. **S–M.**
2. **Sound files (SL2)** and the test that reads them (section 7), with the three existing instruments as the first files.
   **M.** *Done 2026-12-28.*
3. **The menu and browser (SL5).** **S–M.** *Done 2026-12-28.*
4. **The pilot's eight sounds,** and SL7–SL10 corrected by what they show. **M**, mostly listening.
   *Done 2026-12-28.*
5. **Stepping through sounds (SL6).** **S–M.** *Done 2026-12-28.*
6. **The remaining sounds,** a category at a time. **M–L.** *Done 2026-12-28.*

Stop after step 4 and decide whether thirty is still the right number.

Separate, and only if wanted:

**(SL13) A multi-stage envelope.** An FM operator's envelope on the DX7 has four levels and four rates. An ADSR has one
level to hold, so FM Electric Piano bends each of its envelopes with a Curve, which only works for sounds that fall to
nothing. A node with free stages would make FM brass and organs easier to build, and is what reading DX7 patch files would
need first. The pilot doesn't need it. Decide after step 4, by whether FM Brass can be made well without it.
It was: an ADSR with a slow attack on the modulator was enough, and the owner kept the sound (2026-12-28).
The node was then built for other sounds, as Stages (sound-nodes.md, ND1), with FM Strings and Hard FM Bass.

A dedicated node with six operators would be cheaper to run than 22 nodes. It is not needed for the numbers in SL10.

## 9. Decisions

| # | Decision |
|---|---|
| SL1 | A sound is a component: notes in, audio out, effects inside, only DAWg's own nodes |
| SL2 | Sounds are files in the saved components' format, shipped next to the app |
| SL3 | Projects keep their own copy; a changed stock sound changes no project |
| SL4 | A component that takes notes is an instrument, in the engine and the UI |
| SL5 | A Sounds folder first in the instrument menu, with your own under Yours |
| SL6 | Arrows in the inspector step through the sounds |
| SL7 | Three or four named controls, Tone first |
| SL8 | Velocity, pitch bend and mod wheel always do something |
| SL9 | −18 LUFS within 1 LU on a fixed phrase, and a loud chord below −1 dBFS |
| SL10 | 10 % of a core at 16 voices, 20 % with a note in the description |
| SL11 | Named by character, made from scratch, no converted factory data |
| SL12 | No recordings in the first version |
| SL13 | A multi-stage envelope is decided after the pilot |

## 10. Questions for the owner

1. **How many sounds?** *Recommended: thirty as the aim, eight as the pilot, and a decision after it.*
2. **Files or TypeScript (SL2)?** Files let you make sounds in DAWg and let the engine's tests read them, but take a step to
   set up. **Decided: files** (2026-12-28).
3. **What about FM Electric Piano (SL11)?** It is already public with its origin written beside it. Either keep it as it
   is, or make its values our own by ear. *Recommended: retune it by ear before the library ships, and ask a lawyer if DAWg
   is ever sold.*
4. **Effects on by default?** Reverb inside a sound can get in the way of a mix. *Recommended: Chorus where it is part of
   the sound, reverb low, and both on one control that goes to zero.*
5. **Is −18 LUFS right (SL9)?** Measured, and it fits the built-in instruments (SL9). Open only if you hear otherwise.
