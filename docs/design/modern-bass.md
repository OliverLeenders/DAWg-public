# Design: nodes for modern bass sounds

Status: **step 1, OTT, built** (2026-12-29), with two sounds made with it, Yoi Growl and Yay Growl (sound-library.md, section 6), and
**step 2, Notches and Disperser, built** the same day, with Neuro Reese and Laser Bass. **Step 3, the Growl and Vowels tables, built** then too. Colour Bass is made. **Step
4, the Frequency Shifter, built** too, with Rising Bass and Metal Growl, and **step 5, speed steps for the LFO**. The Filter's Comb +, Comb -, Peak and Band-reject were added on 2026-12-31. None of it has been tried in the running app. The rest is proposed. Decisions are numbered MB1 to MB10 and summarised in section 6.

## 1. Goal

Growls, talking basses, wobbles and colour bass, as in dubstep and its relatives, made with voice graphs. Two producers who are known for
them, Virtual Riot and Au5, show how they work in videos (section 7). What they have in common:

* **A bright, rough source:** frequency modulation, a wavetable, or a detuned stack.
* **A filter or a wavetable position that an LFO moves,** so the formants move as in speech.
* **Distortion, then upward and downward compression in bands** ("OTT"), often several times in a row. It turns up the faint overtones
  between the loud ones, and that is most of what makes these sounds sound finished.
* **Phasers and combs that stand still,** for the nasal peaks, and **moving notches** for the ones that roll.
* **A clean sub beside all that,** which none of it touches, and a chorus or something like it for width above the sub.

DAWg has the sources, the filters, the distortion, the still phaser, the comb and, for colour bass, the Resonators, which ring at a chord's
notes. It lacks:

| Missing | Planned as | Step |
|---|---|---|
| Compression up and down in bands | **OTT** (MB1 to MB4) | 1, built |
| Many notches that move, and the "laser" smear | two more types of the Filter (MB5) | 2, built |
| Growl and vowel wavetables | built-in tables of the Oscillator (MB6) | 3, built |
| Shifting every overtone by the same number of hertz | **Frequency Shifter** (MB7) | 4, built |
| A wobble whose speed follows velocity or a macro, in time | steps for a synced LFO's Cycle (MB8) | 5, built |
| The sounds themselves, about eight | stock sounds, each kept only after the owner has heard it; nine are made | 6 |

Left out: resampling a sound into a wavetable inside DAWg. It is a good idea and a larger feature of its own.

## 2. OTT

**(MB1) OTT, `dawg.ott`, is one node,** not a component made of a Band Split and Compressors. Our Compressor only turns down, and three
of them with their upward halves would be ten nodes in every voice that wants it, often three times over. It works in a voice graph and
on a track, in mono after a mono source.

**(MB2) Three bands, each with a curve that goes both ways.** What is above the upper threshold is turned down to about there, and what is
below the lower one is turned up. The crossovers are the Band Split's own (minimum phase, 24 dB an octave), so there is no latency.

| | Low | Mid | High |
|---|---|---|---|
| Turned down above | -33.8 dB, 66.7:1 | -30.2 dB, 66.7:1 | -35.5 dB, no higher |
| Turned up below | -40.8 dB, 4.17:1 | -41.8 dB, 4.17:1 | -40.8 dB, 4.17:1 |
| Then made up by | 10.3 dB | 5.7 dB | 10.3 dB |
| Attack, release at Time 100 % | 47.8, 282 ms | 22.4, 282 ms | 13.5, 132 ms |

Each band also gets 5.2 dB before all that. The crossovers (88.3 Hz and 2.5 kHz), the ratios and the gains are the published values of the
well-known preset. We found **no source for the thresholds and the times**: they are from memory and were kept because they sound right,
not because they are confirmed.

A band's level is its RMS over 10 ms, of the louder channel, and both channels get the same gain. The gain moves in decibels towards what
the curve asks for, with the attack on its way down and the release on its way up.

**(MB3) The lift ends.** Upward compression alone would turn silence up for ever, and with it hiss, and the last of every note. So the
lift grows down to -80 dB, where it is about 30 dB, and from there shrinks to nothing at -100 dB.

