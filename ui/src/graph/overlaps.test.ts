import { describe, expect, it } from 'vitest';
import { clearOverlaps } from './overlaps';

const box = (x: number, y: number, width = 140, height = 100) => ({ x, y, width, height });

describe('clearOverlaps', () => {
  it('leaves nodes that are clear of each other', () => {
    expect(clearOverlaps(new Map([[1, box(0, 0)], [2, box(0, 120)], [3, box(200, 0)]])).size).toBe(0);
  });

  it('pushes a covered node below the one above it, by grid steps past a gap', () => {
    const moves = clearOverlaps(new Map([[1, box(0, 0, 140, 170)], [2, box(100, 140)]]));
    expect(moves).toEqual(new Map([[2, { x: 100, y: 200 }]]));
  });

  it('pushes on down through the nodes below, and leaves the ones beside alone', () => {
    const moves = clearOverlaps(
      new Map([
        [1, box(0, 0, 140, 160)],
        [2, box(0, 120)],
        [3, box(0, 240)],
        [4, box(300, 120)],
      ]),
    );
    expect(moves).toEqual(new Map([[2, { x: 0, y: 180 }], [3, { x: 0, y: 300 }]]));
  });
});
