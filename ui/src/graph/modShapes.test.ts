import { describe, expect, it } from 'vitest';
import { NODE_TYPES, TICKS_PER_BEAT, type GraphNode, type NodeTypeInfo } from '../bridge/protocol';
import { SINE } from './LfoShapeEditor';
import {
  adsrLine,
  adsrStages,
  ADSR_PLATEAU,
  ADSR_SLOT,
  frequencyAcross,
  randomLine,
  RANDOM_SMOOTH,
  RANDOM_STEPPED,
  responseLine,
  sampleCurve,
  slewLines,
  zeroHeight,
} from './modShapes';
import { displayFor, hasDisplay, responseDisplay, RESPONSE_RANGE } from './NodeDisplay';

const straight = { time: 0.5, level: 0.5 };
const node = (type: string, params: Record<string, number> = {}): GraphNode =>
  ({ id: 1, type, params, x: 0, y: 0, bypassed: false, modulations: {}, modulationShape: [] }) as unknown as GraphNode;

describe('modulation shapes', () => {
  it('samples a curve across its cycle, -1..1 onto 0..1', () => {
    const line = sampleCurve(SINE, TICKS_PER_BEAT, 8);
    expect(line).toHaveLength(9);
    expect(line[0]).toEqual([0, 0.5]);
    expect(line[2][1]).toBeCloseTo(1, 1); // a quarter of the way: the top
    expect(line[6][1]).toBeCloseTo(0, 1); // three quarters: the bottom
    expect(zeroHeight(0)).toBe(1);
    expect(zeroHeight(1)).toBe(0.5);
    expect(zeroHeight(2)).toBe(0);
  });

  it('lays out an ADSR as its editor does, and draws its corners', () => {
    const full = adsrStages({ delay: 0, attack: 1, hold: 0, decay: 1, release: 1 });
    expect(full.release).toBeCloseTo(1, 9); // three whole slots and the plateau fill the width
    expect(full.attack).toBeCloseTo(ADSR_SLOT, 9);
    expect(full.hold - full.decay).toBeCloseTo(ADSR_PLATEAU, 9);
    // A delay and a hold narrow the rest.
    const staged = adsrStages({ delay: 1, attack: 1, hold: 1, decay: 1, release: 1 });
    expect(staged.hasDelay && staged.hasHold).toBe(true);
    expect(staged.release).toBeCloseTo(1, 9);
    expect(staged.slot).toBeLessThan(full.slot);

    const line = adsrLine(full, 0.7, { attack: straight, decay: straight, release: straight }, 4);
    expect(line[0]).toEqual([0, 0]);
    expect(line).toContainEqual([full.top, 1]);
    expect(line).toContainEqual([full.hold, 0.7]);
    const last = line[line.length - 1];
    expect(last[0]).toBeCloseTo(full.release, 9);
    expect(last[1]).toBeCloseTo(0, 9);
  });

  it('draws Random as held steps, snapped to its levels, or as glides', () => {
    const stepped = randomLine(RANDOM_STEPPED, 3, 0, 42, 6);
    // Three levels: every value is 0, 0.5 or 1.
    for (const [, y] of stepped) expect([0, 0.5, 1]).toContain(Math.round(y * 2) / 2);
    for (const [, y] of stepped) expect(Math.abs(y * 2 - Math.round(y * 2))).toBeLessThan(1e-9);
    // The same seed, the same picture.
    expect(randomLine(RANDOM_STEPPED, 0, 0, 42, 6)).toEqual(randomLine(RANDOM_STEPPED, 0, 0, 42, 6));
    const smooth = randomLine(RANDOM_SMOOTH, 0, 0, 42, 6);
    expect(smooth[0][0]).toBe(0);
    expect(smooth[smooth.length - 1][0]).toBe(1);
    for (let i = 1; i < smooth.length; i++) expect(smooth[i][0]).toBeGreaterThan(smooth[i - 1][0]);
  });

  it('draws a Slew climbing in its rise time and falling in its fall time', () => {
    const { input, output } = slewLines(100, 300);
    // The input jumps; the output takes a third as long to rise as to fall.
    expect(input[1][0]).toBe(input[2][0]);
    const riseWidth = output[2][0] - output[1][0];
    const fallWidth = output[4][0] - output[3][0];
    expect(fallWidth / riseWidth).toBeCloseTo(3, 9);
    expect(output[4][0]).toBeLessThan(1); // both finish inside the picture
    // No slew: the output follows the input.
    const instant = slewLines(0, 0);
    expect(instant.output[2][0]).toBe(instant.input[2][0]);
  });
});