**(MB4) The gains are worked out every 16 samples,** from the 16 before, and move evenly in between. The result doesn't depend on the block
size. It costs 61 ns a sample for a voice in stereo, 0.3 % of a core, a little more than a Formant and less than a Ladder filter.

The parameters:

| | |
|---|---|
| Depth | How much of it, in decibels: at 50 % every gain is half as far from none. Not a blend with the dry sound, so nothing cancels |
| Time | Scales every attack and release, 10 to 1000 % |
| Upward, Downward | How much of each half |
| Low, Mid, High | Each band's level |
| Low / mid, Mid / high | The crossovers |
| Input, Output | Input decides how hard it is driven |

All of them can be modulated.

Good to know when making a sound:

* **Put it before the amplitude envelope,** not after. After it, it turns the release back up.
* **The start of a note gets through** before the gain has come down, as with any compressor that has no lookahead. One OTT adds about 3 dB
  of peak that way. Three in a row added 16 dB in our test, so end a chain with a Clipper or a Limiter.
* **It turns everything up that is quiet,** also what a filter was to take away. That is the point in a growl. For the sub it isn't, so the
  sub goes around it.

## 3. OTT's panel

*Redone 2026-12-31, on the owner's word:* it had eleven knobs beside a picture of 232 px in a card of 600. Now the controls are parts of the
picture, which is 426 px wide, and Depth is the only knob. From left to right, as the sound goes through it:

* **Input,** a fader with the level that comes in inside it.
* **Upward and Downward,** one slider with two ends around the picture's zero line: how far the bars may go up, and how far down. What Depth
  leaves of it is bright.
* **The bands** side by side, as wide as they are on a log frequency axis, over the spectrum that comes out. In each a bar shows how far it is
  being turned up or down right now, and a line its own level. A band drags up and down, a crossover left and right. The frequencies are named
  as in the EQ.
* **Output,** a fader with the level that goes out.
* **Depth,** and **Time** as a picture of what a loud note of 150 ms does to the gain. It drags sideways: further is slower.

A name gives way to the value while it is pointed at, and a number can be typed in, after a click on the value or on the control itself. Every one of them does what a knob does: Shift, a
double-click to reset, modulation dropped on it and shown on it, Alt-drag, MIDI learn, automation, links and Map mode. That is in
`ui/src/dock/Grip.tsx`, for other panels to use, with the faders in `Fader.tsx` and the lines over a spectrum in
`SpectrumEdge.tsx`; the upright slider (`ParamSlider.tsx`) is built on it too.

## 4. The steps to come

* **(MB5) Notches and Disperser are types of the Filter,** as Diode and Sallen-Key are, so they get its cutoff, tracking and modulation.
  *Built 2026-12-29:*
  * **Notches:** 1 to 16 of them, half an octave apart, with the middle of the row at the Cutoff. Resonance narrows each from a quarter of its
    frequency to a fiftieth. The Phaser stops at six notches and moves by itself; these go where an LFO, an envelope or a key puts them. A
    notch that is moved past 18 kHz fades away before 20.
  * **Disperser:** 4 to 64 all-passes at the Cutoff. They change no level, but each holds back what is near the Cutoff by 4 / (k w) seconds, so
    the start of a note turns into a falling "pew". Resonance raises that by narrowing the band, from k = 1.4 to a tenth of it. At 300 Hz with
    48 all-passes and 15 % resonance it is about 100 ms.
  * **Count** says how many: notches, or all-passes in fours. It takes the place of Slope in the panel, as Slope says nothing here. It can be
    automated, not modulated.
  * **Drive** comes before them, and only it is oversampled. Without Drive, oversampling off saves its cost and loses nothing.
  * **The Disperser's curve is a flat line,** which is true and says little. A picture of the delay could take its place.
  * **Cost:** 8 notches take a quarter of what a Ladder takes, and 32 all-passes as much as one. 64 all-passes in stereo, swept, take 1.8 % of
    a core for each voice.
  * **Old projects:** files are now version 21. Lanes and links on the Filter's mode are converted, as for version 20.
