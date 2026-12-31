import { describe, expect, it } from 'vitest';
import { GATE_SECONDS, gateCurves, gateLevel, gateLight, lampFor, type GateParams } from './gateView';

const params: GateParams = { mode: 0, strike: 70, open: 0, decay: 600, colour: 0, resonance: 60 };
/** The seconds until a curve is 20 dB down. */
const fall = (levels: number[]) => {
  const start = levels.findIndex((db, i) => i > 0 && db < levels[1] - 20);
  return (start / (levels.length - 1)) * GATE_SECONDS;
};

describe("the Low-pass Gate's picture", () => {
  it('starts and ends shut, and the highs go first', () => {
    const [low, middle, high] = gateCurves(params);
    expect(low[0]).toBeLessThan(-80);
    expect(high[1]).toBeGreaterThan(-6);
    expect(fall(high)).toBeLessThan(fall(middle));
    expect(fall(middle)).toBeLessThan(fall(low));
    expect(high.at(-1)).toBeLessThan(-80);
  });

  it('takes every tone alike in Gate', () => {
    const [low, , high] = gateCurves({ ...params, mode: 2 });
    low.forEach((db, i) => db > -30 && expect(Math.abs(high[i] - db)).toBeLessThan(1));
  });

  it('keeps the light Open leaves on', () => {
    const light = gateLight({ ...params, open: 50 }, 20);
    expect(light[0]).toBeCloseTo(0.0625);
    expect(light.at(-1)).toBeCloseTo(0.0625);
  });

  it('falls for as long as Decay says', () => {
    expect(fall(gateCurves({ ...params, decay: 1200 })[1]) / fall(gateCurves(params)[1])).toBeCloseTo(2, 0);
  });

  it('peaks with Resonance in Low-pass only', () => {
    const peak = (mode: number, resonance: number) =>
      Math.max(...Array.from({ length: 60 }, (_, i) => gateLevel({ ...params, mode, resonance }, 0.0081, 50 * Math.pow(1.1, i))));
    expect(peak(1, 95)).toBeGreaterThan(10);
    expect(peak(0, 95)).toBeCloseTo(peak(0, 0));
  });

  it('says how far Open would have to be for a light', () => {
    const open: GateParams = { mode: 0, strike: 0, open: 40, decay: 600, colour: 0, resonance: 0 };
    expect(lampFor(gateLight(open, 10).at(-1)!)).toBeCloseTo(0.4);
    expect(lampFor(0)).toBe(0);
  });
});
