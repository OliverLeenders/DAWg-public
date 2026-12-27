import { describe, expect, it } from 'vitest';
import { basicShapeAt, builtinSample, distortPhase, fold, snapPosition, TABLES, waveCycle, waveShapeOf } from './oscillatorWave';

const shape = (params: Record<string, number>) => waveShapeOf(params);

describe('the oscillator picture', () => {
  it('plays a saw from Basic shapes by default, and the pure shapes at their Positions', () => {
    expect(shape({})).toMatchObject({ table: TABLES.basic });
    expect(basicShapeAt(shape({}).position)?.name).toBe('Saw');
    expect(waveCycle(shape({}), 4)).toEqual([0, 0.5, -1, -0.5].map((v) => expect.closeTo(v)));
    expect(waveCycle(shape({ position: 100 / 3 }), 4)).toEqual([0, 1, 0, -1].map((v) => expect.closeTo(v)));
    expect(waveCycle(shape({ position: 100 }), 4)).toEqual([1, 1, -1, -1]);
    // Between two frames, the two crossfaded: halfway from frame 0 (sine) to frame 1, and the frame asked for alone.
    const between = waveCycle(shape({ position: 50 / 63 }), 4);
    const [sine, next] = [waveCycle(shape({}), 4, 0), waveCycle(shape({}), 4, 1)];
    expect(between).toEqual(sine.map((v, i) => expect.closeTo((v + next[i]) / 2)));
    expect(waveCycle(shape({ position: 50 / 63 }), 4, 1)).toEqual(next);
    expect(basicShapeAt(50)).toBeUndefined();
  });

  it('snaps a dragged Position to the pure shapes on Basic shapes only', () => {
    expect(snapPosition(TABLES.basic, 66)).toBeCloseTo(200 / 3);
    expect(snapPosition(TABLES.basic, 1)).toBe(0);
    expect(snapPosition(TABLES.basic, 50)).toBe(50);
    expect(snapPosition(TABLES.harmonics, 66)).toBe(66);
  });

  it('bends the phase and folds the value', () => {
    expect(distortPhase(0.3, 0)).toBe(0.3);
    expect(distortPhase(0.02, 100)).toBeCloseTo(0.5);
    expect(fold(0.7, 0)).toBe(0.7);
    // Fully wet at 25 %: sin(pi/2 * 2.75 * 1) for a full-scale input.
    expect(fold(1, 25)).toBeCloseTo(Math.sin((Math.PI / 2) * 2.75));
  });

  it('reads the built-in tables at the Position', () => {
    expect(builtinSample(TABLES.basic, 0, 0.25)).toBeCloseTo(1);
    expect(builtinSample(TABLES.pulseWidth, 63, 0.1)).toBe(-1);
    const harmonics = waveCycle(shape({ table: TABLES.harmonics, position: 100 }), 64);
    expect(Math.max(...harmonics.map(Math.abs))).toBeLessThanOrEqual(1);
  });

  it('scales the Harmonics table as a whole, before the fold', () => {
    // Its last frame's peak, of 64 harmonics, is the highest.
    const peak = 1.8273;
    expect(waveCycle(shape({ table: TABLES.harmonics, position: 0 }), 4)[1]).toBeCloseTo(1 / peak, 4);
    const folded = waveCycle(shape({ table: TABLES.harmonics, position: 0, fold: 60 }), 4)[1];
    expect(folded).toBeCloseTo(fold(1 / peak, 60), 4);
  });
});
