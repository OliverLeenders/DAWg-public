// The Frequency Shifter's picture (docs/design/modern-bass.md, MB7): the overtones of a note, and where the shift puts each of
// them. The axis is linear, so a shift moves all of them by the same distance.

/** The note in the picture, and the frequency at its right edge, in Hz. */
export const NOTE_HZ = 220;
export const TOP_HZ = 3000;

const OVERTONES = 13;

/** An overtone: where it stands across the picture and how tall it is, both 0 to 100. */
export interface Overtone {
  x: number;
  height: number;
}

/** The note's overtones moved by `shift` Hz. One that would go below zero comes back up, as it does in the sound; those beyond
    the right edge are left out. */
export function overtones(shift: number): Overtone[] {
  return Array.from({ length: OVERTONES }, (_, i) => ({ x: (Math.abs((i + 1) * NOTE_HZ + shift) / TOP_HZ) * 100, height: 92 - 5 * i })).filter(
    ({ x }) => x <= 100,
  );
}

/** The overtone that Shift is taken hold of by, which starts at the middle of the picture: where a shift puts it, as shares of the
    picture from the left and from the top. It isn't folded back at 0 Hz, so it always goes the way it is dragged. */
const HELD = 7;
export const heldAt = (shift: number) => (HELD * NOTE_HZ + shift) / TOP_HZ;
export const HELD_TOP = 1 - overtones(0)[HELD - 1].height / 100;
