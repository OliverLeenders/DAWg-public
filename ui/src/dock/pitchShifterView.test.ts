import { describe, expect, it } from 'vitest';
import { BLACK_KEYS, place, shiftedNotes, totalShift } from './pitchShifterView';

describe("the Pitch Shifter's picture", () => {
  it('puts the note that comes in at the middle, and two octaves at the edges', () => {
    expect([place(-24), place(0), place(24)]).toEqual([0, 50, 100]);
    expect(BLACK_KEYS).toHaveLength(20);
    expect(BLACK_KEYS).not.toContain(50);
  });

  it('adds up the three knobs, within two octaves', () => {
    expect(totalShift(7, -2, 50)).toBeCloseTo(5.5);
    expect(totalShift(24, 24, 0)).toBe(24);
    expect(totalShift(-20, -20, 0)).toBe(-24);
  });

  it('shows one note without feedback, and a staircase that gets lower with it', () => {
    expect(shiftedNotes(12, 0)).toHaveLength(1);
    const steps = shiftedNotes(5, 50);
    expect(steps.map(({ x }) => x)).toEqual([5, 10, 15, 20].map(place));
    expect(steps[1].height).toBeCloseTo(steps[0].height / 2);
  });

  it('stops where a note without a shift goes round for ever', () => {
    expect(shiftedNotes(0, 90).length).toBeLessThanOrEqual(8);
  });
});
