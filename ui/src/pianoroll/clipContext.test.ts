import { describe, expect, it } from 'vitest';
import { TICKS_PER_BEAT, type Clip } from '../bridge/protocol';
import { TempoMap } from '../time/tempoMap';
import { clipContext, formatBars } from './clipContext';

const bar = TICKS_PER_BEAT * 4;
const clip = (start: number, length: number, loopLength = 0) => ({ start, length, loopLength }) as Clip;

describe('clipContext', () => {
  const map = new TempoMap([{ tick: 0, bpm: 120, ramp: false }], [{ bar: 0, numerator: 4, denominator: 4 }]);

  it('says where the clip starts and how long it and its loop are', () => {
    expect(clipContext(clip(4 * bar, 4 * bar, bar), map)).toEqual({ bar: 5, length: '4 bars', loop: '1 bar' });
    expect(clipContext(clip(0, bar * 2.5), map)).toEqual({ bar: 1, length: '2.5 bars', loop: null });
  });

  it('counts bars of another signature as the ruler does', () => {
    const waltz = new TempoMap([{ tick: 0, bpm: 120, ramp: false }], [{ bar: 0, numerator: 3, denominator: 4 }]);
    expect(clipContext(clip(TICKS_PER_BEAT * 6, TICKS_PER_BEAT * 3), waltz)).toEqual({ bar: 3, length: '1 bar', loop: null });
  });

  it('rounds a fraction to two places', () => {
    expect(formatBars(1 / 3)).toBe('0.33 bars');
  });
});
