import { describe, expect, it } from 'vitest';
import { expanderGainChangeDb, gateCloseDb, gateFloorDb, keyFilterDb, ratioToShare, shareToRatio } from './dynamicsCurves';

// The same cases as the engine's (tests/GateExpanderTests.cpp, "the expander's ratio and range").

describe('expanderGainChangeDb', () => {
  it('is 0 above the threshold and (ratio - 1) dB per dB below it', () => {
    expect(expanderGainChangeDb(-30, -40, 2, -80)).toBe(0);
    expect(expanderGainChangeDb(-50, -40, 2, -80)).toBeCloseTo(-10, 5);
    expect(expanderGainChangeDb(-60, -40, 3, -80)).toBeCloseTo(-40, 5);
    expect(expanderGainChangeDb(-60, -40, 1, -80)).toBe(0);
  });

  it('stops at the range', () => {
    expect(expanderGainChangeDb(-60, -40, 4, -30)).toBeCloseTo(-30, 5);
  });

  it('has a soft knee', () => {
    expect(expanderGainChangeDb(-40, -40, 2, -80)).toBeCloseTo(-0.75, 5);
    expect(expanderGainChangeDb(-37, -40, 2, -80)).toBeCloseTo(0, 5);
    expect(expanderGainChangeDb(-43, -40, 2, -80)).toBeCloseTo(-3, 5);
  });
});

describe('the gate', () => {
  it('closes below threshold - hysteresis, to the range or to silence', () => {
    expect(gateCloseDb(-40, 6)).toBe(-46);
    expect(gateCloseDb(-40, -3)).toBe(-40);
    expect(gateFloorDb(-20)).toBe(-20);
    expect(gateFloorDb(-80)).toBe(-Infinity);
  });
});

describe('the compressor\'s ratio on its curve', () => {
  it('goes evenly with the output, and back', () => {
    expect(ratioToShare(1, 20)).toBe(0);
    expect(ratioToShare(20, 20)).toBeCloseTo(1);
    // 2:1 takes half of what is above the threshold away, 4:1 three quarters.
    expect(ratioToShare(4, 20) / ratioToShare(2, 20)).toBeCloseTo(1.5);
    for (const ratio of [1, 1.5, 4, 20]) expect(shareToRatio(ratioToShare(ratio, 20), 20)).toBeCloseTo(ratio);
  });
});

describe('keyFilterDb', () => {
  it('is 3 dB down at a filter\'s frequency, falls 12 dB an octave and is flat with both off', () => {
    expect(keyFilterDb(100, 100, null)).toBeCloseTo(-3.01, 1);
    expect(keyFilterDb(1000, null, 1000)).toBeCloseTo(-3.01, 1);
    expect(keyFilterDb(10, 100, null) - keyFilterDb(5, 100, null)).toBeCloseTo(12.04, 1);
    expect(keyFilterDb(50, null, null)).toBeCloseTo(0);
  });
});
