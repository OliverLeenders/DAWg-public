# Design: nodes for the sounds we can't make yet

Status: **steps 1 to 4 built** (2026-12-28): Stages, Resonators and String, each with two sounds that the owner listened to and kept, and
the piano, which is in the library too. Step 5, two modes of the Filter, was built on 2026-12-29; its two sounds, Rubber Acid and Screamer, were each reworked after the owner heard them, and kept. Step 6, Rotary, was built the same day, and the owner chose it for Drawbar Organ. Pipe, which wasn't in the first plan, was built the same day too, and its three flutes are in the library. None of this has been tried in the running app. The rest is proposed. The decisions are numbered ND1–ND12 and summarised in section 8; the
questions for the owner are in section 9.

## 1. Goals and non-goals

The stock library (sound-library.md) had 46 sounds when this was written, made with the nodes there were. This plan adds what famous sounds beyond
those need:

| Sound | What is missing | Planned as |
|---|---|---|
| Faithful DX7 patches | An envelope with four levels and four times | **Stages** (ND1–ND3) |
| Church bells, gongs, plates, a piano's sound board | Many ringing partials at a price a voice can pay | **Resonators** (ND4, ND5) |
| Acoustic piano, better harps and guitars | A string that is stiff and still in tune | **String** (ND6, ND7) |
| TB-303, MS-20 | Their filters | two more modes of the **Filter** (ND8) |
| Hammond through a Leslie | A rotary speaker | **Rotary** (ND9) |
| Robot voices | A vocoder | **Vocoder** (ND10) |
| Flutes, pan flutes, organ pipes | A pipe that is blown | **Pipe** (ND12) |

Goals:

* Each node is useful on its own, in a voice graph and on a track, and not only for the sound it is named after here.
* A sound made with them stays within SL10: 10 % of a core at 16 voices.
* No existing project or stock sound changes.

Non-goals:

* **Pitch shifter and grain nodes** (shimmer reverb, frozen clouds). They are the largest job, serve effects more than
  instruments, and deserve a plan of their own.
* **Sounds that are recordings** (Mellotron, Korg M1, orchestra hits). They need recordings and licences, not nodes (SL12).
* Reading DX7 patch files. Stages is what that would need first; whether to do it is a question of its own (section 9).

## 2. What was measured first

Small programs outside the repository, on the owner's machine, one core, 16 voices at 48 kHz (2026-12-28). They leave out
parameters, smoothing and the engine's own overhead, so a finished node will cost more.

| | Share of a core |
|---|---|
| 8 / 16 / 32 / 64 resonators a voice, pitch held | 0.8 / 1.3 / 2.5 / 5.3 % |
| The same, pitch moving (coefficients every 16 samples) | 1.1 / 1.9 / 4.4 / 7.3 % |
| One string a voice, not stiff | 0.4 % |
| One string a voice, 8 all-passes for its stiffness | 1.2–1.4 % |
| Three strings a voice, 8 all-passes each | 4.1 % |

For comparison, Vibraphone has three partials, each an oscillator with an envelope, and takes 7 %. The plucked strings,
whose loops go through a Feedback node, take 8–10 %. Those are whole sounds, but the partials and the loop are most of them.

**How stiff strings behave.** A stiff string's partials lie above the multiples of its note, at n·f·√(1 + B·n²). All-passes
in the loop do that, as they delay low partials more than high ones. With values of B typical for a piano, and the best
setting for each key, the worst error of any partial below 4 kHz (at most the first 40) is:

| Key | Not stiff at all | 4 all-passes | 8 | 16 |
|---|---|---|---|---|
| C2 | 213 cents | 72 | 53 | 35 |
| C3 | 98 | 22 | 14 | 8 |
| C4 | 53 | 6 | 3 | 2 |
| C5 | 38 | 2 | 1 | 0 |

Two findings shaped this plan:

* **A separate all-pass node would put a string out of tune.** At C4 the eight all-passes hold 29 samples of a period of 184. Left
  in a Feedback loop uncorrected, they flatten the note by 2.6 semitones, and by 5 at C6. The correction depends on the key and
  the stiffness, so Trim can't make it. What is stiff has to know the pitch.