* **(MB9) Comb + and Comb - are types of the Filter too,** for sweeps. The Comb node stays, for a comb that is tuned in semitones.
  *Built 2026-12-31* (`engine/include/dawg/SweepComb.h`):
  * **The Cutoff is the first peak.** Comb + peaks there and at all its harmonics, and lifts 0 Hz as much. Comb - peaks at the odd ones only,
    which sounds hollow. So everything that moves a cutoff sweeps a comb: envelopes, LFOs, key tracking, and dragging the point in the panel.
  * **Resonance** is the feedback, in even steps of dB: the peaks rise by as much as the dips between them fall, up to 20 dB each. Noise comes
    out equally loud at any setting. At 0 % the comb leaves the signal as it is.
  * **The delay glides** from sample to sample, so a sweep has no steps. It is at least two samples long, so Comb -'s first peak stops at a
    quarter of the sample rate (12 kHz at 48 kHz).
  * **Drive** comes before the comb, and only it is oversampled. There is no Slope, Count or FM input.
  * **Against the Comb node:** that one also has feed-forward, Damping, Mix and Fine, and its peaks stay at the input's level. Its pitch follows a
    note exactly through one cable. A Filter's cutoff takes two, or a Math node that doubles the signal.
  * **Cost:** 14 ns a sample with oversampling off, 18 swept, 23 swept in stereo (0.07 to 0.11 % of a core), half of what the Comb node takes.
    Every Filter holds the two delay lines, 32 KB at 48 kHz, as its type can change while it plays.
  * **Old projects:** files are now version 22, with the Filter's mode converted as before. In saved components, depths on the mode are now
    converted as well.
* **(MB10) Peak and Band-reject,** two more simple types, for sweeps that keep the rest of the sound. *Built 2026-12-31:*
  * **Peak** raises the cutoff and leaves everything far from it alone. Resonance is its height, 0 to 24 dB, and the higher the narrower. At 0 %
    it leaves the signal as it is. It has no Slope.
  * **Band-reject** takes a band away around the cutoff and is flat outside it. Resonance raises a peak at each of its two edges, by as much as
    the Low-pass's at the same setting (28 dB at 100 %), so a sweep moves two formants at once. Slope is how steeply it falls from them.
  * **Width,** a parameter of the Filter for this type only, is how far apart the edges are: 0.5 to 6 octaves, 2 at first. In the panel both edges
    are lines to drag. It can be modulated, which moves the two peaks against each other while the Cutoff moves them together.
  * **Resonance first set the width,** and the edges had no peaks. The owner found that it sounded like a slope and not like a resonance, and
    knew the two peaks from Serum.
  * **Against the Notch:** that one removes a narrow place, with sides that lean over several octaves, and its Resonance makes it narrower. The
    Band-reject has walls, a floor and peaks.
  * **How it is made:** it is the Low-pass of the same Slope and Resonance with its integrators replaced by resonators at the cutoff
    (`FilterNode::BandStop`), which turns its cutoff into the two edges. A first version ran two state-variable stages for each of the Low-pass's
    one after the other. It had the same response, but a fast modulation of the width made it spike tenfold, because one stage lifts what the
    other takes down. In the resonators no energy can arise, whatever is modulated.
  * **Both use the FM input.** The Band-reject is of the bilinear design without oversampling too, as its upper edge can lie past Nyquist. Without
    oversampling, that edge is a little lower than it says when it is above about 5 kHz.
  * **Cost** at 2x: the Peak 0.16 % of a core, the Band-reject 0.24 % at 12 dB and 0.32 % at 48 dB, swept. The Low-pass takes 0.19 % at 12 dB.
  * **Old projects:** these came into file version 22 together with the combs.
