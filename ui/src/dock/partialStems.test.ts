import { describe, expect, it } from 'vitest';
import { freqToX } from './panelDraw';
import { partialStems } from './partialStems';

describe('partialStems', () => {
  it('draws each partial at its frequency, as tall as it is loud, and what is left after a second', () => {
    const [low, high] = partialStems({ x: [100, 1000], y: [-6, -30], decays: [2.5, 1] });
    expect(low.x).toBeCloseTo(freqToX(100, 100));
    expect(low.struck).toBeCloseTo(95);
    expect(low.later).toBeCloseTo(47.5); // 24 dB down
    expect(high.struck).toBeCloseTo(47.5);
    expect(high.later).toBe(0); // 60 dB down
  });

  it('leaves out what is too quiet or lies beyond the picture, and copes with none', () => {
    expect(partialStems({ x: [5, 200, 400], y: [0, 0, -90], decays: [1, 1, 1] })).toHaveLength(1);
    expect(partialStems({ x: [], y: [], decays: [] })).toEqual([]);
  });
});
