import { describe, expect, it } from 'vitest';
import { TICKS_PER_BEAT, type CurvePoint } from '../bridge/protocol';
import { quarterLines, snapCurvePoint, type CurvePlot } from './curveSnap';

const T = TICKS_PER_BEAT;

describe('curve editor snapping', () => {
  // An LFO's plot: values -1..1 over a box 200 px wide and 100 px high, so 6 px is 0.03 of the cycle across and 0.12
  // in value. The neutral line is zero, a row; there is no diagonal.
  const plot: CurvePlot = { low: -1, high: 1, maxTime: T, width: 200, height: 100 };
  const lines = quarterLines(plot);
  const others: CurvePoint[] = [[0, 0, 0, 0], [T * 0.6, 0.3, 0, 0], [T, 0, 0, 0]];
  const at = (u: number, v: number) => snapCurvePoint(u * T, v, plot, lines, others);

  it('has quarters of both axes as its grid', () => {
    expect(lines.columns).toEqual([0, T / 4, T / 2, (T * 3) / 4, T]);
    expect(lines.rows).toEqual([-1, -0.5, 0, 0.5, 1]);
    expect(lines.diagonal).toBe(false);
  });

  it('leaves a point away from every line where it is', () => {
    expect(at(0.1, 0.8)).toEqual({ time: Math.round(0.1 * T), value: 0.8 });
  });

  it('takes the neutral line, a grid crossing or another point height', () => {
    expect(at(0.1, 0.05)).toMatchObject({ value: 0, row: 0 });
    expect(at(0.26, 0.45)).toMatchObject({ time: T / 4, value: 0.5, column: T / 4, row: 0.5, diagonal: false });
    expect(at(0.4, 0.35)).toMatchObject({ value: 0.3, row: 0.3 });
  });

  it('measures the reach in pixels on each axis', () => {
    // 0.04 of the cycle is 8 px across: out of reach; 0.1 in value is 5 px: in reach.
    expect(at(0.29, 0.8).column).toBeUndefined();
    expect(at(0.1, 0.6)).toMatchObject({ value: 0.5, row: 0.5 });
  });

  it('snaps along the diagonal only where the plot has one (a remapping)', () => {
    // Near the line from (0, -1) to (T, 1), away from the grid and any point.
    expect(snapCurvePoint(0.6 * T, 0.22, plot, lines, [])).toEqual({ time: Math.round(0.6 * T), value: 0.22 });
    const remap = snapCurvePoint(0.6 * T, 0.22, plot, quarterLines(plot, true), []);
    expect(remap.diagonal).toBe(true);
    expect(remap.value).toBeCloseTo(-1 + (2 * remap.time) / T, 9);
  });
});
