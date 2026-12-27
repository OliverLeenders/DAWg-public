import { NODE_TYPES, type Command, type GraphNode, type PluginNodeStatus, type Project, type Track } from '../bridge/protocol';
import { hasKeyDetector } from '../dock/KeySelector';

// The project graph (docs/design/project-graph.md): a node per track and the routing between them as cables. Main
// outputs go to the group or the master (PG3), sends to returns, sidechain sends to a Sidechain port per keyed node, and
// a track with output tracks has a port for each of them. The layout is computed here, not stored (PG4): columns along
// the flow, sources at the left, then output tracks, groups (inner before outer), returns and the master; rows in the
// mixer's order, each group's members together inside its frame (PG5).

export type CableKind = 'main' | 'send' | 'key' | 'output';

export interface ProjectPort {
  /** The handle's id on the node. */
  handle: string;
  label: string;
}

export interface ProjectNode {
  track: Track;
  x: number;
  y: number;
  height: number;
  /** Left side, top to bottom. */
  inputs: ProjectPort[];
  /** Right side, top to bottom. */
  outputs: ProjectPort[];
  /** Folded groups: how many tracks are folded away inside. */
  folded?: number;
}

export interface ProjectCable {
  id: string;
  kind: CableKind;
  from: number;
  fromHandle: string;
  to: number;
  toHandle: string;
  /** Sends: the level, whether it's before the fader, and whether it's on. */
  levelDb?: number;
  preFader?: boolean;
  active?: boolean;
  /** Cables from tracks folded away, which a folded group bundles into one: how many it stands for. */
  count?: number;
  /** Sends drawn on their own (not bundled): which send it is, on which track, to edit it (PG7). */
  send?: { trackId: number; sendId: number };
}

/** A group's members, with the group's node at the right edge. */
export interface GroupFrame {
  track: Track;
  x: number;
  y: number;
  width: number;
  height: number;
  /** How many groups it is inside. */
  depth: number;
}

export interface ProjectGraph {
  nodes: ProjectNode[];
  cables: ProjectCable[];
  frames: GroupFrame[];
}

/** A node's size: a header, the meter and the chain, then a row per port (on the side with more of them). */
export const NODE_WIDTH = 200;
export const NODE_HEADER = 26;
export const NODE_CONTENT = 40;
export const PORT_ROW = 18;
const NODE_PADDING = 6;
const COLUMN_GAP = 110;
const ROW_GAP = 22;
/** A frame's margin around its members, and the room above them for its name. */
const FRAME_MARGIN = 14;
const FRAME_TITLE = 22;

export const nodeHeight = (inputs: number, outputs: number) =>
  NODE_HEADER + NODE_CONTENT + Math.max(inputs, outputs, 1) * PORT_ROW + NODE_PADDING;

/** Where a port's handle sits, from the node's top. */
export const portY = (index: number) => NODE_HEADER + NODE_CONTENT + index * PORT_ROW + PORT_ROW / 2;

/** The nodes a track has a Sidechain port for: those other tracks send to, and those with a Detector or a sidechain
    bus, which a key can switch, even with none sent yet. Modulation sources' audio triggers show only once keyed. */
function keyedNodes(project: Project, track: Track, statuses: Record<string, PluginNodeStatus>): GraphNode[] {
  const sentTo = new Set<number>();
  for (const source of [...Object.values(project.tracks), ...(project.master ? [project.master] : [])])
    for (const send of Object.values(source.sends ?? {})) if (send.target === track.id && send.targetNode) sentTo.add(send.targetNode);
  return Object.values(track.graph.nodes)
    .filter(
      (node) =>
        sentTo.has(node.id) ||
        hasKeyDetector(node.type) ||
        (node.type === NODE_TYPES.pluginEffect && !!statuses[`${track.id}:${node.id}`]?.hasSidechain),
    )
    .sort((a, b) => a.id - b.id);
}