* **A Feedback loop can't be shorter than 18 samples (R3).** With eight all-passes, C7 leaves 11 for the loop. A node that loops
  sample by sample, as the Comb does, has no such limit.

So stiffness goes into a String node, not into an all-pass node of its own.

## 3. Stages: a multi-stage envelope

**(ND1) A new node, `dawg.stages`,** beside the ADSR. The ADSR has one level to hold, and its panel is built around that. The
LFO's Envelope mode draws any shape, but has one time for all of it, so a key or a velocity can't shorten one part.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Level 1, 2, 3 | 0–100 % | 100, 70, 50 | where each stage goes |
| Level 4 | 0–100 % | 0 | where it starts, and where it ends after the key is let go |
| Time 1–4 | 0–60 s | 5 ms, 300 ms, 1 s, 300 ms | how long each stage takes |
| Constant rate | off, on | off | the times are for a full swing, and a shorter one takes its share, as on the ADSR (M9) |
| Curve | Linear, Decibels | Linear | see ND2 |
| Speed | ±4 octaves | 0 | makes all four stages faster or slower |
| Loop | off, on | off | stages 1 to 3 repeat while the key is held |

It holds Level 3 while the key is down, then takes stage 4. Every parameter but the switches is a modulation target, worked out
at every sample while something moves and once when nothing does, as in the ADSR (M8). **Speed** is there so that one
cable from the key's pitch does what a DX7's rate scaling does. Notes, retrigger, Legato and the audio trigger work as the ADSR's.

**(ND2) Decibels** makes a stage fall in a straight line in dB over 96 dB, with 0 % silent. An oscillator's Level is in dB already, so
Linear into it falls as a DX7's does; Decibels does the same for an FM amount or a Gain. Rising stages then
start fast and slow down towards the top, as a DX7's do: from 50 dB down, exponentially towards a point 12 dB over the top. The
curve is that of the reference that FM Electric Piano was compared with (C9), and the tests hold it to its formula. In Linear
a rise is a straight line, so that it suits a cutoff too.

**(ND3) No bend handles.** Two stages make a bend, and handles on four stages would crowd the panel. The panel is the ADSR's
picture with four points to drag.

**What it makes simpler:** FM Electric Piano bends its envelopes with Curves to get a second, slower decay. It stays as it
is; the test is a copy built with Stages that sounds the same.

**Built (2026-12-28).** The copy of FM Electric Piano, with Stages at a constant rate for its four modulator envelopes, stays within
0.1 dB of the original from the attack to seven seconds in, from C2 to C6, at the same cost (14.9 % of a core against 14.6 %).
That comparison was made by hand and is not in the suite. One Stages costs about 0.04 % of a core per voice, no more than an ADSR: a block
without modulation or a trigger runs from note to note.

* **FM Strings:** a modulator for two carriers 7 cents apart. The brightness bites, dips and leans in again, which one decay can't draw.
  About 10 % of a core at 16 voices, the limit of SL10. A third carrier made the level of a held note swing by 10 dB and more.
* **Hard FM Bass:** a stack of three sine operators with levels that fall in dB at two speeds, and a plain sine under it, without which the
  note lost 7 dB right after its attack.

## 4. Resonators: many ringing partials

**(ND4) A new node, `dawg.resonators`.** Audio goes in and strikes a bank of up to 64 resonators, each with a pitch, a level and a
decay of its own. A click makes it a bell, noise a cymbal, a string's output a sound board.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Model | String, Bar, Tube, Bell, Membrane, Plate, Semitones | Bar | the ratios of the partials |
| Partials | 4–64 | 16 | how many |
| Pitch, Fine | as the Comb's, in semitones from C4 | 0 | the partial that is heard as the note: the lowest, but for Bell |
| Stretch | ±100 % | 0 | moves the upper partials apart or together |
| Decay | 10 ms – 60 s | 2 s | the lowest partial's time to fall 60 dB |
| Damping | 0–100 % | 50 % | how much sooner the high ones die |
| Position | 0–50 % | 20 % | where it is struck: partials with a still point there stay quiet |
| Tone | ±100 % | 0 | tilts the levels towards low or high |
| Width | 0–100 % | 30 % | spreads the partials over left and right |
| Level | ±48 dB | 0 | what comes out, before the limit: a single short click needs more, a long steady sound less |
| Mix | 0–100 % | 100 % | |

