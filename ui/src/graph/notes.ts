import { NODE_TYPES, type ComponentGraph, type TrackGraph } from '../bridge/protocol';

// An envelope added to a graph follows its notes from the start (docs/design/modulation.md, M3).

const NOTES_INPUT = 0; // the ADSR's first port

/** Where a graph's notes come from: a track's Sequencer, a Voice Instrument's Voice Input, or the first note input of the
    component it is `inside` of. Undefined where no notes come in, such as on an audio track. */
export function notesSource(graph: TrackGraph, inside?: ComponentGraph): { fromNode: number; fromPort: number } | undefined {
  for (const node of Object.values(graph.nodes)) {
    if (node.type === NODE_TYPES.sequencer || node.type === NODE_TYPES.voiceInput) return { fromNode: node.id, fromPort: 0 };
    if (node.type === NODE_TYPES.componentInput) {
      const port = inside?.inputs.findIndex((p) => p.type === 'events') ?? -1;
      if (port >= 0) return { fromNode: node.id, fromPort: port };
    }
  }
  return undefined;
}

/** What `addNode` needs to connect a new ADSR to the graph's notes: nothing for other types, or without notes. */
export function notesInto(type: string, graph: TrackGraph, inside?: ComponentGraph) {
  const source = type === NODE_TYPES.adsr ? notesSource(graph, inside) : undefined;
  return source ? { connectFrom: { ...source, input: NOTES_INPUT } } : {};
}
