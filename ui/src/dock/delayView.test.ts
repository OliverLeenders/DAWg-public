import { describe, expect, it } from 'vitest';
import { cutResponse, delayEchoes, levelToShare, nearestNote, noteBeats, shareToLevel, timeSpan, widthShares } from './delayView';

describe('the delay panel', () => {
  it('reads note lengths from their names', () => {
    expect(noteBeats('1/4')).toBe(1);
    expect(noteBeats('1/8.')).toBeCloseTo(0.75);
    expect(noteBeats('1/4T')).toBeCloseTo(2 / 3);
    expect(noteBeats('4/1')).toBe(16);
  });

  it('draws each side repeating at its own time, each echo quieter', () => {
    const echoes = delayEchoes(0.1, 0.25, 0.5, false);
    const left = echoes.filter((e) => e.channel === 0);
    expect(left.slice(0, 3).map((e) => [+e.seconds.toFixed(3), e.level])).toEqual([[0.1, 1], [0.2, 0.5], [0.3, 0.25]]);
    expect(echoes.filter((e) => e.channel === 1)[1].seconds).toBeCloseTo(0.5);
  });

  it('crosses from side to side in ping-pong, starting left', () => {
    const echoes = delayEchoes(0.1, 0.2, 0.5, true);
    expect(echoes.slice(0, 4).map((e) => e.channel)).toEqual([0, 1, 0, 1]);
    expect(echoes[1].seconds).toBeCloseTo(0.3);
    expect(echoes[2].seconds).toBeCloseTo(0.4);
  });

  it('shows one echo without feedback, and ends at full feedback', () => {
    expect(delayEchoes(0.1, 0.1, 0, true)).toHaveLength(1);
    expect(delayEchoes(0.1, 0.1, 1, true).at(-1)!.seconds).toBeLessThanOrEqual(8);
  });

  it('gives each side its own echoes, however many the other has', () => {
    const echoes = delayEchoes(0.001, 4, 1, false, 20);
    expect(echoes.filter((e) => e.channel === 1)).toHaveLength(5);
  });

  it('draws the echoes dying away in a straight line', () => {
    const shares = delayEchoes(0.1, 0.1, 0.5, true).slice(0, 4).map((e) => levelToShare(e.level));
    expect(shares[0]).toBe(1);
    expect(shares[1] - shares[2]).toBeCloseTo(shares[2] - shares[3]);
    expect(shareToLevel(levelToShare(0.3))).toBeCloseTo(0.3);
    expect(levelToShare(0)).toBe(0);
    expect(shareToLevel(0)).toBe(0);
  });

  it('has a time line with room for the second echo and more', () => {
    expect(timeSpan(0.75, 0.5, true)).toBe(2); // a dotted eighth at 120: four beats
    expect(timeSpan(1, 0.5, true)).toBe(2);
    expect(timeSpan(1.1, 0.5, true)).toBe(4);
    expect(timeSpan(0.75, 1, false)).toBe(2);
    expect(timeSpan(1.1, 1, false)).toBe(5);
    expect(timeSpan(0.002, 1, false)).toBeCloseTo(0.005);
    for (const shown of [0.0021, 0.03, 0.4, 7, 16]) expect(timeSpan(shown, 1, false)).toBeGreaterThanOrEqual(shown * 1.999);
  });

  it('snaps to the nearest note', () => {
    const beats = ['1/16', '1/8', '1/8.', '1/4'].map(noteBeats);
    expect(nearestNote(beats, 0)).toBe(0);
    expect(nearestNote(beats, 0.7)).toBe(2);
    expect(nearestNote(beats, 9)).toBe(3);
  });

  it('shares an echo between the sides as Width says', () => {
    expect(widthShares(100)).toEqual([1, 0]);
    expect(widthShares(50)).toEqual([0.75, 0.25]);
    expect(widthShares(0)).toEqual([0.5, 0.5]);
  });

  it('knows what the cuts leave', () => {
    expect(cutResponse(200, 200, 20000)).toBeCloseTo(-3.01, 1);
    expect(cutResponse(1000, 20, 20000)).toBeCloseTo(0, 1);
  });
});
