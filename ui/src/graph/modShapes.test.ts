import { describe, expect, it } from 'vitest';
import { NODE_TYPES, TICKS_PER_BEAT, type GraphNode, type NodeTypeInfo } from '../bridge/protocol';
import { SINE } from './LfoShapeEditor';
import {
  adsrLine,
  adsrStages,
  stageLevel,
  stagesLine,
  stagesPoints,
  STAGE_SLOT,
  STAGES_PLATEAU,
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
import { arpBars, arpSteps } from '../dock/arpPattern';
import { stepBars } from '../dock/stepGrid';
import {
  arpDisplay,
  crusherDisplay,
  displayFor,
  dynamicsDisplay,
  GATE_DB,
  hasDisplay,
  noiseDisplay,
  responseDisplay,
  RESPONSE_RANGE,
  sequencerDisplay,
  transferDisplay,
} from './NodeDisplay';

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

  it('lays out Stages by its times, and bends only its rises in Decibels', () => {
    const points = stagesPoints([1, 0.5, 1, 1]);
    expect(points.ends[0]).toBeCloseTo(STAGE_SLOT, 9);
    expect(points.ends[1]).toBeCloseTo(1.5 * STAGE_SLOT, 9);
    expect(points.hold - points.ends[2]).toBeCloseTo(STAGES_PLATEAU, 9);
    expect(stagesPoints([1, 1, 1, 1]).ends[3]).toBeCloseTo(1, 9); // all at their longest fill the width

    const levels = [1, 0.4, 0.7, 0.1];
    const straightLine = stagesLine(points, levels, false);
    expect(straightLine).toHaveLength(6); // the start, four ends and the end of the hold
    expect(straightLine[0]).toEqual([0, 0.1]); // it starts at Level 4
    expect(straightLine).toContainEqual([points.hold, 0.7]);
    expect(straightLine[5][0]).toBeCloseTo(points.ends[3], 9);
    expect(straightLine[5][1]).toBeCloseTo(0.1, 9);

    // A rise starts 50 dB down and is quick at first; a fall stays straight.
    expect(stageLevel(0, 1, true, 0)).toBeCloseTo(0.48, 9);
    expect(stageLevel(0, 1, true, 1)).toBeCloseTo(1, 9);
    expect(stageLevel(0, 1, true, 0.5)).toBeGreaterThan(0.8);
    expect(stageLevel(1, 0, true, 0.5)).toBeCloseTo(0.5, 9);
    const bent = stagesLine(points, levels, true, 8);
    expect(bent[bent.length - 1][1]).toBeCloseTo(0.1, 9);
    expect(bent.every(([x], i) => i === 0 || x >= bent[i - 1][0] - 1e-9)).toBe(true);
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
    for (const type of [NODE_TYPES.lfo, NODE_TYPES.adsr, NODE_TYPES.stages, NODE_TYPES.modCurve, NODE_TYPES.random, NODE_TYPES.slew]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.filter, NODE_TYPES.eq]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.saturator, NODE_TYPES.clipper, NODE_TYPES.waveshaper, NODE_TYPES.bitcrusher]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.compressor, NODE_TYPES.gate, NODE_TYPES.expander]) expect(hasDisplay(type)).toBe(true);
    for (const type of [NODE_TYPES.arpeggiator, NODE_TYPES.stepSequencer]) expect(hasDisplay(type)).toBe(true);
    // Their panels draw no curve, so neither do their nodes.
    for (const type of [NODE_TYPES.gain, NODE_TYPES.mix, NODE_TYPES.limiter, NODE_TYPES.math, NODE_TYPES.quantise]) expect(hasDisplay(type)).toBe(false);
    expect(displayFor(node(NODE_TYPES.gain), undefined)).toBeNull();
  });

  it('draws the Noise as a line falling 0, 3 or 6 dB an octave for its colour', () => {
    expect(hasDisplay(NODE_TYPES.noise)).toBe(true);
    const fall = (colour: number) => {
      const [[, start], [, end]] = noiseDisplay(colour).shape.line;
      return start - end;
    };
    expect(fall(0)).toBe(0);
    expect(fall(2)).toBeCloseTo(2 * fall(1), 9);
    expect(fall(2)).toBeLessThanOrEqual(0.9);
    expect(displayFor(node(NODE_TYPES.noise, { colour: 1 }), undefined)!.label).toMatch(/^Pink/);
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

describe('transfer displays', () => {
  const at = (db: number) => (db - GATE_DB[0]) / (GATE_DB[1] - GATE_DB[0]);

  it('scales a shaper\'s curve to its peak as its panel does, the Saturator\'s also below 1', () => {
    const curve = { x: [-1, 0, 1], y: [-2, 0, 2] };
    const clipper = transferDisplay(NODE_TYPES.clipper, curve);
    expect(clipper.transfer).toBe(true);
    expect(clipper.shape.line).toEqual([[0, 0], [0.5, 0.5], [1, 1]]);
    expect(clipper.behind).toEqual([[0, 0.25], [1, 0.75]]); // the identity, at half the scale
    const quiet = { x: [-1, 1], y: [-0.5, 0.5] };
    expect(transferDisplay(NODE_TYPES.clipper, quiet).shape.line[1][1]).toBeCloseTo(0.75, 9);
    expect(transferDisplay(NODE_TYPES.saturator, quiet).shape.line[1][1]).toBeCloseTo(1, 9);
  });

  it('draws the Compressor over -60..6 dB', () => {
    const display = transferDisplay(NODE_TYPES.compressor, { x: [-60, -18, 6], y: [-60, -18, -12] });
    expect(display.shape.line[0]).toEqual([0, 0]);
    expect(display.shape.line[2][1]).toBeCloseTo(48 / 66, 9); // -12 dB out
  });

  it('draws a Gate stepping up at its threshold, and an Expander bending under it', () => {
    const gate = dynamicsDisplay(NODE_TYPES.gate, (id) => ({ threshold: -40, range: -30 })[id] ?? 0);
    expect(gate.shape.line[1]).toEqual([at(-40), at(-70)]);
    expect(gate.shape.line[2]).toEqual([at(-40), at(-40)]);
    const expander = dynamicsDisplay(NODE_TYPES.expander, (id) => ({ threshold: -30, ratio: 2, range: -40 })[id] ?? 0);
    const point = (db: number) => expander.shape.line.find(([x]) => Math.abs(x - at(db)) < 1e-9)![1];
    expect(point(0)).toBeCloseTo(at(0), 9); // above the threshold, untouched
    expect(point(-50)).toBeCloseTo(at(-70), 9); // 20 dB under at 1:2 loses 20 more
  });

  it('draws the Bit Crusher\'s staircase', () => {
    const display = crusherDisplay({ bits: 2, quantiser: 0 });
    const levels = new Set(display.shape.line.map(([, y]) => y.toFixed(6)));
    expect(levels.size).toBeLessThanOrEqual(5);
    expect(display.shape.line.length).toBeGreaterThan(100);
  });
});

describe('pattern displays', () => {
  it('lays an arpeggio out as a piano roll: each step a note as long as the gate, higher up for higher pitch', () => {
    const bars = arpBars(arpSteps([60, 64, 67], 0, 1, 3), 0.5, 0.5);
    expect(bars).toHaveLength(3);
    expect(bars.map((b) => b.x)).toEqual([0, 1 / 3, 2 / 3]);
    for (const bar of bars) expect(bar.width).toBeCloseTo(1 / 6, 9);
    expect(bars[0].y).toBeGreaterThan(bars[1].y); // C under E
    expect(bars[1].y).toBeGreaterThan(bars[2].y);
    // Swing pushes the off steps later; a band at the top is kept free.
    expect(arpBars(arpSteps([60, 64], 0, 1, 2), 0.5, 0.75)[1].x).toBeCloseTo(0.75, 9);
    expect(Math.min(...arpBars(arpSteps([60, 72], 0, 1, 2), 1, 0.5, 0.2).map((b) => b.y))).toBeGreaterThanOrEqual(0.2);
  });

  it('shows the Arpeggiator\'s pattern from C E G with its settings', () => {
    const value = (id: string) => ({ mode: 0, octaves: 2, gate: 50, swing: 50 })[id] ?? 0;
    const display = arpDisplay(value);
    expect(new Set(display.bars!.map((b) => b.y)).size).toBe(6); // three keys over two octaves
  });

  it('shows a step sequencer\'s first pattern, lit steps only, as loud as their velocity', () => {
    const steps = {
      rows: [
        { pitch: 36, name: 'Kick' },
        { pitch: 38, name: 'Snare' },
      ],
      patterns: [
        {
          rate: 2,
          swing: 0.5,
          rows: [
            { length: 16, cells: [[true, 1, 1, 1, 1], [false, 0.8, 1, 1, 1], [false, 0.8, 1, 1, 1], [false, 0.8, 1, 1, 1], [true, 0.5, 2, 1, 1]] },
            { length: 16, cells: [] },
          ],
        },
      ],
    } as unknown as import('../bridge/protocol').StepSequence;
    const bars = stepBars(steps, 0);
    expect(bars.map((b) => [b.key, b.step, b.level])).toEqual([
      [0, 0, 1],
      [0, 4, 0.5],
    ]);
    expect(bars[1].width).toBeGreaterThan(bars[0].width); // two steps long
    const display = sequencerDisplay({ ...node(NODE_TYPES.stepSequencer), steps } as GraphNode)!;
    expect(display.bars).toHaveLength(2);
    expect(display.shape.marks).toEqual([0.25, 0.5, 0.75]);
    expect(sequencerDisplay(node(NODE_TYPES.stepSequencer))).toBeNull();
  });
});
