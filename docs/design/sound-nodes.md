# Design: nodes for the sounds we can't make yet

Status: **steps 1 to 4 built** (2026-12-28): Stages, Resonators and String, each with two sounds that the owner listened to and kept, and
the piano, which is in the library too. Step 5, two modes of the Filter, was built on 2026-12-29; its two sounds, Rubber Acid and Screamer, were each reworked after the owner heard them, and kept. Step 6, Rotary, was built the same day, and the owner chose it for Drawbar Organ. Pipe, which wasn't in the first plan, was built the same day too, and its three flutes are in the library. The Filter's FM input was built on 2026-12-30, with three sounds that the owner kept. The Low-pass Gate was built the same day, and so were Reed, and Lips, each with two sounds that the owner kept. Steps was built after them, with three sounds that the owner kept. Partials was built after them, with three sounds that the owner kept. The Pitch Shifter was built last, with three sounds that the owner kept. None of this has been tried in the running app. The rest is proposed. The decisions are numbered ND1–ND19 and summarised in section 8; the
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
| Clarinets, saxophones | A reed on a pipe | **Reed** (ND15) |
| Trumpets, trombones | A player's lips on a horn | **Lips** (ND16) |
| Wave sequences, chords on one note, chopped pads | A row of values that a parameter goes through | **Steps** (ND17) |
| A K5000's moving overtones, sounds whose overtones drift apart | Partials that each go their own way | **Partials** (ND18) |
| Shimmer reverbs, harmonisers, climbing echoes | An effect that shifts the pitch | **Pitch Shifter** (ND19) |
| West-coast plucks and bongos | A gate that closes the highs with the level | **Low-pass Gate** (ND14) |

Goals:

* Each node is useful on its own, in a voice graph and on a track, and not only for the sound it is named after here.
* A sound made with them stays within SL10: 10 % of a core at 16 voices.
* No existing project or stock sound changes.

Non-goals:

* **Pitch shifter and grain nodes** (shimmer reverb, frozen clouds). They are the largest job, serve effects more than
  instruments, and deserve a plan of their own. (Both were built later: Grains in synthesis-review.md, SR1, and the Pitch Shifter as ND19.)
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
* The panel (2027-01-02) draws the partials that the engine itself works out (`resonatorPartials()`, through `nodes.response`): each a
  line at its frequency, up from the axis as tall as it is loud when struck, and down as long as it rings, from 10 ms to a minute. The
  controls are points in that picture, and there is no knob:
  * **Pitch** is the note on the axis and **Decay** lies under it, at the time it rings. **Stretch** lies on the axis too, where two
    octaves above the note end up.
  * **Tone** and **Damping** are four octaves above the note, where Tone levels off, each on a dashed line that shows what it does to
    the levels and the times. The slopes of those lines are the engine's (`resonatorSlopes()`, with the partials), and the tests hold
    the partials to them. Tone's line shows the tilt only: the level that it is drawn at says nothing.
  * **Position** is a point on a picture of what is struck, from its edge to its middle. Semitones are as loud wherever they are
    struck, so there it is dimmed and locked.
  * Partials and Fine are numbers. Width, Level and Mix stand at the right, as in the other panels.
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
* **Stiffness** follows the keyboard as a piano's strings do, least around C3. The all-passes are set so that, on all but low notes, the partial three
  quarters of the way up to 4 kHz is where it belongs, which comes within a few cents of the best setting found by trying them all.
* **Several strings** run side by side in one register, so three cost little more than one, and are together as loud as one.
* A string rests until something strikes it, and starts at that very sample. It is mono.
* What comes out has the soft limit of a Feedback node, inside the loop.
* **Cost** (one voice): 0.12 % of a core, 0.20 % when stiff, 0.25 % for three stiff strings, 0.44 % while their pitch moves. The
  Harp made with it takes 5–6 % at 16 voices, where the one before it, a Feedback loop, took 8–10 %.
* The panel draws the partials of the loop as it really is: each a line as tall as it is loud, and brighter what is left of it after a
  second.
