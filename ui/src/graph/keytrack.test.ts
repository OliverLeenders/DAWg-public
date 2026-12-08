import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode, type NodeTypeInfo } from '../bridge/protocol';
import { keytrackSlot } from './keytrack';

const node = (id: number, type: string, modulations: GraphNode['modulations'] = {}) =>
  ({ id, type, params: {}, x: 0, y: 0, bypassed: false, modulations, modulationShape: [] }) as unknown as GraphNode;

const oscillator = {
  type: NODE_TYPES.oscillator,
  inputs: [{ type: 'audio', name: 'FM' }, { type: 'audio', name: 'Sync' }, { type: 'modulation', name: 'Mod' }],
  params: [{ id: 'pitch', modulatable: true }, { id: 'level', modulatable: true }],
} as unknown as NodeTypeInfo;

const expression = node(1, NODE_TYPES.noteExpression);

describe('a cable from Note Expression', () => {
  it("targets the oscillator's pitch at full depth from the Pitch output", () => {
    expect(keytrackSlot(expression, 0, node(2, NODE_TYPES.oscillator), 2, oscillator)).toEqual({ param: 'pitch', depth: 1 });
  });

  it('leaves other outputs, audio inputs and nodes without a pitch alone', () => {
    expect(keytrackSlot(expression, 3, node(2, NODE_TYPES.oscillator), 2, oscillator)).toBeUndefined();
    expect(keytrackSlot(expression, 0, node(2, NODE_TYPES.oscillator), 0, oscillator)).toBeUndefined();
    const noPitch = { ...oscillator, params: [{ id: 'level', modulatable: true }] } as unknown as NodeTypeInfo;
    expect(keytrackSlot(expression, 0, node(2, NODE_TYPES.oscillator), 2, noPitch)).toBeUndefined();
    expect(keytrackSlot(node(3, NODE_TYPES.lfo), 0, node(2, NODE_TYPES.oscillator), 2, oscillator)).toBeUndefined();
  });

  it('keeps a slot that already targets something', () => {
    const set = node(2, NODE_TYPES.oscillator, { '2': { param: 'level', depth: 0.3, active: true } } as GraphNode['modulations']);
    expect(keytrackSlot(expression, 0, set, 2, oscillator)).toBeUndefined();
  });
});
