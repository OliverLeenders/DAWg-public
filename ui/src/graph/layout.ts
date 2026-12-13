import ELK, { type ElkExtendedEdge, type ElkNode, type ElkPort } from 'elkjs/lib/elk.bundled.js';
import type { Connection, TrackGraph } from '../bridge/protocol';
import { feedbackChips, isLoopBack } from './validate';

// The graph view's Layout button: ELK's layered layout (the Sugiyama method), run only when asked for. It reserves a lane for each
// long cable and orders the columns to reduce crossings, and it knows where each node's ports are. Its cable routes become the
// cables' bends (docs/design/graph-grid-and-cables.md, G7). Only the signal path (audio and notes) sets the columns: the
// modulation sources go in a band of their own beside it, so a modulated node keeps the column of the nodes in parallel
// with it (G10).

export interface Point {
  x: number;
  y: number;
}

export type Side = 'left' | 'right' | 'top' | 'bottom';

/** A node as it's drawn: its size, and where its ports are, from its top left corner. */
export interface MeasuredNode {
  id: number;
  width: number;
  height: number;
  ports: Array<{ handle: string; side: Side; x: number; y: number }>;
}

export interface GraphLayout {
  positions: Map<number, Point>;
  /** The bends of each cable, by cable id, without its two ends. */
  routes: Map<string, Point[]>;
}

export const cableId = (c: Connection) => `${c.fromNode}:${c.fromPort}>${c.toNode}:${c.toPort}`;

const ELK_SIDE: Record<Side, string> = { left: 'WEST', right: 'EAST', top: 'NORTH', bottom: 'SOUTH' };
const MARGIN = 80;
/** Between the modulation band and the signal path, across the flow. */
export const BAND_GAP = 70;
/** Between a modulation source and the first node it modulates, along the flow. */
const BAND_LEAD = 50;
/** Between two of the band's groups, along the flow. */
const BAND_SPACING = 50;

const portId = (node: number, handle: string) => `${node}/${handle}`;

/** The nodes in signal order, with the way back of each loop left out, so that ELK takes those cables as the ones going backwards. */
export function signalOrder(graph: TrackGraph): number[] {
  const ids = Object.values(graph.nodes).map((n) => n.id).sort((a, b) => a - b);
  const forward = Object.values(graph.connections).filter((c) => !isLoopBack(graph, c));
  const waiting = new Map(ids.map((id) => [id, forward.filter((c) => c.toNode === id).length]));
  const order: number[] = [];

  while (order.length < ids.length) {
    const next = ids.find((id) => waiting.get(id) === 0) ?? ids.find((id) => !order.includes(id))!;
    waiting.set(next, -1);
    order.push(next);
    for (const c of forward) if (c.fromNode === next) waiting.set(c.toNode, (waiting.get(c.toNode) ?? 0) - 1);
  }

  return order;
}

/** What ELK is given. A Feedback chip isn't a node to it: the cable through it is one cable, which goes backwards. */
export function elkGraph(graph: TrackGraph, measured: MeasuredNode[], vertical: boolean): ElkNode {
  const chips = feedbackChips(graph);
  const byId = new Map(measured.map((m) => [m.id, m]));
  const children: ElkNode[] = [];

  for (const id of signalOrder(graph)) {
    const node = byId.get(id);
    if (!node || chips.has(id)) continue;
    const ports: ElkPort[] = node.ports.map((p) => ({
      id: portId(id, p.handle),
      x: p.x,
      y: p.y,
      width: 0,
      height: 0,
      layoutOptions: { 'elk.port.side': ELK_SIDE[p.side] },
    }));
    // Each node starts its column at the column's start, whatever its size, so nodes in parallel line up.
    children.push({
      id: String(id),
      width: node.width,
      height: node.height,
      ports,
      layoutOptions: { 'elk.portConstraints': 'FIXED_POS', 'elk.alignment': vertical ? 'TOP' : 'LEFT' },
    });
  }

  const edge = (id: string, from: Connection, to: Connection): ElkExtendedEdge => ({
    id,
    sources: [portId(from.fromNode, `out-${from.fromPort}`)],
    targets: [portId(to.toNode, `in-${to.toPort}`)],
  });
  const edges: ElkExtendedEdge[] = [];

  for (const c of Object.values(graph.connections)) {
    if (!chips.has(c.fromNode) && !chips.has(c.toNode)) edges.push(edge(cableId(c), c, c));
  }

  for (const [id, chip] of chips) edges.push(edge(`chip:${id}`, chip.into, chip.out));

  return {
    id: 'graph',
    children,
    edges,
    layoutOptions: {
      'elk.algorithm': 'layered',
      'elk.direction': vertical ? 'DOWN' : 'RIGHT',
      'elk.edgeRouting': 'ORTHOGONAL',
      'elk.layered.feedbackEdges': 'true',
      'elk.layered.cycleBreaking.strategy': 'MODEL_ORDER',
      'elk.layered.considerModelOrder.strategy': 'NODES_AND_EDGES',
      'elk.layered.nodePlacement.strategy': 'NETWORK_SIMPLEX',
      'elk.layered.spacing.nodeNodeBetweenLayers': '70',
      'elk.layered.spacing.edgeNodeBetweenLayers': '24',
      'elk.spacing.nodeNode': '50',
      'elk.spacing.edgeNode': '24',
      'elk.spacing.edgeEdge': '14',
    },
  };
}

