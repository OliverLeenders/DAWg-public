import { describe, expect, it } from 'vitest';
import { bandEdges, changeBar, dipAt, dipPath, gainToTop, inputLevel, meterFill } from './ottView';

describe("OTT's picture", () => {
  it('puts the bands on a log frequency axis from 20 Hz to 20 kHz', () => {
    const edges = bandEdges(200, 2000);
    expect(edges[0]).toBe(0);
    expect(edges[1]).toBeCloseTo(1 / 3);
    expect(edges[2]).toBeCloseTo(2 / 3);
    expect(edges[3]).toBe(1);
  });

  it('draws what is turned up above the middle and what is turned down below it', () => {
    expect(changeBar(0)).toEqual({ top: 0.5, height: 0 });
    expect(changeBar(18)).toEqual({ top: 0.25, height: 0.25 });
    expect(changeBar(-18)).toEqual({ top: 0.5, height: 0.25 });
    expect(changeBar(-90)).toEqual({ top: 0.5, height: 0.5 });
    expect(gainToTop(36)).toBe(0);
  });

  it('adds the bands up to the level that comes in', () => {
    expect(inputLevel({ low: -14.8, mid: -120, high: -120 })).toBeCloseTo(-20);
    expect(inputLevel({ low: -14.8, mid: -14.8, high: -120 })).toBeCloseTo(-17, 1);
    expect(inputLevel(null)).toBe(-120);
    expect([meterFill(-120), meterFill(-60), meterFill(-15), meterFill(3)]).toEqual([0, 0, 0.75, 1]);
  });

  it('draws a dip that comes back later the longer Time is', () => {
    expect(dipAt(40, 100)).toBe(0);
    expect(dipAt(200, 100)).toBeGreaterThan(0.99);
    const after = [10, 100, 1000].map((time) => dipAt(480, time) / dipAt(200, time));
    expect(after[0]).toBeLessThan(0.001);
    expect(after[1]).toBeCloseTo(Math.exp(-280 / 282));
    expect(after[2]).toBeGreaterThan(0.9);
    // A slow one doesn't get all the way down in the time the note takes.
    expect(dipAt(200, 1000)).toBeLessThan(0.6);
    expect(dipPath(100)).toMatch(/^M 0\.0 14\.0 L /);
  });
});
