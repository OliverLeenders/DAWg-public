import type { GraphNode, TrackGraph } from '../bridge/protocol';
import { GRID } from './grid';
import type { Box } from './insertNode';

// Nodes that cover one another are pushed apart: a node that has grown, as the
// Oscillator does when a control of its is shown on it, would otherwise sit on the node
// below it. Only an edit starts this, never looking at a graph (GrowthWatch). Boxes are along the signal: x runs with it, y across it.

/** The gap kept between a node and the one it is pushed below. */
export const OVERLAP_GAP = GRID;

/**
 * Where nodes go so that none covers another: from the top, each node that covers one above it (or one already moved)
 * moves straight down, past it and a gap, by whole grid steps so its ports stay on the grid. Nodes clear of the
 * others stay where they are. Returns the moved nodes' new positions by id.
 */
export function clearOverlaps(boxes: Map<number, Box>, gap = OVERLAP_GAP): Map<number, { x: number; y: number }> {
  const order = [...boxes].sort(([a, p], [b, q]) => p.y - q.y || p.x - q.x || a - b);
  const placed: Box[] = [];
  const moves = new Map<number, { x: number; y: number }>();

  for (const [id, box] of order) {
    const at = { ...box };
    for (let hit = covered(at, placed); hit; hit = covered(at, placed)) {
      at.y += Math.ceil((hit.y + hit.height + gap - at.y) / GRID) * GRID;
    }
    if (at.y !== box.y) moves.set(id, { x: at.x, y: at.y });
    placed.push(at);
  }
  return moves;
}

/** The first of `others` that `box` covers some of. */
function covered(box: Box, others: Box[]): Box | undefined {
  return others.find(
    (o) => box.x < o.x + o.width && o.x < box.x + box.width && box.y < o.y + o.height && o.y < box.y + box.height,
  );
}

/** How long after an edit a node may grow because of it: a script compiles, or a plugin's ports arrive. */
const EDIT_MS = 5000;

const sameNode = (a: GraphNode, b: GraphNode) =>
  a === b || JSON.stringify({ ...a, x: 0, y: 0 }) === JSON.stringify({ ...b, x: 0, y: 0 });

/** What is plugged into a node, by which it shows its ports. */
const cablesOf = (graph: TrackGraph, id: number) =>
  Object.values(graph.connections)
    .filter((c) => c.fromNode === id || c.toNode === id)
    .map((c) => `${c.fromNode}:${c.fromPort}>${c.toNode}:${c.toPort}`)
    .sort()
    .join();

/**
 * Tells a node that has grown because the project was edited from one that measures differently because of how the graph
 * is looked at (opened, zoomed, turned round), which must not change the project.
 */
export class GrowthWatch {
  private graph: TrackGraph | null = null;
  private sizes = new Map<number, { width: number; height: number }>();
  private edited = new Map<number, number>();

  /** The graph as it is now. `opened` says that the project has just been opened, so that nothing in it is an edit. */
  follow(graph: TrackGraph, opened: boolean, now: number) {
    const before = this.graph;
    this.graph = graph;
    if (opened) this.edited.clear();
    if (!before || opened || before === graph) return;
    const gone = Object.values(before.nodes).filter((n) => !graph.nodes[String(n.id)]);
    for (const node of Object.values(graph.nodes)) {
      const old = before.nodes[String(node.id)];
      // One that has taken another's place has grown if it is larger than that.
      const replaced = old ? undefined : gone.find((n) => n.x === node.x && n.y === node.y);
      const size = replaced && this.sizes.get(replaced.id);
      if (size) this.sizes.set(node.id, size);
      if (!old || !sameNode(old, node) || (before.connections !== graph.connections && cablesOf(before, node.id) !== cablesOf(graph, node.id)))
        this.edited.set(node.id, now);
    }
  }

  /** The nodes' sizes as they are now: whether one just edited has grown since the last ones. */
  measure(sizes: Map<number, { width: number; height: number }>, now: number): boolean {
    const before = this.sizes;
    this.sizes = sizes;
    return [...sizes].some(([id, { width, height }]) => {
      const old = before.get(id);
      const at = this.edited.get(id);
      return !!old && at !== undefined && now - at < EDIT_MS && (width > old.width || height > old.height);
    });
  }

  /** The graph is drawn another way: what grows by that is no edit's doing. */
  forget() {
    this.edited.clear();
  }
}