const pointsOf = (edge: ElkExtendedEdge): Point[] =>
  (edge.sections ?? []).flatMap((s) => [s.startPoint, ...(s.bendPoints ?? []), s.endPoint]);

/** Where on a route a chip sits: the middle of its longest stretch, preferring one that runs against the signal. */
export function chipSpot(route: Point[], vertical: boolean): { at: Point; segment: number } {
  let best = { at: route[0] ?? { x: 0, y: 0 }, segment: 0 };
  let score = -1;

  for (let i = 0; i + 1 < route.length; i++) {
    const [a, b] = [route[i], route[i + 1]];
    const along = vertical ? a.y - b.y : a.x - b.x;
    const length = Math.abs(a.x - b.x) + Math.abs(a.y - b.y);
    const value = along > 0 ? length * 4 : length;
    if (value > score) {
      score = value;
      best = { at: { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 }, segment: i };
    }
  }

  return best;
}

/** The side of a chip its input is on: towards the node feeding it, with its output on the other side, along whichever way the two nodes
    it sits between are further apart. So it reads the right way round wherever those nodes are. */
export function chipFacing(from: Point | undefined, to: Point | undefined, vertical: boolean): Side {
  const [dx, dy] = from && to ? [from.x - to.x, from.y - to.y] : vertical ? [0, 1] : [1, 0];
  if (Math.abs(dx) >= Math.abs(dy) && dx !== 0) return dx > 0 ? 'right' : 'left';
  return dy >= 0 ? 'bottom' : 'top';
}

/** The part of a graph with the given nodes and the cables among them. */
export function subgraph(graph: TrackGraph, keep: (id: number) => boolean): TrackGraph {
  const nodes = Object.fromEntries(Object.entries(graph.nodes).filter(([, n]) => keep(n.id)));
  const connections = Object.fromEntries(Object.entries(graph.connections).filter(([, c]) => keep(c.fromNode) && keep(c.toNode)));
  return { ...graph, nodes, connections };
}

/** ELK's layout of a graph, with its positions and routes from ELK's own origin. */
async function layered(graph: TrackGraph, measured: MeasuredNode[], vertical: boolean): Promise<GraphLayout> {
  const result = await new ELK().layout(elkGraph(graph, measured, vertical));
  const positions = new Map<number, Point>();
  const routes = new Map<string, Point[]>();
  const byId = new Map(measured.map((m) => [m.id, m]));

  for (const child of result.children ?? []) positions.set(Number(child.id), { x: child.x ?? 0, y: child.y ?? 0 });

  const chips = feedbackChips(graph);

  for (const edge of (result.edges ?? []) as ElkExtendedEdge[]) {
    const route = pointsOf(edge);

    if (!edge.id.startsWith('chip:')) {
      routes.set(edge.id, route.slice(1, -1));
      continue;
    }

    // The cable through a chip: the chip sits on it, and it becomes the two cables it stands for.
    const id = Number(edge.id.slice('chip:'.length));
    const chip = chips.get(id)!;
    const spot = chipSpot(route, vertical);
    const size = byId.get(id) ?? { width: 0, height: 0 };
    positions.set(id, { x: spot.at.x - size.width / 2, y: spot.at.y - size.height / 2 });
    routes.set(cableId(chip.into), route.slice(1, spot.segment + 1));
    routes.set(cableId(chip.out), route.slice(spot.segment + 1, -1));
  }

  return { positions, routes };
}

/** Moves a layout's positions and routes by an offset, in place. */
function shift(layout: GraphLayout, dx: number, dy: number) {
  for (const [id, at] of layout.positions) layout.positions.set(id, { x: at.x + dx, y: at.y + dy });
  for (const [id, route] of layout.routes) layout.routes.set(id, route.map((p) => ({ x: p.x + dx, y: p.y + dy })));
}

/** The groups of band nodes joined by cables among themselves (an LFO into a Slew, say), each in signal order. */
export function bandGroups(graph: TrackGraph, band: Set<number>): number[][] {
  const group = new Map<number, number>([...band].map((id) => [id, id]));
  const root = (id: number): number => (group.get(id) === id ? id : root(group.get(id)!));
  for (const c of Object.values(graph.connections))
    if (band.has(c.fromNode) && band.has(c.toNode)) group.set(root(c.fromNode), root(c.toNode));
  const groups = new Map<number, number[]>();
  for (const id of signalOrder(graph)) if (band.has(id)) groups.set(root(id), [...(groups.get(root(id)) ?? []), id]);
  return [...groups.values()];
}