export function projectGraph(
  project: Project,
  nodeName: (node: GraphNode) => string,
  statuses: Record<string, PluginNodeStatus> = {},
): ProjectGraph {
  const tracks = new Map<number, Track>();
  for (const id of project.trackOrder) {
    const track = project.tracks[String(id)];
    if (track) tracks.set(track.id, track);
  }
  const master = project.master;
  const parentOf = (track: Track) => (track.parent && tracks.get(track.parent)?.kind === 'group' ? track.parent : 0);

  // Output tracks by their source, which then shows a port for each of them instead of Out (MO12).
  const outputTracks = new Map<number, Track[]>();
  for (const track of tracks.values())
    if (track.kind === 'output' && track.source && tracks.has(track.source))
      outputTracks.set(track.source, [...(outputTracks.get(track.source) ?? []), track]);
  for (const list of outputTracks.values()) list.sort((a, b) => Number(!!b.mainOutput) - Number(!!a.mainOutput));

  const members = new Map<number, Track[]>();
  const roots: Track[] = [];
  for (const track of tracks.values()) {
    const parent = parentOf(track);
    if (parent) members.set(parent, [...(members.get(parent) ?? []), track]);
    else roots.push(track);
  }

  // The node a track is drawn as: itself, or the outermost folded group it is inside.
  const shownAs = new Map<number, number>();
  const hide = (group: Track, into: number) => {
    for (const member of members.get(group.id) ?? []) {
      shownAs.set(member.id, into);
      hide(member, into);
    }
  };
  const showFrom = (track: Track) => {
    shownAs.set(track.id, track.id);
    if (track.kind !== 'group') return;
    if (track.folded) hide(track, track.id);
    else for (const member of members.get(track.id) ?? []) showFrom(member);
  };
  for (const track of roots) showFrom(track);
  if (master) shownAs.set(master.id, master.id);
  const hiddenInside = (group: Track) => [...shownAs].filter(([id, into]) => into === group.id && id !== group.id).length;

  // Ports.
  const inputs = new Map<number, ProjectPort[]>();
  const outputs = new Map<number, ProjectPort[]>();
  const all = [...tracks.values(), ...(master ? [master] : [])];
  for (const track of all) {
    if (shownAs.get(track.id) !== track.id) continue;
    const ins: ProjectPort[] = [];
    if (track.kind === 'group' || track.kind === 'return' || track.kind === 'master' || track.kind === 'output') {
      const folded = track.kind === 'group' && track.folded ? hiddenInside(track) : 0;
      ins.push({ handle: 'in', label: folded ? `In · ${folded} track${folded === 1 ? '' : 's'}` : 'In' });
    }
    for (const node of keyedNodes(project, track, statuses)) ins.push({ handle: `key:${node.id}`, label: `${nodeName(node)} sidechain` });
    inputs.set(track.id, ins);

    const outs: ProjectPort[] = [];
    const outTracks = outputTracks.get(track.id);
    if (outTracks) for (const out of outTracks) outs.push({ handle: `out:${out.id}`, label: out.mainOutput ? 'Main' : out.name });
    else if (track.kind !== 'master') {
      outs.push({ handle: 'out', label: 'Out' });
      // Where a new send is dragged from (PG7).
      outs.push({ handle: 'sends', label: 'Sends' });
    }
    outputs.set(track.id, outs);
  }

  // Cables, between the nodes the tracks are drawn as. A folded group's members' cables to inside it disappear; those
  // leaving it are bundled, one cable for those with the same ends.
  const cables = new Map<string, ProjectCable>();
  const addCable = (cable: Omit<ProjectCable, 'id' | 'count' | 'send'>, send?: ProjectCable['send']) => {
    const from = shownAs.get(cable.from);
    const to = shownAs.get(cable.to);
    if (from === undefined || to === undefined || from === to) return;
    const bundled = from !== cable.from || to !== cable.to;
    const fromHandle = from === cable.from ? cable.fromHandle : cable.fromHandle === 'sends' ? 'sends' : 'out';
    const toHandle = to === cable.to ? cable.toHandle : 'in';
    const id = `${cable.kind}:${from}:${fromHandle}>${to}:${toHandle}`;
    const existing = cables.get(id);
    if (existing) {
      existing.count = (existing.count ?? 1) + 1;
      return;
    }
    cables.set(id, { ...cable, id, from, fromHandle, to, toHandle, ...(bundled ? { count: 1 } : send ? { send } : {}) });
  };

  for (const track of all) {
    const outTracks = outputTracks.get(track.id);
    if (outTracks) {
      for (const out of outTracks) addCable({ kind: 'output', from: track.id, fromHandle: `out:${out.id}`, to: out.id, toHandle: 'in' });
    } else if (track.kind !== 'master' && master) {
      const parent = parentOf(track);
      addCable({ kind: 'main', from: track.id, fromHandle: 'out', to: parent || master.id, toHandle: 'in' });
    }
    for (const send of Object.values(track.sends ?? {})) {
      const target = tracks.get(send.target) ?? (master?.id === send.target ? master : undefined);
      if (!target) continue;
      if (send.targetNode && !target.graph.nodes[String(send.targetNode)]) continue;
      if (!send.targetNode && target.kind !== 'return') continue;
      addCable({
        kind: send.targetNode ? 'key' : 'send',
        from: track.id,
        fromHandle: 'sends',
        to: target.id,
        toHandle: send.targetNode ? `key:${send.targetNode}` : 'in',
        levelDb: send.levelDb,
        preFader: send.preFader,
        active: send.active,
      }, { trackId: track.id, sendId: send.id });
    }
  }
  // A Sends port on each node a send leaves from.
  for (const cable of cables.values())
    if (cable.fromHandle === 'sends' && !outputs.get(cable.from)?.some((p) => p.handle === 'sends'))
      outputs.get(cable.from)?.push({ handle: 'sends', label: 'Sends' });
  // Bundled sends keep only what they have in common.
  for (const cable of cables.values())
    if ((cable.count ?? 1) > 1) {
      delete cable.levelDb;
      delete cable.preFader;
      delete cable.send;
    }

  // Columns: sources at 0, an output track one past its source, a group one past its furthest member.
  const column = new Map<number, number>();
  const columnOf = (track: Track): number => {
    const known = column.get(track.id);
    if (known !== undefined) return known;
    let value = 0;
    if (track.kind === 'output' && track.source && tracks.has(track.source)) value = columnOf(tracks.get(track.source)!) + 1;
    else if (track.kind === 'group' && !track.folded) value = 1 + Math.max(0, ...(members.get(track.id) ?? []).filter((m) => m.kind !== 'return').map(columnOf));
    column.set(track.id, value);
    return value;
  };
  let lastColumn = 0;
  for (const track of tracks.values()) if (track.kind !== 'return' && shownAs.get(track.id) === track.id) lastColumn = Math.max(lastColumn, columnOf(track));
  const returns = [...tracks.values()].filter((t) => t.kind === 'return' && shownAs.get(t.id) === t.id);
  const returnColumn = lastColumn + 1;
  const masterColumn = returnColumn + (returns.length > 0 ? 1 : 0);
  const xOf = (col: number) => col * (NODE_WIDTH + COLUMN_GAP);

  // Rows: the mixer's order, depth first, members before their group.
  const nodes: ProjectNode[] = [];
  const frames: GroupFrame[] = [];
  const make = (track: Track, x: number, y: number): ProjectNode => {
    const ins = inputs.get(track.id) ?? [];
    const outs = outputs.get(track.id) ?? [];
    const node: ProjectNode = { track, x, y, height: nodeHeight(ins.length, outs.length), inputs: ins, outputs: outs };
    if (track.kind === 'group' && track.folded) node.folded = hiddenInside(track);
    return node;
  };
  let cursor = 0;
  // Returns the vertical span of what it placed.
  const place = (track: Track, depth: number): { top: number; bottom: number; left: number; right: number } => {
    const x = xOf(columnOf(track));
    const inside = track.kind === 'group' && !track.folded ? (members.get(track.id) ?? []).filter((m) => m.kind !== 'return') : [];
    if (inside.length === 0) {
      const node = make(track, x, cursor);
      nodes.push(node);
      cursor += node.height + ROW_GAP;
      return { top: node.y, bottom: node.y + node.height, left: x, right: x + NODE_WIDTH };
    }
    cursor += FRAME_TITLE;
    const spans = inside.map((member) => place(member, depth + 1));
    const top = Math.min(...spans.map((s) => s.top));
    const bottom = Math.max(...spans.map((s) => s.bottom));
    const node = make(track, x, 0);
    node.y = Math.max(top, (top + bottom) / 2 - node.height / 2);
    nodes.push(node);
    const span = { top, bottom: Math.max(bottom, node.y + node.height), left: Math.min(...spans.map((s) => s.left)), right: x + NODE_WIDTH };
    const frame: GroupFrame = {
      track,
      x: span.left - FRAME_MARGIN,
      y: span.top - FRAME_TITLE,
      width: span.right - span.left + 2 * FRAME_MARGIN,
      height: span.bottom - span.top + FRAME_TITLE + FRAME_MARGIN,
      depth,
    };
    frames.push(frame);
    cursor = Math.max(cursor, span.bottom + ROW_GAP) + FRAME_MARGIN;
    return { top: frame.y, bottom: frame.y + frame.height, left: frame.x, right: frame.x + frame.width };
  };
  for (const track of roots) if (track.kind !== 'return') place(track, 0);
  const height = Math.max(cursor - ROW_GAP, 0);

  let returnY = 0;
  for (const track of returns) {
    const node = make(track, xOf(returnColumn), returnY);
    nodes.push(node);
    returnY += node.height + ROW_GAP;
  }
  if (master) {
    const node = make(master, xOf(masterColumn), 0);
    node.y = Math.max(0, Math.round(Math.max(height, returnY - ROW_GAP) / 2 - node.height / 2));
    nodes.push(node);
  }

  // Outer frames first, so inner ones draw over them.
  frames.sort((a, b) => a.depth - b.depth);
  return { nodes, cables: [...cables.values()], frames };
}

