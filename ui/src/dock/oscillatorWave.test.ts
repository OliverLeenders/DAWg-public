import { describe, expect, it } from 'vitest';
import { builtinSample, distortPhase, fold, frameAt, waveCycle, waveShapeOf, WAVEFORMS } from './oscillatorWave';

const shape = (params: Record<string, number>) => waveShapeOf(params);

describe('the oscillator picture', () => {
  it('draws the plain waveforms as the engine plays them', () => {
    const saw = waveCycle(shape({ waveform: WAVEFORMS.saw }), 4);
    expect(saw).toEqual([-1, -0.5, 0, 0.5]);
    const triangle = waveCycle(shape({ waveform: WAVEFORMS.triangle }), 4);
    expect(triangle).toEqual([-1, 0, 1, 0]);
    const pulse = waveCycle(shape({ waveform: WAVEFORMS.pulse, pulseWidth: 25 }), 4);
    expect(pulse).toEqual([1, -1, -1, -1]);
  });

  it('bends the phase and folds the value', () => {
    expect(distortPhase(0.3, 0)).toBe(0.3);
    expect(distortPhase(0.02, 100)).toBeCloseTo(0.5);
    expect(fold(0.7, 0)).toBe(0.7);
    // Fully wet at 25 %: sin(pi/2 * 2.75 * 1) for a full-scale input.
    expect(fold(1, 25)).toBeCloseTo(Math.sin((Math.PI / 2) * 2.75));
  });

  it('reads the built-in tables at the Position', () => {
    expect(frameAt(0)).toBe(0);
    expect(frameAt(100)).toBe(63);
    expect(builtinSample(0, 0, 0.25)).toBeCloseTo(1);
    expect(builtinSample(1, 63, 0.1)).toBe(-1);
    const harmonics = waveCycle(shape({ waveform: WAVEFORMS.wavetable, table: 2, position: 100 }), 64);
    expect(Math.max(...harmonics.map(Math.abs))).toBeLessThanOrEqual(1);
  });

  it('draws the same noise every time', () => {
    const noise = shape({ waveform: WAVEFORMS.noise });
    expect(waveCycle(noise, 32)).toEqual(waveCycle(noise, 32));
  });
});
