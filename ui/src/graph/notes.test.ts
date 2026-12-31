import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type ComponentGraph, type GraphNode, type TrackGraph } from '../bridge/protocol';
import { notesInto } from './notes';

const graphOf = (...types: string[]) =>
  ({ nodes: Object.fromEntries(types.map((type, i) => [String(i + 1), { id: i + 1, type } as GraphNode])), connections: {} }) as unknown as TrackGraph;
const inside = (...types: Array<'audio' | 'events'>) => ({ inputs: types.map((type) => ({ type, name: type })) }) as unknown as ComponentGraph;

describe('connecting a new ADSR to the notes', () => {
  it("takes the track's Sequencer or the Voice Input", () => {
    for (const source of [NODE_TYPES.sequencer, NODE_TYPES.voiceInput])
      expect(notesInto(NODE_TYPES.adsr, graphOf(NODE_TYPES.gain, source))).toEqual({ connectFrom: { fromNode: 2, fromPort: 0, input: 0 } });
  });

  it("takes a component's first note input", () => {
    const graph = graphOf(NODE_TYPES.componentInput);
    expect(notesInto(NODE_TYPES.adsr, graph, inside('audio', 'events'))).toEqual({ connectFrom: { fromNode: 1, fromPort: 1, input: 0 } });
    expect(notesInto(NODE_TYPES.adsr, graph, inside('audio'))).toEqual({});
  });

  it('leaves other nodes, and graphs without notes, alone', () => {
    expect(notesInto(NODE_TYPES.lfo, graphOf(NODE_TYPES.sequencer))).toEqual({});
    expect(notesInto(NODE_TYPES.adsr, graphOf(NODE_TYPES.gain))).toEqual({});
  });
});
