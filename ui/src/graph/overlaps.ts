import { GRID } from './grid';
import type { Box } from './insertNode';

// Nodes that cover one another are pushed apart: a node that has grown, as the
// Oscillator did when it took controls of its own, or one of a project saved before, would otherwise sit on the node
// below it. Boxes are along the signal: x runs with it, y across it.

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
