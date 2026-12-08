import { NODE_TYPES, type GraphNode, type NodeTypeInfo } from '../bridge/protocol';

// A cable from Note Expression's Pitch to a modulation slot is, nearly always, the note's pitch for an oscillator or a
// sampler to play at: the slot targets the node's Pitch parameter at full depth, as the voice graph's template wires it
// (docs/design/phase12-voice-scope.md).

/** Note Expression's Pitch output. */
export const NOTE_PITCH = 0;

/** The modulation a slot gets from a new cable: Pitch at full depth for Note Expression's Pitch going into an empty slot
    of a node with a modulatable Pitch parameter; otherwise none, and the slot is left as it is. */
export function keytrackSlot(
  from: GraphNode | undefined,
  fromPort: number,
  to: GraphNode | undefined,
  toPort: number,
  toInfo: NodeTypeInfo | undefined,
): { param: string; depth: number } | undefined {
  if (from?.type !== NODE_TYPES.noteExpression || fromPort !== NOTE_PITCH || !to || !toInfo) return undefined;
  if (toInfo.inputs[toPort]?.type !== 'modulation') return undefined;
  if (!toInfo.params.some((p) => p.id === 'pitch' && p.modulatable)) return undefined;
  if (to.modulations?.[String(toPort)]?.param) return undefined;
  return { param: 'pitch', depth: 1 };
}