* Each resonator is a rotating pair of values, not the usual two-pole filter, so a bend moves its pitch without a jump in level
  and nothing can blow up as long as it decays. Four run at a time.
* A click rings at the same level whatever the Decay. A steady input would then grow with it, so the output has the
  soft limit of a Feedback node (R6).
* Partials above 20 kHz or half the sample rate are left out, and those that come near fade, so a bend doesn't switch one off.
* **The levels come from the theory of the thing struck** (as built): where a string, a free bar, a closed pipe, a round skin
  struck between its rim and its middle, and a hinged plate move, for each partial, at the point that Position gives. The power of all
  partials together is always the same, so Model, Partials, Position and Tone change the colour and not the loudness.
* **Bell** follows the partials that founders tune: the hum an octave below the note, the prime, a minor third, a fifth and the octave,
  then the rim's. Pitch is the note that is heard, the second partial. Most come in pairs up to 0.13 % apart, since no bell is quite
  round, and beat.
* **Damping** at 50 % halves the decay for every octave up, at 100 % it quarters it. **Stretch** at ±100 % squares the ratios or
  takes their roots. **Tone** tilts by up to 9 dB an octave, and levels off four octaves up.
* The coefficients are worked out every 16 samples, wherever a block ends, and only when something moved.
* The panel draws the partials that the engine itself works out (`resonatorPartials()`, through `nodes.response`): each a line as
  tall as it is loud, and brighter what is left of it after a second.
* **Cost** (one voice): 0.08 % of a core for 16 partials, 0.10 % for 64, 0.20 % for 64 while the pitch moves. A Comb takes 0.13 %.
* **Semitones** is a bank tuned to the keyboard and not to a note. On a track after the instrument, with its Mix on the
  sustain pedal through a Controller (CC 64), it is the strings of a piano ringing along. The Controller did not hear the pedal, which
  travels as an event of its own; it does since step 4.

**(ND5) The ratios are built in at first.** Many stock sounds use ratios of their own (Singing Bowl has pairs that beat), and a
list to edit is a panel's worth of work. It comes when a sound needs it.

## 5. String: a stiff string that stays in tune

**(ND6) A new node, `dawg.string`:** what goes in is the pluck or the hammer, what comes out is the string. It loops sample by
sample inside, as the Comb does.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Pitch, Fine | as the Comb's, in semitones from C4 | 0 | |
| Decay | 10 ms – 60 s | 4 s | the time to fall 60 dB; an envelope on it is the damper |
| Damping | 0–100 % | 30 % | how much sooner the overtones die |
| Stiffness | 0–100 % | 0 | how far the overtones are stretched; the middle is about a piano's |
| Position | 0–50 % | 15 % | where it is plucked |
| Strings | 1–3 | 1 | strings to a note |
| Detune | 0–20 cents | 1 | between those |

* **In tune by construction:** the node knows the delay of its own damping filter and all-passes at the note, and takes them off the
  loop. The stock strings do this with Trim, fitted by hand to one cutoff, which is why their Tone had to go after the loop.
* **Decay is a time,** the same on every key unless something moves it. In a Feedback loop it is an amount that has to be
  turned up along the keyboard.
* **As built** it is within 1 cent of the key from A0 to C8, at any Damping and Stiffness, and dies within 5 % of its Decay.
* **Damping** is a loss of its own, which grows with the square of the frequency and is the same on every key, as in wire: at 50 % what
  lies at 4 kHz dies in 0.3 s. It is taken off the note's own Decay, so with much of it the highest notes die sooner than Decay says.
