import { describe, expect, it } from 'vitest';
import { fanVoices, phaseModeOf, phaseModeParams, pitchFromShare, pitchToShare, startBands, voiceStarts } from './oscillatorView';

describe("the oscillator panel's pictures", () => {
  it('makes one choice of Free and Random phase', () => {
    expect(phaseModeOf(0, 0)).toBe('fixed');
    expect(phaseModeOf(0, 20)).toBe('random');
    expect(phaseModeOf(0, 0, true)).toBe('random');
    // Running free, the range does nothing.
    expect(phaseModeOf(1, 20)).toBe('free');
    expect(phaseModeParams('fixed', 20, 20)).toEqual({ free: 0, randomPhase: 0 });
    expect(phaseModeParams('random', 0, 35)).toEqual({ free: 0, randomPhase: 35 });
    expect(phaseModeParams('random', 20, 35)).toEqual({ free: 0, randomPhase: 20 });
    expect(phaseModeParams('free', 20, 20)).toEqual({ free: 1 });
  });

  it('starts the unison voices a golden ratio apart, within the cycle', () => {
    expect(voiceStarts(0.25, 1)).toEqual([0.25]);
    expect(voiceStarts(0.5, 3)).toEqual([0.5, expect.closeTo(0.118, 3), expect.closeTo(0.736, 3)]);
  });

  it('lays the range around the start, past either end of the cycle', () => {
    expect(startBands(0.25, 0)).toEqual([]);
    expect(startBands(0.5, 0.5)).toEqual([{ from: 0.25, to: 0.75 }]);
    expect(startBands(0, 0.5)).toEqual([{ from: 0.75, to: 1 }, { from: 0, to: 0.25 }]);
    expect(startBands(0.875, 0.5)).toEqual([{ from: 0.625, to: 1 }, { from: 0, to: 0.125 }]);
    expect(startBands(0.3, 1)).toEqual([{ from: 0, to: 1 }]);
  });

  it('fans the voices out evenly, low and high ones on either side', () => {
    expect(fanVoices(1, 0.5, 0.5)).toEqual([{ pitch: 0, pan: 0 }]);
    expect(fanVoices(3, 0.2, 1)).toEqual([{ pitch: -0.2, pan: -1 }, { pitch: 0, pan: 0 }, { pitch: 0.2, pan: 1 }]);
    const places = (voices: number) => fanVoices(voices, 1, 1).map((voice) => Math.round(((voice.pan + 1) / 2) * (voices - 1)));
    expect(places(2)).toEqual([0, 1]);
    expect(places(4)).toEqual([2, 0, 3, 1]);
    expect(places(5)).toEqual([3, 0, 2, 4, 1]);
    expect(places(7)).toEqual([2, 5, 0, 3, 6, 1, 4]);
    expect(places(8)).toEqual([4, 2, 6, 0, 7, 1, 5, 3]);
  });

  it('places a pitch from the middle and reads it back', () => {
    expect(pitchToShare(0, 120)).toBe(0.5);
    expect(pitchToShare(120, 120)).toBe(1);
    expect(pitchToShare(-120, 120)).toBe(0);
    for (const pitch of [-60, -12, 0, 7, 19.02]) expect(pitchFromShare(pitchToShare(pitch, 120), 120)).toBeCloseTo(pitch);
  });
});
