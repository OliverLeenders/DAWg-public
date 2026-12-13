import { describe, expect, it } from 'vitest';
import { combFrequency, combResponse, formantResponse, formantsAt, semitonesOf } from './voiceFilters';

const comb = { mode: 1, pitch: 0, fine: 0, amount: 80, damping: 0, mix: 100 };

describe('the Comb picture', () => {
  it('tunes to semitones from C4', () => {
    expect(combFrequency(0, 0)).toBeCloseTo(261.63, 1);
    expect(combFrequency(12, 0)).toBeCloseTo(523.25, 1);
    expect(semitonesOf(combFrequency(7, 30))).toBeCloseTo(7.3);
  });

  it('peaks at the pitch and its harmonics when feeding back', () => {
    const f0 = combFrequency(0, 0);
    const [peak, between, harmonic] = combResponse(comb, [f0, 1.5 * f0, 2 * f0]);
    expect(peak).toBeCloseTo(0, 0);
    expect(harmonic).toBeCloseTo(0, 0);
    expect(between).toBeLessThan(-15);
  });

  it('notches halfway between when feeding forward, and is flat dry', () => {
    const f0 = combFrequency(0, 0);
    const [notch, peak] = combResponse({ ...comb, mode: 0, amount: 100 }, [1.5 * f0, f0]);
    expect(notch).toBeLessThan(-40);
    expect(peak).toBeCloseTo(0, 1);
    expect(combResponse({ ...comb, mix: 0 }, [f0, 1.5 * f0]).every((db) => Math.abs(db) < 1e-6)).toBe(true);
  });
});

describe('the Formant picture', () => {
  it('morphs the formants between the vowels and shifts them', () => {
    expect(formantsAt(0, 0)[0].frequency).toBeCloseTo(600);
    expect(formantsAt(100, 0)[1].frequency).toBeCloseTo(600);
    expect(formantsAt(0, 12)[0].frequency).toBeCloseTo(1200);
    const between = formantsAt(12.5, 0)[0].frequency;
    expect(between).toBeCloseTo(Math.sqrt(600 * 400));
  });

  it('is loudest at the first formant', () => {
    const [first, dip] = formantResponse({ vowel: 0, shift: 0, mix: 100 }, [600, 800]);
    expect(first).toBeGreaterThan(15);
    expect(dip).toBeLessThan(first - 6);
  });
});