* **Stiffness** follows the keyboard as a piano's strings do, least around C3. The all-passes are set so that the partial three quarters of
  the way up to 4 kHz is where it belongs, which comes within a few cents of the best setting found by trying them all.
* **Several strings** run side by side in one register, so three cost little more than one, and are together as loud as one.
* A string rests until something strikes it, and starts at that very sample. It is mono.
* What comes out has the soft limit of a Feedback node, inside the loop.
* **Cost** (one voice): 0.12 % of a core, 0.20 % when stiff, 0.25 % for three stiff strings, 0.44 % while their pitch moves. The
  Harp made with it takes 5–6 % at 16 voices, where the one before it, a Feedback loop, took 8–10 %.
* The panel draws the partials of the loop as it really is, as that of Resonators does.
* **All-passes:** eight, four where the string is too short for them, none when Stiffness is 0. In the bass that leaves
  the upper partials of a piano up to about a quarter tone off (section 2). Sixteen there cost twice as much and gain a third; to be
  decided by ear in step 4.
* The Comb stays as it is: a filter, with sounds that use it.
* The Feedback node stays the way to put anything else in a loop: the bow, a Saturator, a reverb.

**(ND7) The piano is a trial, not a promise.** It needs a hammer (noise and a pulse through a filter that velocity opens), two or
three strings a note, a sound board (Resonators, Plate) and strings that ring along (Resonators, Semitones). Known risks:

* **Strings that cancel.** Two strings of equal strength on a Harpsichord key were heard as a chorus (sound-library.md, section 6). A real
  piano's strings pull on each other through the bridge, which gives its fast then slow decay. The node may need that coupling.
* **Cost.** Three strings a note are 4 % before anything else, and a piano played with the pedal uses many voices.
* **Everyone knows how a piano sounds.** So it is made rough first and the owner decides, as with the bowed sounds.

**The piano (2026-12-28).** Made rough, then refined five times by the owner's ear. The owner then took it into the
library (`app/sounds/Keys/Piano.dawgcomponent`). It passes the library's rules: −18.0 LUFS, loud chord −4.7 dBFS, about 11 % of a core at 16 voices, which its description says. It has 24 voices, for the
pedal.

* **A yardstick.** It was fitted to ten recorded notes, C2 to G7, of the piano in the sound bank that Windows ships, which were only measured.
* **What a fit to partials misses.** The first one compared levels partial by partial, and the best answer to an irregular row it couldn't follow
  was a smooth one: a filtered sawtooth, as the owner heard at once. In the recording's low notes a partial lies 6 to 10 dB (rms) from the
  mean of its neighbours; in that fit it was 1.4 to 2 dB. The second fit asks for the same unevenness, and comes within 0.5 dB of it.
* **Coupling,** a ninth parameter of String (0–100 %, 0): what several strings do alike dies up to nine times as fast as what they do against
  each other, as they pull on one bridge. So a note dies fast at first and then slowly. It costs next to nothing. The panel's picture
  doesn't show it.
* **Detune is least at both ends of the keyboard.** High up, the same cents beat too fast: C6 swung by 20 dB as it died. Low down, the strings
  cancelled each other's overtones: around 1 kHz C2 fell 15 dB in a third of a second, the recording 4 dB. A real piano has one or two strings
  there.
* **The hammer** is one push of a third of a millisecond through two low-passes: the felt, and its skin, which a hard blow makes hard. A push of a
  millisecond cancels what lies near 2 kHz.
* **Low keys have three things of their own,** through a Curve that is 1 at C1 and 0 from A3 up: the hammer strikes at 17 % of the string at C2, and at 1 % from A3 up;
  the string goes through a bank of fixed Resonators, the wood, which makes some partials louder than others; and the knock is stronger.
  A second Curve takes back the loudness that the hammer's place adds.
