import { describe, expect, it } from 'vitest';
import { builtinSample, distortPhase, fold, keepEngineTable, namedShapeAt, peakText, PHASE_SHAPES, snapPosition, TABLES, throughPhaseShape, waveCycle, waveShapeOf } from './oscillatorWave';

const shape = (params: Record<string, number>) => waveShapeOf(params);

describe('the oscillator picture', () => {
  it('plays a saw from Basic shapes by default, and the pure shapes at their Positions', () => {
    expect(shape({})).toMatchObject({ table: TABLES.basic });
    expect(namedShapeAt(TABLES.basic, shape({}).position)?.name).toBe('Saw');
    expect(waveCycle(shape({}), 4)).toEqual([0, 0.5, -1, -0.5].map((v) => expect.closeTo(v)));
    expect(waveCycle(shape({ position: 100 / 3 }), 4)).toEqual([0, 1, 0, -1].map((v) => expect.closeTo(v)));
    expect(waveCycle(shape({ position: 100 }), 4)).toEqual([1, 1, -1, -1]);
    // Between two frames, the two crossfaded: halfway from frame 0 (sine) to frame 1, and the frame asked for alone.
    const between = waveCycle(shape({ position: 50 / 63 }), 4);
    const [sine, next] = [waveCycle(shape({}), 4, 0), waveCycle(shape({}), 4, 1)];
    expect(between).toEqual(sine.map((v, i) => expect.closeTo((v + next[i]) / 2)));
    expect(waveCycle(shape({ position: 50 / 63 }), 4, 1)).toEqual(next);
    expect(namedShapeAt(TABLES.basic, 50)).toBeUndefined();
  });

  it('snaps a dragged Position to the shapes that have names', () => {
    expect(snapPosition(TABLES.basic, 66)).toBeCloseTo(200 / 3);
    expect(snapPosition(TABLES.basic, 1)).toBe(0);
    expect(snapPosition(TABLES.basic, 50)).toBe(50);
    expect(snapPosition(TABLES.harmonics, 66)).toBe(66);
    expect(snapPosition(TABLES.analogWaves, 21)).toBe(20);
    expect(namedShapeAt(TABLES.analogWaves, 20)?.name).toBe('Shark tooth');
    expect(namedShapeAt(TABLES.acidSquare, 20)).toBeUndefined();
  });

  it('bends the phase and folds the value', () => {
    expect(distortPhase(0.3, 0)).toBe(0.3);
    expect(distortPhase(0.02, 100)).toBeCloseTo(0.5);
    expect(fold(0.7, 0)).toBe(0.7);
    // Fully wet at 25 %: sin(pi/2 * 2.75 * 1) for a full-scale input.
    expect(fold(1, 25)).toBeCloseTo(Math.sin((Math.PI / 2) * 2.75));
  });

  it('feeds the cycle back to its own phase', () => {
    // A sine leans over towards a saw: what the engine plays at C4, but for its 1.5 samples of delay.
    const leaning = waveCycle(shape({ position: 0, feedback: 50 }), 24);
    const engine = [-1, -0.97, -0.52, 0.84, 0.78, 0.7, 0.61, 0.51, 0.42, 0.32, 0.22, 0.12, 0.01, -0.09, -0.19, -0.29, -0.39, -0.49, -0.58, -0.67, -0.76, -0.84, -0.91, -0.97];
    leaning.forEach((v, i) => Math.abs(engine[i] - engine[(i + 1) % 24]) < 0.2 && expect(Math.abs(v - engine[i])).toBeLessThan(0.06));
    // All of it doesn't alternate from sample to sample, as the engine filters that out.
    const most = waveCycle(shape({ position: 0, feedback: 100 }), 184);
    const turns = most.filter((v, i) => (v - most[(i + 183) % 184]) * (most[(i + 1) % 184] - v) < -1e-4).length;
    expect(turns).toBeLessThan(10);
    // Following the Level, it is less by as much as that is down.
    expect(shape({ feedback: 50, feedbackLevel: 1, level: -20 }).feedback).toBeCloseTo(5);
    expect(shape({ feedback: 50, level: -20 }).feedback).toBe(50);
  });

  it('reads the cycle through the phase shapes', () => {
    const sine = (t: number) => Math.sin(2 * Math.PI * t);
    const { saw, pulse, resonant, fixedFormant, softResonant } = PHASE_SHAPES;
    for (const phaseShape of [saw, pulse, resonant, softResonant]) expect(throughPhaseShape(sine, phaseShape, 0, 0.3)).toBeCloseTo(sine(0.3));
    expect(throughPhaseShape(sine, saw, 100, 0.02)).toBeCloseTo(sine(0.5));
    // At half of 96 %, the whole cycle in 52 % of the time, then rest.
    expect(throughPhaseShape(sine, pulse, 50, 0.13)).toBeCloseTo(1);
    expect(throughPhaseShape(sine, pulse, 50, 0.8)).toBeCloseTo(0);
    // The peak at the eighth harmonic: from its lowest point, up by a sixteenth of the cycle, under the falling window.
    expect(throughPhaseShape(sine, resonant, 60, 0)).toBeCloseTo(-1 / 3);
    expect(throughPhaseShape(sine, resonant, 60, 1 / 16)).toBeCloseTo((2 / 3) * ((15 / 16) * 2 - 0.5));
    expect(throughPhaseShape(sine, resonant, 60, 1)).toBeCloseTo(-1 / 3);
    // Both open and close at 0 and are odd around the middle of the cycle.
    for (const phaseShape of [fixedFormant, softResonant]) {
      expect(throughPhaseShape(sine, phaseShape, 50, 0)).toBeCloseTo(0);
      expect(throughPhaseShape(sine, phaseShape, 50, 0.4)).toBeCloseTo(-throughPhaseShape(sine, phaseShape, 50, 0.6));
    }
    // Soft resonant's peak at the eighth harmonic: eight of its waves in a cycle, the first top after the middle 1/32 on.
    expect(throughPhaseShape(sine, softResonant, 60, 0.5 + 1 / 32)).toBeCloseTo(-Math.pow(4 * (17 / 32) * (15 / 32), 2));
  });

  it('says where a phase shape has its peak', () => {
    expect(peakText(shape({ phaseDistortion: 50 }))).toBeUndefined();
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.resonant }))).toBeUndefined();
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.resonant, phaseDistortion: 60 }))).toBe('harmonic 8.0');
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.softResonant }))).toBeUndefined();
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.softResonant, phaseDistortion: 60 }))).toBe('harmonic 8.0');
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.fixedFormant }))).toBe('100 Hz, drawn at C4');
    expect(peakText(shape({ phaseShape: PHASE_SHAPES.fixedFormant, phaseDistortion: 100 }))).toBe('12.8 kHz, drawn at C4');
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

  it("draws a table of the engine's once it is here", () => {
    expect(waveCycle(shape({ table: TABLES.growl, position: 0 }), 4)).toEqual([0, 0, 0, 0]);
    keepEngineTable(TABLES.growl, 64, Array.from({ length: 64 * 2 }, (_, i) => (i % 2 ? -1 : 1) * (Math.floor(i / 2) / 63)));
    expect(waveCycle(shape({ table: TABLES.growl, position: 100 }), 4)).toEqual([1, 0, -1, 0].map((v) => expect.closeTo(v)));
    expect(waveCycle(shape({ table: TABLES.growl, position: 50 }), 2)).toEqual([0.5, -0.5].map((v) => expect.closeTo(v)));
  });

  it("follows the engine's own number of frames", () => {
    keepEngineTable(TABLES.ladderSweep, 3, [0, 0, 1, 1, -1, -1]);
    expect(waveCycle(shape({ table: TABLES.ladderSweep, position: 50 }), 2)).toEqual([1, 1]);
    expect(waveCycle(shape({ table: TABLES.ladderSweep, position: 100 }), 2)).toEqual([-1, -1]);
  });
});