* **(MB6) Tables:** two more choices of the Oscillator's Table, computed by us on first use (`engine/src/VoicedTables.cpp`), which takes about 50 ms
  each. *Built 2026-12-29:*
  * **Growl:** a saw whose phase a sine an octave up pushes about, distorted, goes through a mouth of three formants, then through a light
    distortion and a lift of the highs. Position moves the mouth from "ee" through "o", "a" and "e" to "ee", so an LFO over any part of it
    says something else.
  * **Vowels:** the Formant node's A, E, I, O and U, evenly spaced along Position.
  * **Their formants move with the note,** as any wavetable's do. Growl's stand where they should at C2, those of Vowels at E2. For a voice that
    keeps its vowel over the keyboard, the Formant node is right.
  * **Every frame is as loud as the others,** and neighbours don't cancel, so moving Position only changes the vowel.
  * **Cost:** a voice with one oscillator that an LFO moves takes about 1 % of a core. The growls that use filters take 7 to 8 %.
  * The panel's picture gets these tables' cycles from the engine, as they are too much to work out twice.
  * Lanes and links on Table are converted with version 21.
  * Tables of analog synths have a document of their own: analog-tables.md. Two of them, Ladder sweep and Driven ladder, follow Vowels in the
    Table choice.
* **(MB7) Frequency Shifter,** `dawg.frequencyShifter` (`engine/src/FrequencyShifter.cpp`), in voice graphs and on tracks. *Built 2026-12-29:*
  * **It adds the same number of hertz to every overtone,** where a pitch shifter multiplies them. Far from zero the overtones are no longer
    multiples of one note, which sounds metallic. An overtone that goes below zero comes back up.
  * **Shift** goes from -2000 to 2000 Hz, and **Fine** adds up to 10 Hz either way, for slow movement. **Spread** is up on the left and down on
    the right, 0 to 2000 Hz: with Shift at 0 it is an opposite shift, a hertz or two of it makes a sound wide. Back at 0, the sides meet
    again within a fraction of a second.
  * **Half mixed, it is a phaser that only climbs.** Its all-passes delay each frequency by a different amount, so the dry sound and the shifted
    one cancel at a few notches, and a shift of a hertz moves them all the way up once a second, or down with a negative one. **Feedback**
    makes them sharper; with a larger Shift it adds the shift again and again, a rising spiral.
  * **How:** two chains of six all-passes, a quarter of a cycle apart from 20 Hz up, and a turning vector. What is left in the wrong direction is
    more than 60 dB down at sample rates from 44.1 to 96 kHz. There is no latency, but low notes come up to some tens of milliseconds late.
  * **The feedback leaves out the lowest and highest sounds** and holds the rest below four times full scale. Without that, a Shift of 100 Hz with
    all the Feedback rang for ever: at both ends of the spectrum the all-passes aren't a quarter of a cycle apart, and the shift adds level.
  * **Cost:** two thirds of an OTT.
  * The panel shows a note's overtones and where each goes, on a linear axis. Shift is a point on the overtone at the middle, which follows the
    pointer along that axis, and Fine a point along the foot. Spread is a column that opens from its middle, as a Width is, and Feedback and Mix
    are faders. Six presets.
* **(MB8) A synced LFO's Cycle** can be modulated, in whole steps, without the LFO losing its place in the bar. *Built 2026-12-29:*
  * **The LFO has modulation slots,** as the ADSR has; it had none before. So its Rate, Phase, Sustain, Delay and Fade can be modulated too.
    Cycle, Rate and Phase are followed at every sample.
  * **Cycle is a choice whose values are in order,** from 1/64T to 4/1 (`ParamInfo::ordered`), and only such a choice can be modulated. Three
    steps double or halve a length, whatever the length: from 1/4, −3 is 1/8 and −6 is 1/16. The steps between are triplets and dotted
    notes. A depth is shown in steps.
  * **A new length takes the place it would have had if it had run all along:** since the note began with Retrigger on, or since the start
    of the timeline without. So its cycles begin on the beat, and the same place in the song always sounds the same.
  * **No click:** between two beats, that place is usually at another height of the shape. The difference fades out over 5 ms. On a beat both
    lengths begin a cycle, and nothing is faded, so a sharp start stays sharp.
  * **In Envelope mode** the shape plays on from where it is, faster or slower.
  * **In the panel Cycle is a knob,** no longer a menu, so it takes a source, shows its swing and sets a depth as other knobs do. A length can
    be typed, such as "1/8T".
  * To keep a smooth source such as velocity on straight notes, put a Quantise between: three steps at a depth of −9 go from 1/2 through 1/4 and
    1/8 to 1/16.