/**
 * Runs the layout. The signal path is laid out on its own, so only audio and notes cables decide which column a node
 * is in. Nodes for which `inBand` holds (the modulation sources) are laid out in their groups and put in a band
 * before the signal path across the flow (above it left to right, left of it top to bottom), each group just ahead
 * of the first node it modulates and the band's groups kept apart in order. Cables between the band and the signal
 * path get no route: the graph's own router draws them, around the nodes. Everything comes back shifted to a margin
 * from the origin.
 */
export async function layoutGraph(
  graph: TrackGraph,
  measured: MeasuredNode[],
  vertical: boolean,
  inBand: (id: number) => boolean = () => false,
): Promise<GraphLayout> {
  const band = new Set(Object.values(graph.nodes).map((n) => n.id).filter(inBand));
  const signal = subgraph(graph, (id) => !band.has(id));
  const layout =
    Object.keys(signal.nodes).length > 0 ? await layered(signal, measured, vertical) : { positions: new Map<number, Point>(), routes: new Map<string, Point[]>() };

  if (band.size > 0) {
    // Along and across the flow, so the same code places the band for either direction.
    const along = (p: Point) => (vertical ? p.y : p.x);
    const across = (p: Point) => (vertical ? p.x : p.y);
    const point = (a: number, c: number): Point => (vertical ? { x: c, y: a } : { x: a, y: c });
    const size = new Map(measured.map((m) => [m.id, vertical ? { along: m.height, across: m.width } : { along: m.width, across: m.height }]));
    const signalTop = Math.min(0, ...[...layout.positions.values()].map(across));

    const placed = await Promise.all(
      bandGroups(graph, band).map(async (ids) => {
        const own = await layered(subgraph(graph, (id) => ids.includes(id)), measured, vertical);
        const starts = ids.map((id) => along(own.positions.get(id)!));
        const start = Math.min(...starts);
        const end = Math.max(...ids.map((id) => along(own.positions.get(id)!) + (size.get(id)?.along ?? 0)));
        const top = Math.min(...ids.map((id) => across(own.positions.get(id)!)));
        const bottom = Math.max(...ids.map((id) => across(own.positions.get(id)!) + (size.get(id)?.across ?? 0)));
        // Where it would like to end: a little ahead of the first node it modulates in the signal path.
        const targets = Object.values(graph.connections)
          .filter((c) => ids.includes(c.fromNode) && layout.positions.has(c.toNode))
          .map((c) => along(layout.positions.get(c.toNode)!));
        const wanted = targets.length > 0 ? Math.min(...targets) - BAND_LEAD - (end - start) : null;
        return { own, start, length: end - start, top, depth: bottom - top, wanted };
      }),
    );

    // In the order they'd like, each after the one before it; the ones that modulate nothing in the path come last.
    placed.sort((a, b) => (a.wanted ?? Infinity) - (b.wanted ?? Infinity));
    let next = Math.min(0, ...placed.flatMap((p) => (p.wanted === null ? [] : [p.wanted])));
    for (const p of placed) {
      const at = Math.max(p.wanted ?? next, next);
      // Each group sits on the band's edge nearest the signal path, so its cables down are short.
      const shifted = point(at - p.start, signalTop - BAND_GAP - p.depth - p.top);
      shift(p.own, shifted.x, shifted.y);
      for (const [id, position] of p.own.positions) layout.positions.set(id, position);
      for (const [id, route] of p.own.routes) layout.routes.set(id, route);
      next = at + p.length + BAND_SPACING;
    }
  }

  // Everything from the margin: the band, before the signal path, moves it along.
  const points = [...layout.positions.values()];
  shift(layout, MARGIN - Math.min(0, ...points.map((p) => p.x)), MARGIN - Math.min(0, ...points.map((p) => p.y)));
  return layout;
}

/** A cable's path through its bends, with rounded corners. */
export function routedPath(from: Point, bends: Point[], to: Point, radius = 8): string {
  const points = [from, ...bends, to];
  let path = `M ${from.x} ${from.y}`;

  for (let i = 1; i + 1 < points.length; i++) {
    const [a, b, c] = [points[i - 1], points[i], points[i + 1]];
    const before = Math.hypot(b.x - a.x, b.y - a.y);
    const after = Math.hypot(c.x - b.x, c.y - b.y);
    const r = Math.min(radius, before / 2, after / 2);
    if (r <= 0) continue;
    const start = { x: b.x + ((a.x - b.x) * r) / before, y: b.y + ((a.y - b.y) * r) / before };
    const end = { x: b.x + ((c.x - b.x) * r) / after, y: b.y + ((c.y - b.y) * r) / after };
    path += ` L ${start.x} ${start.y} Q ${b.x} ${b.y} ${end.x} ${end.y}`;
  }

  return `${path} L ${to.x} ${to.y}`;
}
