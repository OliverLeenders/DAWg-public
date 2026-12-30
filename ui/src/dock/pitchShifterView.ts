// The Pitch Shifter's picture (docs/design/sound-nodes.md, ND19): four octaves of keys, the note that comes in at the middle, and
// where it goes, with what the Feedback sends round again after it.

/** The semitones up or down from the middle that the picture shows, and that the node can shift by. */
export const REACH = 24;

const LOUDEST = 92;
const MOST = 8;
const FAINTEST = 0.05;

/** A note in the picture: where it stands and how tall it is, both 0 to 100. */
export interface Shifted {
  x: number;
  height: number;
}

/** Where a shift by `semitones` stands across the picture. */
export const place = (semitones: number) => ((semitones + REACH) / (2 * REACH)) * 100;

/** The shift all three knobs come to, in semitones. */
export const totalShift = (shift: number, bend: number, fine: number) => Math.min(REACH, Math.max(-REACH, shift + bend + fine / 100));

/** The note shifted by `semitones`, and each time it goes round again, `feedback` percent as loud as the time before. Those
    beyond the edge are left out. */
export function shiftedNotes(semitones: number, feedback: number): Shifted[] {
  const notes: Shifted[] = [];
  for (let i = 1, level = 1; i <= MOST && level >= FAINTEST && Math.abs(i * semitones) <= REACH; i++, level *= feedback / 100) {
    notes.push({ x: place(i * semitones), height: LOUDEST * level });
  }
  return notes;
}

/** The black keys within reach, as places across the picture, for a middle that is a C. */
export const BLACK_KEYS = Array.from({ length: 2 * REACH + 1 }, (_, i) => i - REACH)
  .filter((semitone) => [1, 3, 6, 8, 10].includes((semitone + 2 * REACH) % 12))
  .map(place);