## 5. Tests

`tests/OttTests.cpp`: levels 40 dB apart come out within 12 dB in every band; the bands don't wait for each other; Upward, Downward, Depth,
the band levels, Input and Output do what they say, to a twentieth of a decibel for the plain gains; silence stays silent and a fading tone
never grows; Time; both channels alike; the same at any block size and while modulated; both ends of every parameter; nothing allocated. In
the compiler's tests: mono after a mono source sounds as in stereo. `ui/src/dock/ottView.test.ts` tests where things are in the picture.

`tests/VoiceFilterTests.cpp`: the notches lie where they should, for the panel's curve too, and narrow with Resonance; the Disperser leaves every
level alone and delays its frequency by what the formula says; both stay bounded while the cutoff is thrown from end to end, and are the same
at any block size. The combs peak and dip where and by how much they should, for the panel's curve too; they leave the signal alone at 0 %, are
as loud at any Resonance, sweep without steps, and start empty after a reset. The Peak is as high as
Resonance says. The Band-reject's edges are where Width puts them, as high as Resonance says and as steep as Slope says, and a swept or thrown
Width makes no spikes. All this holds for the panel's curves too. `tests/ProjectFileTests.cpp`: files of versions 19 to 21 keep their
modes and tables. `tests/WavetableTests.cpp`: the two tables have their formants where they should, are as loud in every frame, and
neighbours don't cancel. `tests/FrequencyShifterTests.cpp`: a tone moves by exactly the Shift and in no other direction, through
zero too; the sides part and meet again; the notches roll; the feedback always dies away.

`tests/ModulationTests.cpp`, `[lfosteps]`: an LFO whose Cycle changes, on a beat or between two, is the one that had run at the new length from
the start; it neither jumps nor leaves its range, wherever the blocks begin; Envelope mode plays on; a slot moves Cycle and Rate in a graph, and
is refused on an unordered choice.

## 6. Decisions

| | |
|---|---|
| MB1 | OTT is one node, in voice graphs and on tracks |
| MB2 | Three bands, each turned down when loud and up when quiet, with the well-known preset's values |
| MB3 | The lift ends below -80 dB |
| MB4 | Gains every 16 samples; no latency |
| MB5 | Notches and Disperser are types of the Filter, with a Count in place of the Slope |
| MB6 | Growl and Vowels tables, our own, worked out on first use |
| MB7 | A Frequency Shifter node with Shift, Fine, Spread, Feedback and Mix |
| MB8 | A synced LFO's Cycle can be modulated in whole steps, and stays on the beat |
| MB9 | Comb + and Comb - are types of the Filter, for sweeps; the Comb node stays, for tuned use |
| MB10 | Peak and Band-reject are types of the Filter; the Band-reject has a peak at both edges, raised by Resonance, and a Width of its own |

## 7. Sources

* Virtual Riot: [20 PhasePlant patches in 40 minutes](https://www.youtube.com/watch?v=9tG67QpFmCs) and
  [Bass Design SECRETS](https://www.youtube.com/watch?v=TBWTJZgiLQQ).
* Au5: [HyperGrowl](https://www.youtube.com/watch?v=Stvc9zR3-KA), [6 Ways to Color Bass](https://www.youtube.com/watch?v=nwE6dx3gbrA) and
  [OG Razor Formant Bass in Vital](https://www.youtube.com/watch?v=X2XD4IP_zbU).
* Polarity: [Ultracomb in Bitwig](https://polarity.me/posts/polarity-music/2024-06-25-ultracomb-in-bitwig/), on the disperser and the shifter.
* EDMProd: [OTT](https://www.edmprod.com/ott-plugin/), for the crossovers, ratios and gains of section 2.
