import { describe, expect, it } from 'vitest';
import { curveAt, MIN_DOT_LEVEL, shaperDot, wrapPhase } from './panelDraw';

describe('the level dot on a transfer curve', () => {
  const curve = { x: [-1, 0, 0.5, 1], y: [-0.8, 0, 0.4, 0.6] };

  it('reads a sampled curve between its samples, holding its ends', () => {
    expect(curveAt(curve, 0.25)).toBeCloseTo(0.2);
    expect(curveAt(curve, 0.75)).toBeCloseTo(0.5);
    expect(curveAt(curve, -2)).toBe(-0.8);
    expect(curveAt(curve, 2)).toBe(0.6);
  });

  it('puts the input level on the curve, clamped to the plot', () => {
    expect(shaperDot(curve, 0.5)).toEqual({ x: 0.5, y: 0.4 });
    expect(shaperDot(curve, 3)).toEqual({ x: 1, y: 0.6 });
  });

  it('hides when the input is too quiet or there is no curve yet', () => {
    expect(shaperDot(curve, MIN_DOT_LEVEL / 2)).toBeNull();
    expect(shaperDot(curve, undefined)).toBeNull();
    expect(shaperDot(null, 0.5)).toBeNull();
  });
});

describe('the phase line', () => {
  it('stays in one piece up to and including 180 degrees', () => {
    expect(wrapPhase([20, 200, 2000], [0, -90, -180])).toEqual([{ x: [20, 200, 2000], y: [0, -90, -180] }]);
    expect(wrapPhase([20, 200, 2000], [180, 90, 0])).toEqual([{ x: [20, 200, 2000], y: [180, 90, 0] }]);
    expect(wrapPhase([], [])).toEqual([]);
  });

  it('leaves at one edge and comes back at the other at the same frequency', () => {
    const pieces = wrapPhase([100, 1000, 10000], [0, -90, -270]);
    expect(pieces.map((p) => p.y)).toEqual([[0, -90, -180], [180, 90]]);
    // Halfway in octaves from 1000 to 10000 Hz.
    expect(pieces[0].x[2]).toBeCloseTo(3162.28, 1);
    expect(pieces[1].x[0]).toBe(pieces[0].x[2]);
  });

  it('wraps a 48 dB/oct pass filter twice, from whichever turn it starts on', () => {
    const xs = Array.from({ length: 73 }, (_, i) => 20 * Math.pow(1000, i / 72));
    for (const phase of [xs.map((_, i) => -10 * i), xs.map((_, i) => 720 - 10 * i)]) {
      const pieces = wrapPhase(xs, phase);
      expect(pieces).toHaveLength(3);
      expect(Math.max(...pieces.flatMap((p) => p.y.map(Math.abs)))).toBeLessThanOrEqual(180);
    }
  });

  it('wraps more than once between two points', () => {
    expect(wrapPhase([100, 1000], [0, 720]).map((p) => p.y)).toEqual([[0, 180], [-180, 180], [-180, 0]]);
  });
});