/** Whether two values are the same by content, except that tracks count by identity: an edit makes new ones. */
function alike(a: unknown, b: unknown, key = ''): boolean {
  if (Object.is(a, b)) return true;
  if (key === 'track' || typeof a !== 'object' || typeof b !== 'object' || !a || !b) return false;
  const [x, y] = [a as Record<string, unknown>, b as Record<string, unknown>];
  const keys = Object.keys(x);
  return keys.length === Object.keys(y).length && keys.every((k) => k in y && alike(x[k], y[k], k));
}

/** `next` with every node, cable and frame that didn't change taken from `previous`, and `previous` itself when none
    did, so that only what changed renders again. */
export function keepUnchanged(previous: ProjectGraph | null, next: ProjectGraph): ProjectGraph {
  if (!previous) return next;
  const keep = <T>(before: T[], after: T[], id: (item: T) => unknown): T[] => {
    const known = new Map(before.map((item) => [id(item), item]));
    const kept = after.map((item) => {
      const old = known.get(id(item));
      return old !== undefined && alike(old, item) ? old : item;
    });
    return kept.length === before.length && kept.every((item, i) => item === before[i]) ? before : kept;
  };
  const nodes = keep(previous.nodes, next.nodes, (n) => n.track.id);
  const cables = keep(previous.cables, next.cables, (c) => c.id);
  const frames = keep(previous.frames, next.frames, (f) => f.track.id);
  if (nodes === previous.nodes && cables === previous.cables && frames === previous.frames) return previous;
  return { nodes, cables, frames };
}