* **Middle keys lose their overtones sooner,** through a Curve of their own that adds to String's Damping. The owner heard them as twangy and nasal.
  They didn't start with more between 800 and 2500 Hz than the recording, but kept it: over 0.3 s that range fell 1 to 3 dB, in the recording
  5 to 6 dB. And the hammer's two low-passes are half a turn apart where they cross, so that together they cut a hole between 1300 and 1700 Hz, with a hump
  above it. One of them is now turned over by a Utility.
* **Soft notes must be duller, on every key.** The recording has one strength, so the fit couldn't show that keys from C3 to G3 kept the same
  overtones however softly they were played: the hammer's low-passes lie far below or far above the notes there. The owner heard soft notes twang.
  Now the tone filter closes below a strength of 0.75, through one Curve for the strength and one for the key, and not from C4 up, where the hammer
  does it alone. The knock falls with the square of the strength.
* **What a key does through a Curve doesn't follow pitch bend,** so a Curve must be flat around the middle of the keyboard, or a bent note no longer
  sounds like the note it bends to.
* **The board** after the instrument must be quiet. Loud enough to be heard as a body, it made neighbouring keys differ by up to 12 dB high up,
  where a note has few partials. Now all 88 lie within 1 dB (rms) of their neighbours.
* **A Phaser that stands still** (Depth 0, Mix 100 %) delays low and high tones differently and changes nothing else. It takes about 5 dB off
  the peak of a loud chord, whose hammers all push in the same instant.
* The board, the Phaser and the strings that ring along (Resonators, Semitones, about 20 dB below the notes while the pedal is down) stand
  after the instrument, once for all its voices.
* **Still open:** in the recording neighbouring partials fade at rates of their own, 3 to 5 dB (rms) apart after a third of a second; here it is
  1 to 2 dB. String would need a loss that differs from partial to partial. A dense, loud piece in the low register peaks 0.5 dB over full scale.
  The top keys have dampers, which a real piano's don't.

## 6. Filters and effects

**(ND8) Two more modes of the Filter,** added at the end of the list so that saved ones keep their meaning. Both use the oversampling and
the solver structure of the Ladder (E1), and Drive and Resonance as it does. Slope is dimmed.

* **Diode:** the TB-303's ladder. Its stages load each other, so it is softer at the corner, and its resonance is thinner and
  stays below self-oscillation.
* **Sallen-Key:** the MS-20's low-pass, 12 dB an octave, with the clipping inside the resonance path, which is what makes it scream.

*Built 2026-12-29.* What they follow, and where they differ:

* **The Diode** is 1 / (8 (s + 1)⁴ − 8 (s + 1)² + 1), which is Stinchcombe's polynomial for the 303 with the first capacitor half the others. It
  would self-oscillate at a feedback of 17; 100 % is 5 % below that. The cutoff is where it resonates, so without resonance it is already 3 dB down
  three octaves below, as the circuit is. The feedback takes the bass down by up to 25 dB; the Ladder makes up for all of that, and the
  Diode for all but 6 dB. The 303's coupling capacitors, which add poles around 10 Hz, are left out.
* **The Sallen-Key** is 1 / (s² + (2 − k) s + 1): the later MS-20's, whose diodes sit in the feedback path. In the first MS-20 they sit in the
  path of the signal and distort everything, which a Saturator before the Filter does here. The bass keeps its level at any resonance. 100 % is k = 2,
  where it starts to self-oscillate, as the Ladder's is; the real one goes a little past that.
* In both, the input and the feedback go through a tanh each, the feedback's at twice the level. With one tanh around both, as in the Ladder, the
  resonance all but vanished under a full signal. A loud input still holds it back, so a scream wants a quiet input and no Drive.
* **Cost**, against the Ladder at the same setting: the Diode a third more, the Sallen-Key a sixth less.
* **Old projects.** Lanes and links hold a mode as its place in the list, from 0 to 1, so a longer list would have moved them to other modes.
  Project files are now version 20, and older ones are converted.

Acid Line stays as it is, or gets the Diode by a separate decision.