* **All-passes:** sixteen below 240 Hz, eight above, four where the string is too short for them, none when Stiffness is 0. They are exact at one
  partial only: three quarters of the way up at first, and since 2026-12-29 halfway up (0.55) from 120 Hz down, where the lower partials,
  which are heard most, had been stretched almost three times as far as meant. Until then low notes had eight too. The owner chose sixteen after
  comparing them on the Piano with the eight, aimed as before and aimed lower (at 0.4), which costs nothing but leaves the upper partials far too narrow.

  | A0 on the Piano, partial | 4 | 8 | 16 | 24 | 40 |
  |---|---|---|---|---|---|
  | meant | 4 cents | 18 | 70 | 151 | 367 |
  | eight, at 0.75 | 13 | 46 | 128 | 191 | 265 |
  | eight, at 0.4 | 6 | 23 | 70 | 114 | 173 |
  | **sixteen, at 0.55** | 6 | 23 | 80 | 144 | 244 |

  Sixteen held low notes of the Piano take 1 % of a core more. Harp and Steel Guitar, the other sounds with stiff strings, kept their loudness, and their
  audible partials moved by a few cents in the lowest octave and by next to nothing above it.
* The Comb stays as it is: a filter, with sounds that use it.
* The Feedback node stays the way to put anything else in a loop: the bow, a Saturator, a reverb.

**(ND7) The piano is a trial, not a promise.** It needs a hammer (noise and a pulse through a filter that velocity opens), two or
three strings a note, a sound board (Resonators, Plate) and strings that ring along (Resonators, Semitones). Known risks:

* **Strings that cancel.** Two strings of equal strength on a Harpsichord key were heard as a chorus (sound-library.md, section 6). A real
  piano's strings pull on each other through the bridge, which gives its fast then slow decay. The node may need that coupling.
* **Cost.** Three strings a note are 4 % before anything else, and a piano played with the pedal uses many voices.
* **Everyone knows how a piano sounds.** So it is made rough first and the owner decides, as with the bowed sounds.

