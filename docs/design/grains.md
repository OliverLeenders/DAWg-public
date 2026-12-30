# Design: Grains

Status: **built** (2026-12-29), with three sounds made to judge it by. The owner heard them and kept all three. It has not been tried in
the running app. This is SR1 of [synthesis-review.md](synthesis-review.md). Decisions are numbered GR1 to GR10.

## 1. Goal

A recording played as a cloud of short pieces, so that its time and its pitch come apart. A sound can stand still, creep, run
backwards or scatter, while every key plays its own note. Three things show whether it works: a choir frozen on one breath, a cloud that
an LFO drags through a recording, and a pluck that breaks into pieces.

## 2. The node

**(GR1) Grains, `dawg.grains`, is a source like the Oscillator,** with no inputs but the eight for modulation, and a stereo output. It
works in voice graphs, where each voice has a cloud of its own, and in a track's graph. A grain is born, reads the recording from one place
at the note's pitch under a window, and dies. The controls say where, how fast, how long, how many and how scattered.

**(GR2) It always has something to play.** Three sounds are built in: a **Choir** that goes from "oo" through "ah" to "ee", **Strings**
that go from dark to bright, and struck **Glass**. Each is ten seconds of C4 in stereo, worked out on first use by a worker thread in
some tenths of a second, never stored or shipped as a recording, so stock sounds can use them (SL12). A file from the project's pool
replaces them, as with the Oscillator's Table. Until a recording is ready the node is silent; an export waits for it.

**(GR3) A recording is kept once, in memory, for all voices that play it,** with up to five more copies at half the rate each, low-passed.
A grain picks its copy when it is born by how fast it reads, so a note several octaves up doesn't fold back. Of a file, only the first
minute is used; that is about 46 MB at 48 kHz with its copies. The Oscillator's thread for building tables became `SnapshotBuilder`, which both
nodes share.

| Section | Controls |
|---|---|
| Place | **Position** in the recording; **Speed**, -200 to 200 %, at which it moves by itself (0 % stands still); **Free**: a note goes on where the last one left off |
| Grain | **Size**, 5 ms to 1 s; **Density**, how many sound at once, 0.25 to 32; **Shape** of the window: Smooth, Flat, Pluck, Swell |
| Pitch | **Pitch** in semitones from C4, which Note Expression drives; **Root**, the key at which the recording plays as it is; **Fine** |
| Scatter | **Spray**, how far from the Position a grain may start; **Jitter** of the time between grains; **Spread** across the stereo field; **Reverse**, the share that plays backwards |
| Scatter pitch | **Pitch spray**, up to two octaves either way; **Pitch steps**: Free, Semitones, Fifths (and octaves), Octaves |
| Output | **Level**; **Seed** and **New per play**, as elsewhere (A3) |

**(GR4) Density counts the grains that sound at once,** not the grains that start each second. Size can then be turned without the cloud
thinning out. The panel shows the grains per second.

**(GR5) Speed doesn't follow the pitch, and the Position goes round.** What Speed moves comes in at the other end past one. The Spray
turns back at the ends instead, so a cloud at the end of the choir doesn't hear its beginning. At a Position of 100 % the last grain of the
recording plays.

**(GR6) As loud however dense.** A grain's level is set when it is born. Grains from different places add up as noise does, so their level
falls with the square root of how many there are. Grains that read the same place add up in full, so theirs falls with the number itself.
Between the two it goes by how far apart they read. From a density of 2 to one of 32 the level stays within 3 dB.

**(GR7) The first grain starts with the note,** exactly, and a new one between samples where its time falls there. A grain's place, length
and direction are fixed at its birth, but its pitch follows bends and vibrato, looked at every 32 samples. Every grain takes the same number
of random values whatever the settings, so turning one control leaves the rest of the cloud as it is. A note's cloud is the same on every
play.

**(GR8) A dropped file is tuned by itself.** If the recording has a clear pitch, Root and Fine are set to it, in the same undo step. Without
one they stay as they are.

**(GR9) The panel shows the recording,** the Position as a line and the Spray as a band around it. A drag across moves the Position. The
row above it, with the built-in sounds, the file's name and its buttons, is the Oscillator's, now shared (`NodeFileSource.tsx`).

## 3. Cost

**(GR10) At most 64 grains a voice,** and past that none are born. Measured on the development machine while it was busy with other
programs, so these are upper bounds:

| One voice | Share of a core |
|---|---|
| 6 grains at once (the default) | 0.28 % |
| the same, with the pitch modulated | 0.32 % |
| 16 grains at once | 0.87 % |
| 32 grains at once | 1.5 % |

The first is about a third of a Ladder filter measured in the same run. The three sounds, with a filter and a reverb, take 8 to 11 % of
a core with 16 voices. Reading four frames at once with the loop reverb's `Float4` nearly halved the time.

## 4. Sounds

| Sound | Made with | The mod wheel |
|---|---|---|
| Frozen Choir (Pads) | Choir at "ah", Speed 0, 7 grains of 260 ms, a little scatter in place and pitch | moves on to "ee" |
| String Cloud (Pads) | Strings over three octaves, the Position swept by an LFO of 7 s | more grains |
| Shattered Glass (Plucks) | Glass, few short grains from all over, on fifths, a quarter of them backwards | turns more of them round |

They are in the library (sound-library.md, section 6).

## 5. Left out

* **Grains of live sound** (a granular effect or a freeze). It needs a recorder in the node instead of a file; the scheduler here would do.
* **Reading long files from disk** as they play. A minute has been enough for the instruments this is for.
* **Grains lined up with the recording's own cycles,** which would take the warble out of slowed-down single notes. Stretch does that for
  clips.
