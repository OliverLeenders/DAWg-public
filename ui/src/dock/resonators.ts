import type { ResonatorSlopes } from '../bridge/protocol';
import { noteOf } from '../graph/params';
import { combFrequency } from './voiceFilters';

// What the Resonators panel (ResonatorsPanel.tsx) draws and drags over. The partials and the slopes of the lines through them are the
// engine's (resonatorPartials() and resonatorSlopes() in engine/src/Resonators.cpp); here they are only placed in the pictures.

/** Level: 0 dB this far from the picture's top, in pixels, and this many dB from there to the axis. */
export const LEVEL_TOP = 8;
export const LEVEL_RANGE = 48;

/** The axis with the frequencies, between the levels above it and the times below it, in pixels. */
export const AXIS = 16;
/** Room under the axis for a point at the shortest Decay, and under the longest, in pixels. */
const RING_TOP = 6;
const RING_FOOT = 8;
/** The Decay parameter's range, in seconds, over which the times go. */
const SHORTEST = 0.01;
const LONGEST = 60;

/** Octaves above the note where the points for the high partials are: Stretch's, and Tone's and Damping's, which is where Tone stops. */
export const STRETCH_AT = 2;
export const highsAt = (slopes: ResonatorSlopes) => slopes.toneOctaves;

/** The heights of a picture's parts, in pixels: the levels end at `axis`, the times start at `ring` and go on for `ringHeight`. */
export function layout(height: number) {
  const axis = Math.round((height - AXIS) * 0.52);
  const ring = axis + AXIS + RING_TOP;
  return { axis, ring, ringHeight: Math.max(1, height - ring - RING_FOOT) };
}
export type Layout = ReturnType<typeof layout>;

/** How far down a level is. */
export const levelY = ({ axis }: Layout, db: number) => LEVEL_TOP - (db / LEVEL_RANGE) * (axis - LEVEL_TOP);

/** How far down the picture a time is, which is above the axis' foot for one that is shorter than any Decay. */
export const ringY = ({ ring, ringHeight }: Layout, seconds: number) => ring + (Math.log(seconds / SHORTEST) / Math.log(LONGEST / SHORTEST)) * ringHeight;

/** How many pixels longer a partial's line is for each octave more of ringing. */
export const ringPerOctave = ({ ringHeight }: Layout) => ringHeight / Math.log2(LONGEST / SHORTEST);

/** How long something rings that many octaves from the note, in seconds. */
export const ringAt = (slopes: ResonatorSlopes, decayMs: number, damping: number, octaves: number) =>
  (decayMs / 1000) * Math.pow(2, (-slopes.dampingHalves * damping * octaves) / 100);

/** How much louder Tone makes it there, in dB. */
export const toneAt = (slopes: ResonatorSlopes, tone: number, octaves: number) => (slopes.toneDb * tone * Math.min(octaves, slopes.toneOctaves)) / 100;

/** The middle of Tone's line, in dB, about which it turns. Only its slope means something: the partials' own levels differ. */
const TONE_MIDDLE = -20;
export const toneLineAt = (slopes: ResonatorSlopes, tone: number, octaves: number) =>
  TONE_MIDDLE + toneAt(slopes, tone, octaves) - toneAt(slopes, tone, slopes.toneOctaves / 2);

/** How many octaves from the note something ends up that was `octaves` from it without Stretch, and back. */
export const stretched = (slopes: ResonatorSlopes, stretch: number, octaves: number) => octaves * Math.pow(2, (slopes.stretchDoubles * stretch) / 100);
export const stretchFor = (slopes: ResonatorSlopes, octaves: number, was: number) => (100 * Math.log2(Math.max(1e-6, octaves) / was)) / slopes.stretchDoubles;

/** A pitch in semitones from C4 by the name of its key, with how far off it is only where it is: "C4", "F2 −14 ct". */
export const keyOf = (pitch: number, fine: number) => noteOf(combFrequency(pitch, fine)).replace(/ [+−]0 ct$/, '');