**(ND9) Rotary, `dawg.rotary`,** a stereo effect. The signal splits at 800 Hz into a horn and a drum. Each turns: its distance to
two microphones changes the delay (and so the pitch), the level and the brightness. Parameters: **Speed** (slow to fast), **Brake**,
**Horn** and **Drum** speeds, **Run-up** (the horn changes speed in about a second, the drum in several), **Mic distance**, **Width**,
**Drive**, **Mix**. That change of speed is the sound people know, and a Chorus can't do it.

*Built 2026-12-29.* How, and what isn't measured:

* **Speed is a knob, not a choice** of Stop, Slow and Fast, because a choice can't be modulated (modulation.md, M2) and the mod wheel has to
  reach it. The panel has the three buttons. The Brake lets both rotors come to rest facing the front.
* **There is no LFO.** A mouth goes round a circle, and how long its sound travels to each microphone, how loud it is and how much of its
  highs arrive follow from where it is and where it points. All six paths move every 16 samples and in a straight line between.
* **The horn is heard twice,** the second time from the cabinet's back wall, 26 cm behind the axis, 6 dB down. That is a horn that turns the
  other way, so its pitch falls while the other's rises.
* **Speeds:** 48 and 400 turns a minute for the horn, 40 and 340 for the drum. An owner measured 46 and 405, 38 and 395 on a 122XB, with
  0.9 s and 5.5 s to speed up. The drum takes five times Run-up here.
* **Set by judgement, not measured:** the horn's radius (19 cm, which has to fit a cabinet 52 cm deep), the drum's (15 cm), how much either loses
  from behind, and that they turn in opposite ways. Smith and others measured a horn and found that up to about 1.7 kHz it only gets quieter as
  it turns away, and above that duller too; the numbers for that are only in their plots.
* **Drive** is a tanh whose full scale stays full scale, so quiet sounds come up. The rest of the amplifier is the Saturator's business.
* **Cost:** 0.7 % of a core, once for a track.

**(ND10) Vocoder, `dawg.vocoder`,** an effect whose audio is the synth and whose key input is the voice, picked as a
compressor's sidechain is. 8 to 32 bands; **Attack**, **Release**, **Shift** of the voice's formants, **Consonants** (noise let through
where the voice hisses) and **Mix**. It can't be a stock sound, since those have no audio input (SL1), so it ships with a preset and an
example in its description.

**(ND12) Pipe, `dawg.pipe`,** a pipe that is blown across its mouth: flutes, recorders, organ pipes, and with a closed end pan
flutes and bottles. *Built 2026-12-29.* The owner chose it over sines and noise after hearing a rough one.

| Parameter | Default | Meaning |
|---|---|---|
| End | Open | a closed end leaves mostly the odd harmonics |
| Pitch, Fine | 0 | in semitones from C4, as String's |
| Breath | 70 % | an envelope on it, from 0, is the player |
| Overblow | 0 % | from 50 % on the pipe jumps to its octave, and closed to its twelfth |
| Aim | 50 % | where the jet meets the edge: at 0 only odd harmonics, higher up more even ones |
| Tone | 50 % | dark to bright |
| Air | 30 % | noise in the jet, some of which is heard beside the pipe: hardly any at 20, more air than note at 100 |

* **How it sounds at all:** what comes back up the pipe pushes a jet of air to and fro over an edge, which the jet feels only once it has
  crossed the mouth, and the jet drives the pipe. It is one loop with two delays and a tanh, as in Cook's slide flute.
  How a note starts, slurs, and gets more overtones with more breath comes from that and isn't added.
* **In tune by construction:** the jet has to give as much as the pipe loses, which decides how the two add up and so what the loop does to
  the phase at the note. The pipe's length is what is then missing. It is within 3 cents from C1 to C8 at any Breath, open and
  closed, and within 5 at any Aim and Tone. A real flute goes sharp when it is blown harder; this one doesn't.
* **It speaks** in about 65 ms at C4 and 25 ms at C6, also when blown softly.
* **Overblow leaves out** the jet's speeds at which a pipe can't decide between two notes, so it always ends up on one of them.
* **What goes in** goes into the pipe, and rings there without breath. A click on it is a tongue.
* **Set by ear and to four players' spectra** (Fletcher 1975): how much comes back, how far the jet is pushed, and how the even harmonics
  arise, which is a square after the loop and not a model of anything. A flute's own colour, weak below 500 Hz and above 1 to 2 kHz on
  every key, is an EQ in the sound, so that Pipe can be an organ as well.
