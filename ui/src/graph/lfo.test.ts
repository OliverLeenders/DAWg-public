import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode } from '../bridge/protocol';
import { builtinItems } from '../components/PluginPicker';
import { paramActive, paramApplies } from './lfo';

const oscillator = (params: Record<string, number>): GraphNode => ({
  id: 1,
  type: NODE_TYPES.oscillator,
  params,
  x: 0,
  y: 0,
  bypassed: false,
});

describe('parameters that apply', () => {
  it("dims Random's timing in On trigger, its smoothing in Smooth, and Quantise's controls by mode", () => {
    const random = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.random });
    const quantise = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.quantise });
    expect(paramActive(random({ mode: 0 }), 'rateMs')).toBe(false);
    expect(paramActive(random({ mode: 1 }), 'rateMs')).toBe(true);
    expect(paramApplies(random({ mode: 1, sync: 1 }), 'rateMs')).toBe(false);
    expect(paramApplies(random({ mode: 1, sync: 1 }), 'cycle')).toBe(true);
    expect(paramActive(random({ mode: 2 }), 'smoothMs')).toBe(false);
    expect(paramActive(random({ mode: 0 }), 'smoothMs')).toBe(true);
    expect(paramActive(random({ newPerPlay: 1 }), 'seed')).toBe(false);
    expect(paramActive(quantise({}), 'steps')).toBe(true);
    expect(paramActive(quantise({}), 'scale')).toBe(false);
    expect(paramActive(quantise({ mode: 1 }), 'root')).toBe(true);
  });

  it("dims Resonators' Position for Semitones only", () => {
    const resonators = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.resonators });
    expect(paramActive(resonators({}), 'position')).toBe(true);
    expect([0, 3, 5, 6].map((model) => paramActive(resonators({ model }), 'position'))).toEqual([true, true, true, false]);
    expect(paramActive(resonators({ model: 6 }), 'tone')).toBe(true);
  });

  it("dims an LFO's sustain point outside Envelope mode, and its retrigger and phase in it", () => {
    const lfo = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.lfo });
    expect(paramActive(lfo({}), 'sustain')).toBe(false);
    expect(paramActive(lfo({}), 'phase')).toBe(true);
    expect(paramActive(lfo({ mode: 1 }), 'sustain')).toBe(true);
    expect(paramActive(lfo({ mode: 1 }), 'retrigger')).toBe(false);
    expect(paramActive(lfo({ mode: 1 }), 'phase')).toBe(false);
  });

  it("dims the Filter's slope in the modes with one of their own, its FM amount in those without FM, Comb's damping when it feeds forward and the Low-pass Gate's resonance outside Low-pass", () => {
    const filter = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.filter });
    const comb = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.comb });
    for (const mode of [0, 3, 12]) expect(paramActive(filter({ mode }), 'slope')).toBe(true);
    for (const mode of [4, 5, 6, 7, 8, 9, 10, 11]) expect(paramActive(filter({ mode }), 'slope')).toBe(false);
    for (const mode of [0, 6, 9, 10, 11, 12]) expect(paramActive(filter({ mode }), 'count')).toBe(false);
    for (const mode of [7, 8]) expect(paramActive(filter({ mode }), 'count')).toBe(true);
    for (const mode of [0, 6, 11, 12]) expect(paramActive(filter({ mode }), 'fmAmount')).toBe(true);
    for (const mode of [7, 8, 9, 10]) expect(paramActive(filter({ mode }), 'fmAmount')).toBe(false);
    expect([0, 3, 11, 12].map((mode) => paramActive(filter({ mode }), 'width'))).toEqual([false, false, false, true]);
    expect(paramActive(comb({}), 'damping')).toBe(true);
    expect(paramActive(comb({ mode: 0 }), 'damping')).toBe(false);
    const gate = (mode: number): GraphNode => ({ ...oscillator({ mode }), type: NODE_TYPES.lowPassGate });
    expect([0, 1, 2].map((mode) => paramActive(gate(mode), 'resonance'))).toEqual([false, true, false]);
  });

  it("shows the oscillator's unison spread and phase only when they do something", () => {
    expect(paramApplies(oscillator({}), 'detune')).toBe(false);
    expect(paramApplies(oscillator({ unison: 3 }), 'spread')).toBe(true);
    expect(paramApplies(oscillator({ free: 1 }), 'phase')).toBe(false);
    expect(paramApplies(oscillator({ free: 1 }), 'randomPhase')).toBe(false);
    expect(paramApplies(oscillator({}), 'randomPhase')).toBe(true);
    // The seed is a random start's, unless that is new on every play.
    expect(paramActive(oscillator({}), 'seed')).toBe(false);
    expect(paramActive(oscillator({}), 'newPerPlay')).toBe(false);
    expect(paramActive(oscillator({ randomPhase: 20 }), 'seed')).toBe(true);
    expect(paramActive(oscillator({ free: 1 }), 'seed')).toBe(true);
    expect(paramActive({ ...oscillator({}), modulations: { 4: { param: 'randomPhase', depth: 0.2, active: true } } }, 'seed')).toBe(true);
    expect(paramActive(oscillator({ randomPhase: 20, newPerPlay: 1 }), 'seed')).toBe(false);
    expect(paramActive(oscillator({ randomPhase: 20, newPerPlay: 1 }), 'newPerPlay')).toBe(true);
  });

  it("shows the Position but on the drawn cycle, the Table without a file and the Frame size with one", () => {
    expect(paramApplies(oscillator({}), 'position')).toBe(true);
    expect(paramApplies(oscillator({ table: 4 }), 'position')).toBe(false);
    expect(paramApplies({ ...oscillator({ table: 4 }), fileId: 3 }, 'position')).toBe(true);
    expect(paramApplies(oscillator({}), 'table')).toBe(true);
    expect(paramApplies(oscillator({}), 'frameSize')).toBe(false);
    expect(paramApplies({ ...oscillator({}), fileId: 3 }, 'table')).toBe(false);
    expect(paramApplies({ ...oscillator({}), fileId: 3 }, 'frameSize')).toBe(true);
    expect(paramApplies(oscillator({}), 'pitch')).toBe(true);
  });
});

describe('the node picker', () => {
  it('offers Note Expression and the oscillator only in the graph view', () => {
    const info = (type: string, category: 'utility', inputs: string[]) => ({
      type,
      name: type,
      category,
      userEditable: true,
      inputs: inputs.map((t) => ({ type: t, name: t })),
      outputs: [],
      params: [],
    });
    const types = {
      [NODE_TYPES.noteExpression]: info(NODE_TYPES.noteExpression, 'utility', ['events']),
      [NODE_TYPES.oscillator]: info(NODE_TYPES.oscillator, 'utility', ['modulation']),
    } as unknown as Parameters<typeof builtinItems>[0];

    expect(builtinItems(types, 'effect')).toEqual([]);
    expect(builtinItems(types, 'any').map((item) => item.type).sort()).toEqual(
      [NODE_TYPES.noteExpression, NODE_TYPES.oscillator].sort(),
    );
  });
});
