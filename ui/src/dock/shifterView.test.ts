import { describe, expect, it } from 'vitest';
import { NOTE_HZ, overtones, TOP_HZ } from './shifterView';

describe("the Frequency Shifter's picture", () => {
  const at = (shift: number) => overtones(shift).map(({ x }) => (x / 100) * TOP_HZ);

  it('moves every overtone by the same distance', () => {
    const moved = at(100);
    at(0).slice(0, moved.length).forEach((hz, i) => expect(moved[i] - hz).toBeCloseTo(100));
  });

  it('turns an overtone round at zero, and leaves out those beyond the edge', () => {
    expect(at(-3 * NOTE_HZ - 50)[0]).toBeCloseTo(2 * NOTE_HZ + 50);
    expect(at(2000).length).toBe(4);
  });
});
