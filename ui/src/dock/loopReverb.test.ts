import { describe, expect, it } from 'vitest';
import {
  percentAt,
  percentAtTime,
  reflectionHeight,
  reflectionsCentre,
  shareToTime,
  tableAt,
  tailEchoes,
  tailHeight,
  timeAt,
  timeName,
  timeToShare,
  toneDown,
} from './loopReverb';

describe("the Loop Reverb's time line", () => {
  it('goes from the dry sound to past the longest tail', () => {
    expect(timeToShare(0)).toBe(0);
    expect(timeToShare(26)).toBeCloseTo(1);
    // The longest: the largest Size, all the Feedback and the latest pre-delay.
    expect(timeToShare(22.5)).toBeLessThan(1);
  });

  it('goes both ways', () => {
    for (const t of [0, 0.004, 0.01, 0.25, 1.6, 20]) expect(shareToTime(timeToShare(t))).toBeCloseTo(t, 6);
  });

  it('names times', () => {
    expect([0.01, 0.2, 1, 1.63, 15.9].map(timeName)).toEqual(['10 ms', '200 ms', '1.0 s', '1.6 s', '16 s']);
  });
});

describe("the engine's tables", () => {
  const rising = Array.from({ length: 11 }, (_, i) => 0.25 * Math.pow(64, i / 10));
  const falling = Array.from({ length: 11 }, (_, i) => -4 * i);

  it('are read between their steps', () => {
    expect(tableAt(falling, 45)).toBeCloseTo(-18);
    expect(tableAt(falling, 100)).toBe(-40);
    expect(tableAt(falling, 130)).toBe(-40);
    expect(timeAt(rising, 0)).toBeCloseTo(0.25);
    expect(timeAt(rising, 45)).toBeCloseTo(0.25 * Math.pow(64, 0.45));
  });

  it('give back the percentage of a value, whichever way they go', () => {
    for (const percent of [0, 7, 45, 50, 99, 100]) {
      expect(percentAt(falling, tableAt(falling, percent))).toBeCloseTo(percent);
      expect(percentAtTime(rising, timeAt(rising, percent))).toBeCloseTo(percent);
    }
    expect(percentAt(falling, 3)).toBe(0);
    expect(percentAt(falling, -60)).toBe(100);
    expect(percentAtTime(rising, 0)).toBe(0);
    expect(percentAtTime(rising, 99)).toBe(100);
  });
});

describe("the Loop Reverb's picture", () => {
  it('has a tail that builds up over the early reflections and ends where it is 60 dB down', () => {
    expect(tailHeight(0, 0.026, 1.6)).toBe(0);
    expect(tailHeight(0.026, 0.026, 1.6)).toBeGreaterThan(tailHeight(0.01, 0.026, 1.6));
    expect(tailHeight(0.8, 0.026, 1.6)).toBeCloseTo(0.37);
    expect(tailHeight(1.6, 0.026, 1.6)).toBe(0);
  });

  it('has the loudest reflections highest, and none out of sight', () => {
    expect(reflectionHeight(0)).toBe(1);
    expect(reflectionHeight(-17)).toBeCloseTo(0.5);
    expect(reflectionHeight(-60)).toBe(0.1);
  });

  it('puts Early Timing where the reflections are strongest', () => {
    expect(reflectionsCentre([{ ms: [10, 30], db: [0, 0] }, { ms: [], db: [] }])).toBeCloseTo(0.02);
    expect(reflectionsCentre([{ ms: [10, 30], db: [0, -30] }])).toBeCloseTo(0.01, 3);
    expect(reflectionsCentre([])).toBe(0);
  });

  it('has the same echoes for the same pattern, until the tail ends', () => {
    const echoes = tailEchoes(0.046, 1.6, 7);
    expect(echoes).toEqual(tailEchoes(0.046, 1.6, 7));
    expect(echoes).not.toEqual(tailEchoes(0.046, 1.6, 8));
    expect(echoes.at(-1)!.t).toBeLessThan(1.6);
    expect(echoes.length).toBeGreaterThan(30);
    expect(echoes.length).toBeLessThan(80);
  });

  it('keeps the tone in its picture', () => {
    expect([0, 6, -26, -80].map(toneDown)).toEqual([0, 0, 0.5, 1]);
  });
});
