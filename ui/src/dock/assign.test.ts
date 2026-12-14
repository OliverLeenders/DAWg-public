import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode, type Track } from '../bridge/protocol';
import { acceptsSource } from './assign';

const node = (id: number, type: string, extra: Partial<GraphNode> = {}): GraphNode => ({ id, type, params: {}, x: 0, y: 0, bypassed: false, ...extra });
const graph = (...nodes: GraphNode[]) => ({ nodes: Object.fromEntries(nodes.map((n) => [String(n.id), n])), connections: {} });

// A track with Macros, an LFO and a Filter at its level, and a Voice Instrument holding an ADSR and an Oscillator.
const voice = node(3, NODE_TYPES.voiceInstrument, { voice: graph(node(10, NODE_TYPES.adsr), node(11, NODE_TYPES.oscillator)) });
const track = { id: 1, graph: graph(node(1, NODE_TYPES.macros), node(2, NODE_TYPES.lfo), node(4, NODE_TYPES.filter), voice) } as unknown as Track;
const filter = track.graph.nodes['4'];
const oscillator = voice.voice!.nodes['11'];

describe('acceptsSource', () => {
  it('takes a source in the same graph', () => {
    expect(acceptsSource(track, { trackId: 1, nodeId: 2, port: 0 }, filter, true)).toBe(true);
    expect(acceptsSource(track, { trackId: 1, nodeId: 10, port: 0 }, oscillator, true)).toBe(true);
  });

  it('refuses a source from another level or track, or a parameter that takes no modulation', () => {
    expect(acceptsSource(track, { trackId: 1, nodeId: 2, port: 0 }, oscillator, true)).toBe(false);
    expect(acceptsSource(track, { trackId: 1, nodeId: 10, port: 0 }, filter, true)).toBe(false);
    expect(acceptsSource(track, { trackId: 2, nodeId: 2, port: 0 }, filter, true)).toBe(false);
    expect(acceptsSource(track, { trackId: 1, nodeId: 2, port: 0 }, filter, false)).toBe(false);
  });

  it('takes a macro knob at any level of its track', () => {
    expect(acceptsSource(track, { trackId: 1, nodeId: 1, knob: 0, port: 0 }, oscillator, true)).toBe(true);
  });
});