**The piano (2026-12-28).** Made rough, then refined five times by the owner's ear. The owner then took it into the
library (`app/sounds/Keys/Piano.dawgcomponent`). It passes the library's rules: −18.0 LUFS, loud chord −4.1 dBFS, about 11 % of a core at 16 voices, which its description says. It has 24 voices, for the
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
* **Stretched tuning** (added 2026-12-29). The overtones of stiff wire lie above the multiples of the note, so a tuner widens the octaves until
  they beat least against each other: the bass ends flat and the treble sharp. Ours was in equal temperament to the cent. The curve comes from
  the partials measured on this Piano, every third key: from C4 up an octave's upper note is put on the lower one's second partial; below, on
  a compromise between its fourth and sixth. That is −15 cents at A0, −6 at A1, −3 at A2, 0 at A4, +8 at A6 and +36 at C8, which is about what is
  measured on real pianos (Railsback's curve, some ±35 cents). A Curve from the key to String's Fine does it, and pitch bend adds to it as before.
  From C5 up the octaves are now within 1 cent of the partial, where they were up to 26 off. In the lowest octave it is a compromise: no tuning
  fits all the partials at once. The owner asked for it after comparing. At first the bass went down to −28 cents, for the partials that eight
  all-passes gave; with sixteen it needs half of that.
* **Still open:** in the recording neighbouring partials fade at rates of their own, 3 to 5 dB (rms) apart after a third of a second; here it is
  1 to 2 dB. String would need a loss that differs from partial to partial. A dense, loud piece in the low register peaked 0.5 dB over full scale before the stretched tuning, which came with 0.4 dB more gain.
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
  reach it. The panel has the three buttons, and Speed as a fader beside the picture. The Brake lets both rotors come to rest facing the front.
* **The microphones are dragged to where they stand** in the panel's picture, either of them, and the other goes with it: how far from the axis is
  Mic distance, and how far round it Width. Everything else is a fader.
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
* Clarinets and saxophones have a reed in place of the jet, which is a node of its own (ND15).

**(ND13) An FM input on the Filter.** Audio into the cutoff, as on the Minimoog, in the Prophet-5's Poly-Mod and on the MS-20. *Built 2026-12-30*
(synthesis-review.md, SR9).

* **In octaves:** the cutoff is multiplied by 2^(**FM amount** × input). The amount goes from 0 to 10 octaves for a full-scale input and starts at 2,
  so a cable is heard at once. An Oscillator at its own −12 dB then swings the cutoff by half an octave.
* **Every sample** gets a cutoff of its own, at the oversampled rate. The input goes up to that rate through the same filters as the audio, so the
  two stay in step.
* **The port is the last one,** after the modulation slots. Before them it would have moved the slots of every saved graph, and port 1 is where a
  key input is looked for. It is mono, as both channels share the coefficients.
* **Not in the Notches and the Disperser,** whose rows of sections are too much work to set for every sample. Their fader is dimmed, as it is for
  the combs (modern-bass.md, MB9).
* **Without oversampling** the state-variable modes use the plain bilinear design once something has come in, until the next reset. It differs
  from the other design only near the top of the range.
* **Bounded:** full-scale noise on 10 octaves at full resonance doesn't make any mode run away.
* **Cost:** a mono voice with a cable costs 0.2 to 0.25 % of a core more at 2x, 0.1 % more for Low-pass without oversampling, and 0.45 % more
  for the Ladder at 4x. Without a cable the filter costs what it did.
* The panel has the amount as a fader, and draws a bar through the filter's point that shows how far the cutoff swings.
* **The bend has to move the cutoff too** where the filter is near whistling, as in Cross Bell. A key track from Note Expression alone leaves the
  whistle where it was.

The sounds, made on 2026-12-30: **Cross Bell** (Bells), a triangle through a Ladder close to whistling, shaken by a sine at no whole ratio;
**Snarl Bass** (Bass), two saws through a Ladder shaken by a triangle an octave down; and **Torn Lead** (Leads), a square through the Sallen-Key,
shaken by a saw 5 cents beside it. The owner heard them and kept all three (sound-library.md, section 6).

**(ND14) Low-pass Gate, `dawg.lowPassGate`.** Buchla's gate, which closes the highs together with the level. *Built 2026-12-30*
(synthesis-review.md, SR2).

A lamp shines on two light-sensitive resistors that the sound has to pass, with a capacitor after each. The resistors answer light within
milliseconds and forget it slowly, so a short flash opens the gate at once and lets it close the way a struck thing dies away. The circuit and its
values are Parker and D'Angelo's (section 10), with one state for each capacitor, so the resistors can move at every sample.

| Control | Range | Default | |
|---|---|---|---|
| Mode | Both, Low-pass, Gate | Both | highs and level; a steeper filter with a peak; the level alone |
| Strike | 0–100 % | 70 % | how bright the flash is that a note sets off |
| Velocity | 0–100 % | 50 % | how much weaker a soft note's flash is |
| Open | 0–100 % | 0 % | light that stays: for a cable from an envelope, an LFO or a sequence |
| Decay | 20 ms – 10 s | 600 ms | from full light to a hundredth of it |
| Colour | ±100 % | 0 % | capacitors up to four times smaller or larger, so the same light lets more or fewer highs through |
| Resonance | 0–100 % | 60 % | the peak in Low-pass, up to just short of whistling |

* **The light falls more slowly the darker it is.** The paper switches between two times and speeds the fall up while there is much light. Here the
  rate falls with the root of the light, down to 8 % of the fastest, below which the tail would never end. The rise takes 2 ms and the flash 10.
* **A harder strike is brighter and rings longer,** from the light alone, with no second envelope.
* **Strike and Open work on the fourth power,** so that the way through the knob sounds even. The cutoff in Both runs from about 100 Hz at 25 %
  over 4 kHz at 50 % to above hearing at 80 %.
* **The notes come in at a port of their own,** second after the audio. Without a cable there nothing strikes, and Open alone moves the light.
* **In a track's chain it starts open:** no notes reach an effect there, and a silent insert would look broken. A tied note doesn't strike.
* **Not modelled:** the lamp's own circuit and the output transistor. Both and Gate are linear; in Low-pass the feedback goes through a soft limit.
* **Against the paper:** the level at 60 Hz to 3 kHz in all three modes is within 0.5 dB of the published transfer function, at four openings.
* **Cost:** about that of the Filter's Low-pass at 2x, some 0.15 % of a core for a voice, in any mode.
* The panel draws one strike: how loud 100 Hz, 1 kHz and 5 kHz are over three seconds. Strike is a point at the left edge, where the strike
  begins, Decay one along the foot, on the axis of the seconds, and Open one at the right edge, beside a bar for the light there is now, on the same
  scale. Velocity, Colour and Resonance are faders.

Three sounds were made to hear it: **West Coast Pluck**, a folded sine; **Bongo**, a drum head's first modes; and **Water Drops**, a saw through
Low-pass close to whistling. The owner kept all three (sound-library.md, section 6).

The first Bongo stayed at one level for 150 ms, as the gate lets low notes through until it is nearly dark, and the owner found it not percussive
enough. The second falls about 15 dB within that time: its modes die away one after another, its pitch drops seven semitones at the stroke, and the
hand's slap is noise that goes past the gate.

**(ND15) Reed, `dawg.reed`,** a reed on a pipe, straight as a clarinet's or a cone as a saxophone's. *Built 2026-12-30* (synthesis-review.md, SR3),
after a trial in Faust that the owner heard and compared.

| Parameter | Default | Meaning |
|---|---|---|
| Bore | Straight | Straight has mostly odd harmonics, a Cone all of them |
| Pitch, Fine | 0 | in semitones from C4, as Pipe's |
| Breath | 70 % | an envelope on it, from 0, is the player. A note speaks from 15 % on, and gets louder and brighter from there |
| Bite | 50 % | how hard the lips press on the reed: loose speaks faster and is brighter, tight is rounder and needs more breath |
| Tone | 50 % | a low-pass that already opens with the breath, two octaves lower or higher |
| Twang | 50 % | a resonance at 1.5 kHz, up to 18 dB. At 0 the tone is that of the recordings |
| Air | 30 % | noise in the breath and beside the pipe, about that of the recordings at 30 % |

* **How it sounds at all:** breath presses on a reed that leaves a slit open into the mouthpiece. How much air gets through depends on the slit and
  on the pressure on both sides, and what comes back up the pipe moves the reed. The pressure and the flow depend on each other, which has an
  exact solution, so nothing is iterated.
* **The cone is played as a straight pipe** that is open at both ends, with the reed a third of the way along. That has the same resonances and is
  known as Benade's cylindrical saxophone. A real cone with a mouthpiece was tried first and lost its pitch and its register.
* **What is heard was fitted to recordings:** the University of Iowa's clarinet and alto saxophone, every note at three strengths. They were only
  measured; none of them is in DAWg. The strongest of the first twelve harmonics are about 4 dB off on average, for both instruments.
* **Tone follows the breath much more than in Pipe,** as the recordings do: soft notes are nearly round, loud ones have harmonics up to 10 kHz.
* **Twang goes beyond the recordings.** The owner found the first version dull. Of two others, as recorded and with more twang, they
  chose the second, which is 50 %.
* **In tune by construction, then by measurement:** the pipe is what the filters leave of the period, as in Pipe. The reed holds a note back too, by
  an amount with no formula. It was measured on 14 notes, at four strengths, three settings of Bite and three sample rates, and fitted. From C2 to
  C6 a note is within about 5 cents at any Breath, and within 10 at any Bite; up to C7 within 20 to 25. Above C7 the note stays at C7.
* **One register only.** Near a quarter of the pipe the octave takes over from the note, so the cone's reed stands further along, and below B2 on the
  other side of that point.
* **Whatever the breath sets is ramped,** the filters and the level too, and a new note glides there within some milliseconds if the last one still
  sounds. Without that every slur clicked in the trial.
* **What goes in** is blown into the mouthpiece with the breath. A second note there makes the reed growl.
* **It speaks** in 10 to 40 ms when loud. Very soft low notes take up to 0.2 s, so the sounds add some breath at the start.
* **Cost:** 0.35 to 0.4 % of a core a voice, 0.5 % while the breath moves.
* Pipe, Reed and Lips share the node around the loop, `engine/src/WindNode.h`.
* An oboe's narrower cone is not built.

**(ND16) Lips, `dawg.lips`,** a player's lips on a trumpet or a trombone. *Built 2026-12-30* (synthesis-review.md, SR3), after a trial that was
fitted to recordings and that the owner heard.

| Parameter | Default | Meaning |
|---|---|---|
| Horn | Trumpet | Trumpet or Trombone: the lips, the horn and its bell |
| Pitch, Fine | 0 | in semitones from C4, as Pipe's |
| Breath | 70 % | an envelope on it, from 0, is the player. From 15 % on a note gets louder and brighter; below that only softer |
| Press | 50 % | how hard the lips are pressed together: loose is brighter, tight is rounder |
| Tone | 50 % | how much of the highs is heard: a wide resonance around 4 kHz and a low-pass, which both open with the breath |
| Blare | 50 % | how steep a loud wave gets in the horn. At 50 % it is that of the recordings |
| Air | 30 % | noise in the breath and beside the horn |

* **How it sounds at all:** the breath pushes the lips open and they spring back, a mass on a spring that is tuned a little below the note. The slit
  between them lets air through as Reed's does, with the same exact solution, and what comes back from the bell keeps them swinging.
* **The horn is one delay line of a period.** A bell sends the lows back and lets the highs out, so there is a low-pass at its end, and what that
  holds back is what one hears. So the note chooses the length, as if every note had its own horn: it always plays the same resonance, and never
  falls into the one below or above.
* **The blare is a wave that steepens.** In a long narrow pipe the peaks of a loud wave travel faster than its troughs. On its way out the wave is
  read earlier the higher it is, which is that shift in one go. It is limited to what makes a sawtooth of it.
* **What is heard was fitted to recordings:** the University of Iowa's trumpet and tenor trombone, seven notes each, at three strengths. They were
  only measured; none of them is in DAWg. A harmonic is about 2 dB off on average, for both horns.
* **In tune by construction, then by measurement:** lips that swing above their own frequency play sharp, by more the less the bell sends back. The
  form of that is known, and how far it goes was fitted at three sample rates, for any Breath and Press. The horn and the lips are tuned down
  together: with the horn alone the tone changed. A note is within 5 cents from E2 to C6, and within 12 up to C7, where it stays.
* **The start of a note is helped.** From nothing, a low trumpet note took 0.2 s to grow. For as long as there is little of it, the lips swing more
  freely and wider, as a player's do behind the tongue. Now the trumpet's lowest notes take about 70 ms, its middle ones 15 to 35 ms and the
  trombone's 30 to 110 ms. Recorded players are still faster on the lowest notes.
* **Without breath the lips let go,** so a note ends with it. Before that it rang on for almost half a second.
* **What goes in** is blown into the mouthpiece with the breath, as in Reed.
* **Cost:** 0.47 % of a core a voice, 0.62 % while the breath moves.

**(ND17) Steps, `dawg.steps`,** a modulation source that goes through up to sixteen values. *Built 2026-12-30* (synthesis-review.md, SR5). On an
Oscillator's Position it is a wave sequence, on a pitch an arpeggio inside one voice, on a cutoff or a Gain a rhythm. It is not the Step
Sequencer, which makes notes.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Steps | 1–16 | 8 | how many play |
| Step 1–16 | ±100 % | a pattern | the value of each |
| Length of each | 1–16 | 1 | how many units long it is |
| Glide of each | 0–100 % | 0 | the share of it that is spent on the way from the value before |
| Tempo sync, Step length, Step time | 1/64T to 4/1, or 1 ms to 10 s | on, 1/16 | the unit |
| Retrigger | off, on | on | on, it starts with the note or the audio trigger; off, it runs with the song |
| Mode | Loop, Once | Loop | whether it goes round, or stays on the last step |

* **Its place in the sequence says everything.** Nothing else is carried from sample to sample, so it plays the same at any block size, and from the
  middle of a song as from its start.
* **There is no smoothing of its own.** A step without a glide is a real jump, as an LFO's square is, and what it modulates takes the click out of
  it (modulation.md, M5).
* **The first step of a note doesn't glide,** as there is nothing before it. The second time round it glides from the last.
* **A sequence that runs with the song goes on when the song stands still,** at the tempo there, so that one can play it without starting the song. An
  LFO or a Random that is synced does the same (modulation.md, M4).
* **Values, glides and the unit can be modulated;** the lengths can't, as every step after would move. A new unit takes the place it would have had
  all along, as the LFO's does (modern-bass.md, MB8), so it stays on the beat.
* **Two in a row make a strike:** a value, then one of nothing with a glide of 100 %, which is its decay.
* **The panel** draws the steps as bars around zero, each as wide as it is long. Dragging across them draws the values, with Shift in twelfths, which are
  semitones when the whole way up is an octave. A bar's end sets its length and Alt+drag its glide. The chosen step has a knob for each.
* **Cost:** about 0.02 % of a core a voice, less than a Stages: while no cable or trigger moves it, it runs from corner to corner.

**(ND18) Partials, `dawg.partials`,** an oscillator made of up to 64 sines. *Built 2026-12-30* (synthesis-review.md, SR7). A wavetable holds overtones
that are in tune and move together. These need not be in tune, and each comes, goes and wanders by itself. Resonators have such partials too, but
have to be struck and only die away; these hold.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Partials | 1–64 | 32 | how many |
| Pitch, Fine, Level | as the Oscillator's | 0, 0, −12 dB | |
| Tilt | −24 to 6 dB an octave | −6 | how much quieter each octave up is; −6 has a saw's levels |
| Odd/Even | ±100 % | 0 | at −100 % no even ones, at 100 % no odd ones but the first |
| Stretch | ±100 % | 0 | moves the upper partials apart or together, as Resonators' does |
| Comb | 0–100 % | 0 | takes away the partials between its teeth |
| Spacing, Shift | 2–32 partials, ±100 % of a spacing | 8, 0 | where the teeth are |
| Rise | 0–20 s | 0 | the time until the 64th partial has come in, the lowest first |
| Fall | 0–200 dB a second | 0 | how fast a partial an octave up dies; two octaves up, twice as fast |
| Level drift, Pitch drift | 0–100 %, 0–100 cents | 0 | how far each wanders by itself |
| Drift rate | 0.01–20 Hz | 0.5 | how fast |
| Width | 0–100 % | 30 % | spreads the partials over left and right |
| Random phase, Seed, New per play | as the Oscillator's | 100 %, 0, off | |

* **A few controls, and not 64 bars to draw.** Drawing a spectrum is a table's job, and belongs to the Oscillator if anywhere. What shapes many partials
  with one knob can be modulated, and that is what makes them move.
* **The power of all partials together is always the same,** as with Resonators, so the shaping controls change the colour and not the loudness.
  Rise, Fall and the drifts come after that and do change it.
* **The first partial is the note.** Fall, Rise and Pitch drift leave it alone, Width leaves it in the middle, and Stretch doesn't move it.
* **The comb counts partials and not Hz,** so it follows the note. A whole Shift is where it began: a saw-shaped LFO over 100 % moves it on for ever.
* **Rise and Fall start with the voice.** A note that takes over a sounding voice, in Mono or Legato, goes on where the last one was. On a track they start
  when playing does.
* **What is random depends on the note and the Seed,** as the Oscillator's phases do, so a song sounds the same every time.
* **How it works:** each sine is a pair of values turned by an angle, as a Resonators partial is. Every 32 samples the angles and levels are worked out
  anew, wherever a block ends, and the levels move there in straight lines. Partials too high to hear are faded out and then left out.
* **The panel** draws the partials the engine works out (`oscillatorPartials()`), each bright for what Fall leaves of it after a second. Dragging
  across moves the pitch, up and down the tilt.
* **Cost** (one voice, by comparison with Resonators' figures, on a busy machine): 32 partials about 0.08 % of a core, 64 about 0.15 %, 64 that all drift
  about 0.25 %.
* **Left for later:** taking a recording apart into partials. A table cut from one at each cycle does it for a steady note.

**(ND19) Pitch Shifter, `dawg.pitchShifter`,** in voice graphs and on tracks. *Built 2026-12-30* (synthesis-review.md, SR8). It multiplies every
overtone by the same number, so a note stays a note; the Frequency Shifter adds the same number of hertz to each, which bends it out of tune.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| Shift | ±24 st | 12 | how far, in whole semitones |
| Bend | ±24 st | 0 | the same, but smooth: the one to modulate for a dive or a glide |
| Fine | ±100 ct | 0 | |
| Spread | 0–50 ct | 0 | up on the left, down on the right; a few cents make a sound wide |
| Size | 20–300 ms | 80 ms | the pieces it plays: long for chords, short for drums and fast lines |
| Delay | 0–1 s | 0 | the shifted sound comes later |
| Feedback | 0–90 % | 0 | sends it round again, shifted again each time |
| Mix | 0–100 % | 100 % | |

* **How it works:** it reads what was just played faster or slower than it came in. The reading place runs away from the present or towards it, so
  every so often it has to jump. A jump to just anywhere cuts into the wave and makes the note warble. Here it looks for the place where the wave looks
  most like what it is playing, and fades over to it. For a single note that is a whole number of cycles away.
* **Single notes come out clean,** chords less so, as no place fits all of their notes at once. What doesn't belong there, against what does, for a
  sound of twelve overtones a note: a plain shifter that jumps anywhere is no quieter than the sound itself at an octave up. This one is
  49 dB or more down for a single note at any shift, and for a chord of four notes an octave up 30 dB down at the longest Size and about 10 dB at a
  Size of 60 ms. So Size is a control: a drum hit wants short pieces, as a long one can be heard twice.
* **Why not a spectral shifter:** it would do chords better, but comes tens of milliseconds late and smears attacks. The owner had also found Rubber Band's
  real-time mode too artificial for voices (pitch-correction.md, section 5.1). DAWg's PSOLA shifter needs to know the pitch beforehand.
* **It counts as no latency, but the sound comes late.** Going down, it starts at once and falls behind by up to about a Size before each jump. Going up,
  it has to have something ahead of it to read: up to a Size and a half at an octave, two at two octaves. That can't be made up for elsewhere, as it
  changes all the time. A shorter Size is the remedy.
* **What would end up above half the sample rate** is taken out before the shift, or it would come back down.
* **Without Spread both sides jump together,** so the sound stays where it is between them.
* **Feedback** goes through the same limits as the Frequency Shifter's (`engine/src/ShiftLoop.h`): it can't run away. With a Loop Reverb and a Feedback
  node around it, a loop makes a shimmer (feedback-routing.md, 2.6).
* **The panel** shows four octaves of keys with the note that comes in at the middle, and where each side's goes, then what the Feedback sends round.
  That line has two points: its top moves it in whole semitones, which is Shift, and its middle smoothly, which is Bend. Fine is a point along the
  foot, Spread a column that opens from its middle, and the rest are faders. Seven presets.
* **Cost:** about that of an OTT, up to twice that with a Spread and a long Size.
* **Left for later:** a Delay in time with the song. Until then a Feedback node can do it.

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
| – | Reed, with a panel. *Built 2026-12-30* | L | Clarinet, Saxophone |
| – | Lips, with a panel. *Built 2026-12-30; both sounds kept* | L | Trumpet, Trombone |
| – | Steps, with a panel. *Built 2026-12-30; all three sounds kept* | M | Wave Dance, a rhythmic wave sequence as the Wavestation's; Gated Pad, Arcade Lead |
| – | Partials, with a panel. *Built 2026-12-30; all three sounds kept* | L | Tidal Glass, a pad whose overtones drift apart and back; Crystal Pluck, Comb Bass |
| – | Pitch Shifter, with a panel. *Built 2026-12-30; all three sounds kept* | M | Halo Pad, a pad with a shimmer; Skyward Pluck, Stadium Lead |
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
* **Reed:** in tune from C2 to C7 at any Breath and Bite, without a jump to another register; slurs and sudden changes of breath don't click.
* **Lips:** in tune from E2 to C6 at any Breath and Press; harder is louder and brighter; a note speaks in time and ends in silence; slurs don't
  click.
* **Steps:** every step at its time with its length and glide; with the note, with the song and with the song stopped; once and round again; a new unit
  stays on the beat.
* **Partials:** each partial's level and pitch against the controls, one by one; as loud whatever the shape; Rise and Fall in time; each drifts by
  itself and the same on every play; moving any control doesn't click; as loud and in tune after a minute.
* **Pitch Shifter:** single notes in tune and clean at any shift and sample rate; chords cleaner with a longer Size; nothing comes back from above half the
  sample rate; a glide and any change of a knob without a click; all the Feedback dies away.
* **Low-pass Gate:** each mode against the published transfer function; the highs go first; a harder strike rings longer; it ends in silence.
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
| ND13 | The Filter's FM input counts in octaves and comes after the modulation slots |
| ND14 | Low-pass Gate: the published circuit, struck by the note or lit by a cable |
| ND15 | Reed: a slit, a reed and a pipe, straight or a cone, fitted to recordings, with a Twang that goes beyond them |
| ND16 | Lips: a mass on a spring at a horn of one period, whose loud waves steepen, fitted to recordings |
| ND17 | Steps: up to sixteen values with lengths and glides, with the note or with the song |
| ND18 | Partials: up to 64 sines shaped by a few controls, each coming, going and drifting by itself |
| ND19 | Pitch Shifter: pieces that are joined where the wave fits best, with a Size to choose between chords and attacks |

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
* [Piano acoustics](https://en.wikipedia.org/wiki/Piano_acoustics) (Wikipedia), on Railsback's curve, for the piano's stretched tuning.
* J. O. Smith: [Physical Audio Signal Processing](https://ccrma.stanford.edu/~jos/pasp/), on dispersion and modal synthesis.
* M. Mathews, J. O. Smith: ["Methods for synthesizing very high Q parametrically well behaved two pole filters"](https://ccrma.stanford.edu/~jos/smac03maxjos/),
  2003: the rotating pair of ND4.
* J. Parker, S. D'Angelo: ["A Digital Model of the Buchla Lowpass-Gate"](http://research.spa.aalto.fi/publications/papers/dafx13-lpg/DAFx2013-LPG.pdf), DAFx-13,
  2013: the circuit, its values and the light-sensitive part's behaviour, for ND14. Nothing of their code was used.
* V. Zavalishin: [The Art of VA Filter Design](https://www.native-instruments.com/fileadmin/ni_media/downloads/pdf/VAFilterDesign_2.1.0.pdf): the diode ladder.
* T. Stinchcombe: [Diode ladder filters](http://www.timstinchcombe.co.uk/index.php?pge=diode), with the TB-303's transfer function, and
  [A Study of the Korg MS10 & MS20 Filters](http://www.timstinchcombe.co.uk/synth/MS20_study.pdf), with both versions of the MS-20's.
* J. O. Smith, S. Serafin, J. Abel, D. Berners: ["Doppler Simulation and the Leslie"](https://ccrma.stanford.edu/~jos/doppler/dafx02.pdf), DAFx 2002:
  the horn's Doppler shift, and how it aims.
* J. O. Smith: ["Digital Waveguide Single-Reed Implementation"](https://ccrma.stanford.edu/~jos/pasp/Digital_Waveguide_Single_Reed_Implementation.html):
  the reed at the end of a delay line, for ND15.
* University of Iowa Electronic Music Studios: [Musical Instrument Samples](https://theremin.music.uiowa.edu/MIS.html), free to use without
  restrictions. Clarinet and alto saxophone, measured for ND15, trumpet and tenor trombone for ND16.
* R. Cooper, J. Abel: "Digital Simulation of 'Brassiness' and Amplitude-Dependent Propagation Speed in Wind Instruments", DAFx 2010: a wave that is
  read earlier the higher it is, for ND16. The code is our own.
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
