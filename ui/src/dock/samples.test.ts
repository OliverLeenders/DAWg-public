import { describe, expect, it } from 'vitest';
import { decodeSamples, rangeOf, SampleRing, timeName, timeStep, wheelZoom } from './samples';

// Samples at any zoom (docs/design/spectrogram.md, S11; oscilloscope.md).

describe('analyser samples', () => {
  it('decodes the engine floats', () => {
    const bytes = new Uint8Array(new Float32Array([0, 0.5, -1.25]).buffer);
    expect([...decodeSamples(btoa(String.fromCharCode(...bytes)))]).toEqual([0, 0.5, -1.25]);
  });

  it('keeps the newest samples by their number', () => {
    const ring = new SampleRing(4);
    ring.push(new Float32Array([1, 2, 3]));
    ring.push(new Float32Array([4, 5, 6]));
    expect(ring.total).toBe(6);
    expect(ring.oldest).toBe(2);
    expect([1, 2, 5, 6].map((n) => ring.at(n))).toEqual([0, 3, 6, 0]);
    // More than it holds at once: the newest stay, all count.
    ring.push(new Float32Array([7, 8, 9, 10, 11, 12]));
    expect(ring.total).toBe(12);
    expect([8, 9, 10, 11].map((n) => ring.at(n))).toEqual([9, 10, 11, 12]);
  });

  it('gives a column its range and RMS, and at least one sample', () => {
    const ring = new SampleRing(8);
    ring.push(new Float32Array([1, -1, 0.5, 0]));
    expect(rangeOf(ring, 0, 2)).toEqual({ low: -1, high: 1, rms: 1 });
    expect(rangeOf(ring, 2.2, 2.4)).toEqual({ low: 0.5, high: 0.5, rms: 0.5 });
    expect(rangeOf(ring, 4, 6)).toBeNull();
    expect(rangeOf(ring, -5, -2)).toBeNull();
  });

  it('marks time at 1-2-5 steps and names them', () => {
    expect(timeStep(80, 70)).toBeCloseTo(1);
    expect(timeStep(48000, 70)).toBeCloseTo(0.002);
    expect(timeStep(70, 70)).toBeCloseTo(1);
    expect(timeName(-2, 1)).toBe('−2 s');
    expect(timeName(0.5, 0.5)).toBe('0.5 s');
    expect(timeName(-0.015, 0.005)).toBe('−15 ms');
    expect(timeName(0.00025, 0.00005)).toBe('0.25 ms');
    expect(timeName(-1e-12, 0.001)).toBe('0 ms');
  });

  it('zooms in by a quarter a notch', () => {
    expect(wheelZoom(-100)).toBeCloseTo(1.25);
    expect(wheelZoom(100) * wheelZoom(-100)).toBeCloseTo(1);
  });
});