* **Cost:** 0.25 % of a core a voice, 0.35 % while its pitch moves.
* **The Pan Flute's breath was measured** on 26 notes of a siku, tube by tube: above 1.5 kHz it lies about 23 dB under the held note,
  steady from the start. The sound has that much, and 5 to 9 dB more for the first tenth of a second, which the owner asked for.
* The panel draws the harmonics by playing the loop for a moment, as there is no formula for them.
* Clarinets and saxophones would be the same loop with a reed in place of the jet. Not planned.

## 7. Steps and tests

**(ND11) One node at a time, each with a sound that proves it.** A node is only kept if the owner likes a sound made with it.

| Step | What | Size | The sound that proves it |
|---|---|---|---|
| 1 | Stages, with its panel. *Done 2026-12-28; both sounds kept* | M | FM strings and a harder FM bass, which an ADSR can't shape |
| 2 | Resonators, with a panel that shows the partials. *Done 2026-12-28; both sounds kept* | M | Church Bell, Gong |
| 3 | String, with a panel. *Done 2026-12-28; the guitar kept, and the new Harp in place of the old* | M | A steel-string guitar; a Harp to compare with the stock one |
| 4 | Piano, rough. Stop and decide. *Done 2026-12-28; refined five times, then kept* | M | the piano |
| 5 | Filter: Diode, then Sallen-Key. *Built 2026-12-29; both sounds kept* | M | A second acid bass, an MS-20-like lead |
| 6 | Rotary, with a panel. *Built 2026-12-29* | M | Drawbar Organ, which now has it in place of its Chorus |
| – | Pipe, with a panel, and a Winds category in the library. *Built 2026-12-29* | M | Flute, Pan Flute, Bamboo Flute |
| 7 | Vocoder | M–L | a preset |

Steps 1, 2, 3, 5, 6 and 7 don't depend on each other. Step 4 needs 2 and 3.

Every node gets the tests nodes have: the same output at any block size, no allocation while playing, every value finite at
both ends of every parameter, old projects unchanged, and a figure in `tests/VoiceBenchTests.cpp`. And its own:

* **Stages:** each stage arrives at its level on time; let go in the middle of any stage; the copy of FM Electric Piano (section 3).
* **Resonators:** each partial's pitch within 1 cent and its decay within 5 %, from 20 Hz to 10 kHz and up to 60 s, where the numbers
  come closest to the limits of single precision; bends don't click; a steady input stays within the limit.
* **String:** within 3 cents of the key from A0 to C8, at any Damping and Stiffness; the partials against the formula in section 2.
* **Filter:** both modes stay finite at full Resonance and Drive while the cutoff sweeps; the response at low level against the
  linear formula; aliasing no worse than the Ladder's.
* **Rotary:** with the Brake on nothing moves; the pitch swing matches the speed and size; each rotor takes its time to change speed.
* **Pipe:** in tune over the keyboard at any Breath; more breath, more overtones; it overblows and comes back; it speaks in time.
* **Vocoder:** silence in the voice is silence out; a vowel's peaks land in the output's bands.

The stock sounds' own tests cover the new sounds by themselves (sound-library.md, section 7).

## 8. Decisions

| | |
|---|---|
| ND1 | Stages is a new node: four levels, four times, one Speed for all |
| ND2 | Linear or Decibels; in Decibels stages rise as a DX7's |
| ND3 | No bend handles |
| ND4 | Resonators: up to 64 partials struck by what goes in |
| ND5 | Built-in ratios first, a list to edit when a sound needs it |
| ND6 | Stiffness lives in a String node that tunes itself, not in an all-pass node |
| ND7 | The piano is made rough, then the owner decides |
| ND8 | Diode and Sallen-Key are modes of the Filter |
| ND9 | Rotary: a horn and a drum that take time to change speed |
| ND10 | The Vocoder's voice comes in as a sidechain |
| ND11 | One node at a time, each proved by a sound |
| ND12 | Pipe: a jet, an edge and a pipe, open or closed, that tunes itself |

