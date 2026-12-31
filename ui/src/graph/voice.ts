import { NODE_TYPES, type GraphNode, type NodeTypeInfo, type Track, type TrackGraph } from '../bridge/protocol';
import { nodeName } from '../components/chain';
import { padName, padsOf } from '../dock/drumSynth';
import { ui } from '../store/uiStore';

// The scopes of the graph view (docs/design/phase12-voice-scope.md; component-nodes.md, N7): a Voice Instrument's voice graph or what's
// in a component, nested in its node, at any depth. Node ids are unique in the project, so a node is found by id.

/** Node types that can't run per voice (V6), mirroring nodetype::allowedInVoiceGraph in engine/include/dawg/NodeRegistry.h. */
const TRACK_ONLY = new Set<string>([
  NODE_TYPES.pluginInstrument,
  NODE_TYPES.pluginEffect,
  NODE_TYPES.sequencer,
  NODE_TYPES.audioPlayer,
  NODE_TYPES.mixInput,
  NODE_TYPES.trackOutput,
  NODE_TYPES.mpeSynth,
  NODE_TYPES.sampler,
  NODE_TYPES.drumSynth,
  NODE_TYPES.voiceInstrument,
  NODE_TYPES.spectrogram,
]);

/** Whether a node of this type may be added to a voice graph. */
export const allowedInVoiceGraph = (type: string) => !TRACK_ONLY.has(type);

/** The graph a node holds: a Voice Instrument's voice graph, or what's in a component. */
export const heldGraph = (node: GraphNode | undefined): TrackGraph | undefined => node?.voice ?? node?.component?.graph;

/** The nodes inside a node: those of the graph it holds, or a Drum Synth's pads' Voice Instruments, which aren't a graph to show
    (docs/design/drum-synth.md, DR17). */
export const nodesWithin = (node: GraphNode | undefined): TrackGraph | undefined => heldGraph(node) ?? node?.padVoices;

/** The nodes holding a node, outermost first, or undefined when it's nowhere. Empty when it's in the track's graph. */
export function ownerChain(track: Track, nodeId: number): GraphNode[] | undefined {
  const search = (graph: TrackGraph): GraphNode[] | undefined => {
    if (graph.nodes[String(nodeId)]) return [];
    for (const owner of Object.values(graph.nodes)) {
      const inner = nodesWithin(owner);
      const found = inner && search(inner);
      if (found) return [owner, ...found];
    }
    return undefined;
  };
  return search(track.graph);
}

/** The Voice Instrument or component whose graph directly holds a node, or undefined when it's in the track's graph or nowhere. */
export function ownerOf(track: Track, nodeId: number): GraphNode | undefined {
  return ownerChain(track, nodeId)?.at(-1);
}

/** A node at any depth. */
export function findNode(track: Track, nodeId: number): GraphNode | undefined {
  const search = (graph: TrackGraph): GraphNode | undefined => {
    if (graph.nodes[String(nodeId)]) return graph.nodes[String(nodeId)];
    for (const owner of Object.values(graph.nodes)) {
      const inner = nodesWithin(owner);
      const found = inner && search(inner);
      if (found) return found;
    }
    return undefined;
  };
  return search(track.graph);
}

/** The graph a scope shows: what a node holds, or the track's graph. Undefined when the node is gone. */
export function graphOf(track: Track, ownerId: number | undefined): TrackGraph | undefined {
  return ownerId === undefined ? track.graph : heldGraph(findNode(track, ownerId));
}

/** The level a view shows of a track: the node whose graph `scope` names, or undefined for the track's own graph. Also
    undefined when that node is gone (replaced or undone while its graph was open), so every view falls back to the
    track together instead of adding to a graph that isn't there. */
export function levelOf(track: Track | null | undefined, scope: { trackId: number; nodeId: number } | null): number | undefined {
  if (!track || !scope || scope.trackId !== track.id) return undefined;
  return graphOf(track, scope.nodeId) ? scope.nodeId : undefined;
}

/** Whether what a node holds runs per voice: it's a Voice Instrument, or inside one. */
export function runsPerVoice(track: Track, ownerId: number | undefined): boolean {
  if (ownerId === undefined) return false;
  const chain = [...(ownerChain(track, ownerId) ?? []), findNode(track, ownerId)];
  return chain.some((node) => node?.type === NODE_TYPES.voiceInstrument);
}

/** The component a node's parameters can be shown on: the one directly holding it (docs/design/component-nodes.md, N6). */
export function componentHolding(track: Track, nodeId: number): GraphNode | undefined {
  const owner = ownerOf(track, nodeId);
  return owner?.component ? owner : undefined;
}

/** The name of a step on the way down to a graph: a pad's for a Voice Instrument that is a Drum Synth pad's graph, else the node's. */
export function scopeName(path: GraphNode[], index: number, types?: Record<string, NodeTypeInfo>): string {
  const node = path[index];
  const holder = path[index - 1];
  const pad = holder?.type === NODE_TYPES.drumSynth ? padsOf(holder).find((p) => p.voice === node.id) : undefined;
  return pad ? padName(pad) : nodeName(node, types);
}

/** Shows the graph a node holds, or for a Drum Synth, which has none of its own, the graph it is in with the Drum Synth selected. */
export function showScope(track: Track, node: GraphNode) {
  if (heldGraph(node)) {
    ui.enterGraph(track.id, node.id);
    return;
  }
  ui.leaveGraph(ownerOf(track, node.id)?.id);
  ui.selectNode({ trackId: track.id, nodeId: node.id });
}