/** The tracks a node's sound comes from and goes to, along the cables, with the cables between them: what hovering
    or selecting it lights (PG8). */
export function flowThrough(cables: ProjectCable[], id: number): { nodes: Set<number>; cables: Set<string> } {
  const nodes = new Set([id]);
  const lit = new Set<string>();
  const walk = (from: number, forward: boolean) => {
    for (const cable of cables) {
      const [here, there] = forward ? [cable.from, cable.to] : [cable.to, cable.from];
      if (here !== from || lit.has(cable.id)) continue;
      lit.add(cable.id);
      if (!nodes.has(there)) {
        nodes.add(there);
        walk(there, forward);
      }
    }
  };
  walk(id, true);
  walk(id, false);
  return { nodes, cables: lit };
}

/** A short line of a track's inserts, for its node: "EQ · Comp · Delay", cut off with a count (PG2). */
export function chainLine(names: string[], max = 3): string {
  if (names.length === 0) return '';
  const shown = names.slice(0, max).join(' · ');
  return names.length > max ? `${shown} +${names.length - max}` : shown;
}

/** One end of a cable being drawn: a track's node and the port's handle. */
export interface PortEnd {
  track: number;
  handle: string;
}

/** What drawing a cable from one port to another does (PG7): the command, or why it can't. Only these: Sends to a
    return's In or to a Sidechain port adds a send; Out to a group's In moves the track into the group, and to the
    master's In takes it out of its groups. */
export function routeDrop(project: Project, from: PortEnd, to: PortEnd): { command: Command } | { refused: string } {
  const track = (id: number) => (project.master?.id === id ? project.master : project.tracks[String(id)]);
  const source = track(from.track);
  const target = track(to.track);
  if (!source || !target) return { refused: 'That track is gone' };

  if (from.handle === 'sends') {
    if (source.id === target.id) return { refused: 'A track keys its own nodes in its graph, not through a send' };
    const sends = Object.values(source.sends ?? {});
    if (to.handle === 'in') {
      if (target.kind !== 'return') return { refused: 'Sends go to a return, or to a Sidechain port' };
      if (sends.some((s) => s.target === target.id && !s.targetNode)) return { refused: `${source.name} already sends to ${target.name}` };
      return { command: { command: 'addSend', args: { trackId: source.id, target: target.id } } };
    }
    const key = /^key:(\d+)$/.exec(to.handle);
    if (key) {
      const targetNode = Number(key[1]);
      if (sends.some((s) => s.target === target.id && s.targetNode === targetNode)) return { refused: `${source.name} already keys that` };
      return { command: { command: 'addSend', args: { trackId: source.id, target: target.id, targetNode } } };
    }
    return { refused: 'Sends go to a return, or to a Sidechain port' };
  }

  if (from.handle === 'out') {
    if (to.handle !== 'in' || (target.kind !== 'group' && target.kind !== 'master'))
      return { refused: "A track's output goes to a group or the master" };
    if (source.kind === 'return') return { refused: 'Returns go to the master' };
    const parent = target.kind === 'master' ? 0 : target.id;
    const current = source.parent && project.tracks[String(source.parent)]?.kind === 'group' ? source.parent : 0;
    if (parent === current) return { refused: `${source.name} already goes there` };
    for (let at: Track | undefined = target; at; at = at.parent ? project.tracks[String(at.parent)] : undefined)
      if (at.id === source.id) return { refused: 'A group can\'t go inside itself' };
    return { command: { command: 'moveTracks', args: { ids: [source.id], parent } } };
  }

  return { refused: "An output track plays its Output to track node: change that in the track's graph" };
}
