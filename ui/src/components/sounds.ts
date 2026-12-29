import type { GraphNode, SavedComponent, Track } from '../bridge/protocol';
import { nodesWithin } from '../graph/voice';
import { intoShelves } from './addFolders';
import { componentItems, type Item } from './PluginPicker';

// Stepping through the sounds (docs/design/sound-library.md, SL6): which one a track's instrument is, and what comes
// before and after it.

/** Every sound in the order of the menu's Sounds folder: the stock ones by category, then the user's instruments. */
export const soundsInOrder = (saved: SavedComponent[]): Item[] =>
  intoShelves(componentItems(saved, 'instrument')).flatMap((shelf) => shelf.items);

/**
 * The sound an instrument is, by its name, or -1. A project holds a copy that doesn't say where it's from, so of two with the same
 * name it is the one picked last (`picked`, an item's key), or else the first.
 */
export function soundIndex(sounds: Item[], instrument: GraphNode, picked?: string): number {
  if (!instrument.component) return -1;
  const { name } = instrument.component;
  const last = sounds.findIndex((s) => s.key === picked && s.name === name);
  return last >= 0 ? last : sounds.findIndex((s) => s.name === name);
}

/** The sound a step before (-1) or after (1): on past the end of its category, and round from the last to the first. */
export const steppedSound = (sounds: Item[], index: number, by: -1 | 1): Item | undefined =>
  index < 0 || sounds.length < 2 ? undefined : sounds[(index + by + sounds.length) % sounds.length];

/** How many of a track's automation lanes belong to a node or something inside it: they go when it is replaced. */
export function lanesOn(track: Track, node: GraphNode): number {
  const ids = new Set<number>();
  const collect = (n: GraphNode) => {
    ids.add(n.id);
    Object.values(nodesWithin(n)?.nodes ?? {}).forEach(collect);
  };
  collect(node);
  return Object.values(track.automation).filter((lane) => (lane.kind === 'node' || lane.kind === 'plugin') && ids.has(lane.nodeId)).length;
}
