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

  it("dims an LFO's sustain point outside Envelope mode, and its retrigger and phase in it", () => {
    const lfo = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.lfo });
    expect(paramActive(lfo({}), 'sustain')).toBe(false);
    expect(paramActive(lfo({}), 'phase')).toBe(true);
    expect(paramActive(lfo({ mode: 1 }), 'sustain')).toBe(true);
    expect(paramActive(lfo({ mode: 1 }), 'retrigger')).toBe(false);
    expect(paramActive(lfo({ mode: 1 }), 'phase')).toBe(false);
  });

  it("dims the Filter's slope in Ladder mode and Comb's damping when it feeds forward", () => {
    const filter = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.filter });
    const comb = (params: Record<string, number>): GraphNode => ({ ...oscillator(params), type: NODE_TYPES.comb });
    expect(paramActive(filter({ mode: 3 }), 'slope')).toBe(true);
    expect(paramActive(filter({ mode: 4 }), 'slope')).toBe(false);
    expect(paramActive(comb({}), 'damping')).toBe(true);
    expect(paramActive(comb({ mode: 0 }), 'damping')).toBe(false);
  });

  it("shows the oscillator's pulse width, unison spread and phase only when they do something", () => {
    expect(paramApplies(oscillator({}), 'pulseWidth')).toBe(false);
    expect(paramApplies(oscillator({ waveform: 3 }), 'pulseWidth')).toBe(true);
    expect(paramApplies(oscillator({}), 'detune')).toBe(false);
    expect(paramApplies(oscillator({ unison: 3 }), 'spread')).toBe(true);
    expect(paramApplies(oscillator({ free: 1 }), 'phase')).toBe(false);
    expect(paramApplies(oscillator({ free: 1 }), 'randomPhase')).toBe(false);
    expect(paramApplies(oscillator({}), 'randomPhase')).toBe(true);
  });

  it("shows the wavetable's Position, Table and Frame size only for the wavetable, the last two by its source", () => {
    expect(paramApplies(oscillator({}), 'position')).toBe(false);
    expect(paramApplies(oscillator({ waveform: 6 }), 'position')).toBe(true);
    expect(paramApplies(oscillator({ waveform: 6 }), 'table')).toBe(true);
    expect(paramApplies(oscillator({ waveform: 6 }), 'frameSize')).toBe(false);
    expect(paramApplies({ ...oscillator({ waveform: 6 }), fileId: 3 }, 'table')).toBe(false);
    expect(paramApplies({ ...oscillator({ waveform: 6 }), fileId: 3 }, 'frameSize')).toBe(true);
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
