import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode } from '../bridge/protocol';
import { getPresetsForNode } from '../dock/presets';
import { paramActive, paramApplies } from './lfo';
import { stepAt, stepLine, stepParam, stepsOf, stepStarts, toTwelfth } from './stepShape';

const steps = (params: Record<string, number>) => stepsOf((id) => stepParam(params, id));

describe('the Steps source (docs/design/sound-nodes.md, ND17)', () => {
  it('reads the steps that play, each a unit long and without a glide until set', () => {
    expect(steps({})).toHaveLength(8);
    expect(steps({})[1]).toEqual({ value: 0.25, length: 1, glide: 0 });
    expect(steps({ steps: 16 })[9].value).toBe(0.25); // the second eight are the first again
    expect(steps({ steps: 2, value2: -40, length2: 3, glide2: 50 })).toEqual([
      { value: 1, length: 1, glide: 0 },
      { value: -0.4, length: 3, glide: 0.5 },
    ]);
  });

  it('places the steps by their lengths', () => {
    const starts = stepStarts(steps({ steps: 3, length2: 2 }));
    expect(starts).toEqual([0, 0.25, 0.75, 1]);
    expect([-1, 0, 0.24, 0.25, 0.74, 0.75, 1, 2].map((x) => stepAt(starts, x))).toEqual([0, 0, 0, 1, 1, 2, 2, 2]);
  });

  it('draws jumps, and glides from the step before, the first from the last', () => {
    expect(stepLine(steps({ steps: 2, value1: 100, value2: -100, glide1: 50 }))).toEqual([
      [0, -1],
      [0.25, 1],
      [0.5, 1],
      [0.5, -1],
      [0.5, -1],
      [1, -1],
    ]);
  });

  it('snaps to twelfths', () => {
    expect(toTwelfth(0.6)).toBeCloseTo(7 / 12, 9);
    expect(toTwelfth(-0.99)).toBe(-1);
  });

  it('shows the time or the note length, and dims what does nothing', () => {
    const node = (params: Record<string, number>) => ({ type: NODE_TYPES.steps, params }) as unknown as GraphNode;
    expect(paramApplies(node({}), 'cycle')).toBe(true); // synced until switched off
    expect(paramApplies(node({}), 'rateMs')).toBe(false);
    expect(paramApplies(node({ sync: 0 }), 'rateMs')).toBe(true);
    expect(paramActive(node({}), 'value8')).toBe(true);
    expect(paramActive(node({}), 'value9')).toBe(false);
    expect(paramActive(node({ steps: 12 }), 'glide12')).toBe(true);
    expect(paramActive(node({ retrigger: 0 }), 'mode')).toBe(false);
  });

  it('has presets that set every step', () => {
    const presets = getPresetsForNode(NODE_TYPES.steps).factory;
    const major = presets.find((p) => p.id === 'steps-major')!;
    expect(steps(major.params).map((step) => Math.round(step.value * 12))).toEqual([0, 4, 7, 12]);
    for (const preset of presets) {
      for (let i = 1; i <= 16; i++) {
        for (const id of [`value${i}`, `length${i}`, `glide${i}`]) expect(preset.params[id], `${preset.id} ${id}`).toBeDefined();
        expect(Math.abs(preset.params[`value${i}`])).toBeLessThanOrEqual(100);
      }
    }
  });
});