describe('node displays', () => {
  const info = (params: Array<[string, number, number, number]>): NodeTypeInfo =>
    ({ params: params.map(([id, min, max, def]) => ({ id, name: id, min, max, default: def, kind: 'continuous', choices: [] })) }) as unknown as NodeTypeInfo;

  it('shows the modulation sources and nothing for other nodes', () => {
    for (const type of [NODE_TYPES.lfo, NODE_TYPES.adsr, NODE_TYPES.modCurve, NODE_TYPES.random, NODE_TYPES.slew]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.filter, NODE_TYPES.eq]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.gain, NODE_TYPES.mix]) expect(hasDisplay(type)).toBe(false);
    expect(displayFor(node(NODE_TYPES.gain), undefined)).toBeNull();
  });

  it('marks an LFO in Envelope mode at its sustain point, and puts its zero where Zero says', () => {
    const looping = displayFor(node(NODE_TYPES.lfo, { zero: 2 }), undefined)!;
    expect(looping.shape.zero).toBe(0);
    expect(looping.shape.marks).toEqual([]);
    const envelope = displayFor(node(NODE_TYPES.lfo, { mode: 1, sustain: 40 }), undefined)!;
    expect(envelope.shape.marks).toEqual([0.4]);
  });

  it('draws an ADSR from its parameters, filled to its floor', () => {
    const adsr = info([
      ['attackMs', 0, 10000, 5],
      ['decayMs', 0, 10000, 100],
      ['sustain', 0, 100, 70],
      ['releaseMs', 0, 10000, 200],
      ['delayMs', 0, 10000, 0],
      ['holdMs', 0, 10000, 0],
    ]);
    const display = displayFor(node(NODE_TYPES.adsr, { sustain: 25 }), adsr)!;
    expect(display.fill).toBe(true);
    expect(display.shape.line.some(([, y]) => Math.abs(y - 0.25) < 1e-9)).toBe(true);
  });
});

describe('response displays', () => {
  it('puts a response on the panels\' log axis, 0 dB in the middle, clipped at the range', () => {
    expect(frequencyAcross(20)).toBeCloseTo(0, 9);
    expect(frequencyAcross(20000)).toBeCloseTo(1, 9);
    expect(frequencyAcross(632.456)).toBeCloseTo(0.5, 4); // the middle of 20 Hz to 20 kHz
    const line = responseLine([10, 20, 1000, 20000, 40000], [0, 0, 12, -100, 0], 24);
    expect(line).toHaveLength(3); // outside 20 Hz to 20 kHz is left out
    expect(line[0]).toEqual([0, 0.5]);
    expect(line[1][1]).toBeCloseTo(0.75, 9);
    expect(line[2]).toEqual([1, 0]);
  });

  it('draws a Filter or EQ from its curve, with an M/S EQ\'s side behind', () => {
    const curve = { x: [20, 1000, 20000], y: [0, 6, 0] };
    const filter = responseDisplay(NODE_TYPES.filter, curve);
    expect(filter.tone).toBe('audio');
    expect(filter.shape.zero).toBe(0.5);
    expect(filter.shape.line[1][1]).toBeCloseTo(0.5 + 6 / (2 * RESPONSE_RANGE), 9);
    expect(filter.behind).toBeUndefined();
    expect(responseDisplay(NODE_TYPES.eq, { ...curve, side: [0, -6, 0] }).behind?.[1][1]).toBeCloseTo(0.375, 9);
  });
});
