import { describe, expect, it } from 'vitest';
import { NODE_TYPES } from '../bridge/protocol';
import {
  cycleShare,
  DEPTH_SHARE,
  effectResponseDb,
  hzToShare,
  lfoValue,
  MIN_DELAY_MS,
  phaserFrequency,
  rateToShare,
  REFERENCE_MS,
  SAMPLE_RATE,
  shareToHz,
  shareToRate,
  sweepSpan,
  tapDelayMs,
  tapOffsets,
} from './modulationEffects';

// The same cases as tests/ModulationEffectsTests.cpp where the formulas meet.
describe('the modulation effects panels', () => {
  it('shapes the LFO as the engine does', () => {
    expect(lfoValue(0, 0.25)).toBeCloseTo(1, 12);
    expect(lfoValue(1, 0)).toBeCloseTo(0, 12);
    expect(lfoValue(1, 0.25)).toBeCloseTo(1, 12);
    expect(lfoValue(1, 0.75)).toBeCloseTo(-1, 12);
    expect(lfoValue(1, 0.125)).toBeCloseTo(0.5, 12);
  });

  it('sweeps the delay around Delay, or through zero around the reference', () => {
    expect(tapDelayMs(15, 15, 1)).toBeCloseTo(17.25, 9);
    expect(tapDelayMs(2, 100, -1)).toBeCloseTo(MIN_DELAY_MS, 9);
    expect(tapDelayMs(10, 100, 1, true)).toBeCloseTo(2 * REFERENCE_MS - MIN_DELAY_MS, 9);
    expect(tapDelayMs(2, 50, -1, true)).toBeCloseTo(REFERENCE_MS - 1, 9);
  });

  it('sweeps the phaser in octaves, clamped', () => {
    expect(phaserFrequency(700, 25, 1)).toBeCloseTo(1400, 6);
    expect(phaserFrequency(700, 100, 1)).toBeCloseTo(11200, 6);
    expect(phaserFrequency(4000, 100, 1)).toBeCloseTo(0.45 * 48000, 6);
    expect(phaserFrequency(50, 100, -1)).toBe(20);
  });

  it('offsets the right channel by Spread, over the voices for the Chorus', () => {
    expect(tapOffsets(NODE_TYPES.flanger, { spread: 90 }, 1)).toEqual([0.25]);
    expect(tapOffsets(NODE_TYPES.chorus, { spread: 180, voices: 2 }, 0)).toEqual([0, 0.5]);
    expect(tapOffsets(NODE_TYPES.chorus, { spread: 180, voices: 2 }, 1)).toEqual([0.25, 0.75]);
  });

  it('draws a fast cycle narrower than a slow one, in the picture', () => {
    expect(cycleShare(0.01)).toBeCloseTo(0.97);
    expect(cycleShare(10)).toBeLessThan(cycleShare(1));
    expect(cycleShare(1000)).toBeCloseTo(0.15);
    expect(shareToRate(rateToShare(0.8))).toBeCloseTo(0.8);
  });

  it('leaves room over the sweep', () => {
    expect(sweepSpan(17.25)).toBeCloseTo(25);
    expect(sweepSpan(3.4)).toBeCloseTo(5);
    for (const top of [0.1, 0.9, 7, 80]) expect(sweepSpan(top)).toBeGreaterThanOrEqual(top * 1.249);
  });

  it('puts the phaser on the axis of a spectrum', () => {
    expect(hzToShare(20)).toBe(0);
    expect(hzToShare(21600)).toBe(1);
    expect(shareToHz(hzToShare(700))).toBeCloseTo(700);
    expect(hzToShare(phaserFrequency(700, 100, 1)) - hzToShare(700)).toBeCloseTo(DEPTH_SHARE);
  });

  it('knows what the flanger does to a frequency', () => {
    const flanger = (params: Record<string, number>, ms: number, hz: number) => effectResponseDb(NODE_TYPES.flanger, params, ms, hz);
    // Half dry and half 2 ms late: nothing at 250 Hz, all of it at 500 Hz.
    expect(flanger({ mix: 50, feedback: 0 }, 2, 250)).toBeLessThan(-60);
    expect(flanger({ mix: 50, feedback: 0 }, 2, 500)).toBeCloseTo(0);
    expect(flanger({ mix: 100, feedback: 50 }, 2, 500)).toBeCloseTo(6.02, 1);
    expect(flanger({ mix: 0, feedback: 50 }, 2, 250)).toBeCloseTo(0);
    // Negative feedback has its peaks where positive has its notches, as high.
    expect(flanger({ mix: 50, feedback: -62 }, 2, 250)).toBeCloseTo(flanger({ mix: 50, feedback: 62 }, 2, 500));
    expect(flanger({ mix: 50, feedback: -62 }, 2, 500)).toBeCloseTo(flanger({ mix: 50, feedback: 62 }, 2, 250));
    // At the reference, through zero, the two are the same sound.
    expect(flanger({ mix: 50, feedback: 0, throughZero: 1 }, REFERENCE_MS, 1234)).toBeCloseTo(0);
  });

  it("finds the phaser's notches where the stages turn it by half a cycle", () => {
    // Four stages turn by 180 degrees in all where each turns by 45 (tests/ModulationEffectsTests.cpp).
    const at = (degrees: number) => (SAMPLE_RATE / Math.PI) * Math.atan(Math.tan((degrees * Math.PI) / 360) * Math.tan((Math.PI * 700) / SAMPLE_RATE));
    const phaser = { stages: 1, feedback: 0, mix: 50 };
    expect(effectResponseDb(NODE_TYPES.phaser, phaser, 700, at(45))).toBeLessThan(-60);
    expect(effectResponseDb(NODE_TYPES.phaser, phaser, 700, at(135))).toBeLessThan(-60);
    expect(effectResponseDb(NODE_TYPES.phaser, phaser, 700, 700)).toBeCloseTo(0);
  });
});