## 9. Questions for the owner

1. **The order?** *Recommended: as in section 7.* If the piano matters most, start with steps 2 and 3. If quick, recognisable results do,
   start with Rotary.
2. **Should the six plucked stock strings move to the String node?** They would cost less and gain a Tone inside the string. But they were
   approved by ear. *Recommended: leave them, and compare only the Harp in step 3.*
   The owner preferred the new Harp (2026-12-28), which took the place of the old one. The other five stay as they are.
3. **Read DX7 patch files (.syx) later?** Stages makes it possible, and players have thousands of them. We would ship none, since the
   factory patches aren't ours (SL11). *Recommended: decide after step 1.*
4. **Is the Vocoder worth it,** as it gives an effect and no stock sound? *Recommended: yes, but last.*

## 10. Sources

* J. Rauhala, V. Välimäki: "Tunable dispersion filter design for piano synthesis", IEEE Signal Processing Letters 13 (5), 2006, and
  ["Dispersion Modeling in Waveguide Piano Synthesis Using Tunable Allpass Filters"](https://dafx.de/paper-archive/details/n4Qv1ScD_VbmqShsq0ZVQQ),
  DAFx 2006: closed formulas for the all-passes. Only the abstracts were read; section 2's settings come from a search of our own.
* J. O. Smith: [Physical Audio Signal Processing](https://ccrma.stanford.edu/~jos/pasp/), on dispersion and modal synthesis.
* M. Mathews, J. O. Smith: ["Methods for synthesizing very high Q parametrically well behaved two pole filters"](https://ccrma.stanford.edu/~jos/smac03maxjos/),
  2003: the rotating pair of ND4.
* V. Zavalishin: [The Art of VA Filter Design](https://www.native-instruments.com/fileadmin/ni_media/downloads/pdf/VAFilterDesign_2.1.0.pdf): the diode ladder.
* T. Stinchcombe: [Diode ladder filters](http://www.timstinchcombe.co.uk/index.php?pge=diode), with the TB-303's transfer function, and
  [A Study of the Korg MS10 & MS20 Filters](http://www.timstinchcombe.co.uk/synth/MS20_study.pdf), with both versions of the MS-20's.
* J. O. Smith, S. Serafin, J. Abel, D. Berners: ["Doppler Simulation and the Leslie"](https://ccrma.stanford.edu/~jos/doppler/dafx02.pdf), DAFx 2002:
  the horn's Doppler shift, and how it aims.
* [Speeds and run-up times of a Leslie 122XB](https://groups.google.com/g/alt.music.hammond-organ/c/eTiqh_4QsvE), measured by its owner, and
  [Wikipedia](https://en.wikipedia.org/wiki/Leslie_speaker) for the crossover and the usual speeds.
* N. H. Fletcher: ["Acoustical correlates of flute performance technique"](https://openresearch-repository.anu.edu.au/bitstream/1885/125582/1/Acoustical%20correlates%20of%20flute%20performance%20technique.pdf),
  JASA 57, 1975: spectra of four players, loud and soft, and vibrato, which is mostly in the overtones.
* [Perry Cook's slide flute](https://ccrma.stanford.edu/software/clm/compmus/clm-tutorials/pm.html), for the loop's layout, and
  [Flute acoustics](https://newt.phys.unsw.edu.au/jw/fluteacoustics.html), University of New South Wales.
* Wikimedia Commons: "Registro sonoro del Siku", Malta and Bajo Malta, Ira and Arca, each tube alone (CC BY-SA 4.0). Only measured;
  nothing of the recordings is in DAWg.
* The stiffness values B are typical ones, about 0.0005 at A0, 0.00015 at C3 and 0.01 at C7. Published figures differ widely, so they are
  to be set by ear.
