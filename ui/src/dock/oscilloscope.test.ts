import { describe, expect, it } from 'vitest';
import { SweepFinder, TRIGGER_EDGE, TRIGGER_FREE, TRIGGER_HIT, type SweepSettings } from './oscilloscope';
import { SampleRing } from './samples';

// The Oscilloscope's trigger (docs/design/oscilloscope.md, O3).

const sampleRate = 48000;
const FRAME = 1600; // 30 panel frames a second

/** Runs a signal through the finder frame by frame, and gives what it showed after each. */
function sweeps(signal: (n: number) => number, length: number, settings: Partial<SweepSettings>) {
  const left = new SampleRing(sampleRate * 10);
  const right = new SampleRing(sampleRate * 10);
  const finder = new SweepFinder();
  const shown = [];
  for (let from = 0; from < length; from += FRAME) {
    const piece = Float32Array.from({ length: FRAME }, (_, i) => signal(from + i));
    left.push(piece);
    right.push(piece);
    shown.push(finder.scan(left, right, { mode: TRIGGER_EDGE, level: 0.05, window: 960, sampleRate, ...settings }));
  }
  return shown;
}

/** A kick: 50 Hz, decaying, at the given times. */
const kicks = (times: number[]) => (n: number) =>
  times.reduce((sum, at) => (n < at ? sum : sum + Math.exp(-(n - at) / 6000) * Math.sin((2 * Math.PI * 50 * (n - at)) / sampleRate)), 0);

describe('the oscilloscope trigger', () => {
  it('holds a tone still on a rising edge', () => {
    const shown = sweeps((n) => Math.sin((2 * Math.PI * 440 * n) / sampleRate), sampleRate, {});
    const phases = shown.slice(3).map((s) => {
      expect(s?.running).toBe(false);
      return (s!.trigger * 440) / sampleRate % 1;
    });
    // The same point of the cycle every time, to a sample.
    for (const phase of phases) expect(phase).toBeLessThan(0.05);
    expect(Math.max(...phases) - Math.min(...phases)).toBeLessThan(0.01);
  });

  it('shows a short sweep only once it is complete', () => {
    for (const [i, s] of sweeps((n) => Math.sin((2 * Math.PI * 440 * n) / sampleRate), sampleRate, {}).entries())
      expect(s!.trigger + 960 * 0.9).toBeLessThanOrEqual((i + 1) * FRAME);
  });

  it('runs free in silence, and always when set to', () => {
    expect(sweeps(() => 0, sampleRate, {}).every((s) => s?.running)).toBe(true);
    const free = sweeps((n) => Math.sin(n / 10), sampleRate, { mode: TRIGGER_FREE });
    expect(free.at(-1)).toEqual({ trigger: sampleRate - 960 * 0.9, running: true });
  });

  it('runs free again after a tone ends', () => {
    const shown = sweeps((n) => (n < 24000 ? Math.sin(n / 10) : 0), 2 * sampleRate, {});
    expect(shown[10]?.running).toBe(false);
    expect(shown.at(-1)?.running).toBe(true);
  });

  it('catches each kick at its start, once, and holds it', () => {
    const at = [10000, 58000];
    const shown = sweeps(kicks(at), 3 * sampleRate, { mode: TRIGGER_HIT, window: 4800 });
    expect(shown[0]).toBeNull();
    const starts = [...new Set(shown.filter((s) => s !== null).map((s) => s.trigger))];
    expect(starts.length).toBe(2);
    starts.forEach((start, i) => expect(Math.abs(start - at[i])).toBeLessThan(20));
    // Long after its tail the last one is still there.
    expect(shown.at(-1)?.running).toBe(false);
  });

  it('draws a long sweep as it arrives', () => {
    const shown = sweeps(kicks([10000]), sampleRate / 2, { mode: TRIGGER_HIT, window: 48000 });
    expect(shown[Math.ceil(10100 / FRAME)]).not.toBeNull();
  });
});
