import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode, type Project, type Send, type Track } from '../bridge/protocol';
import { chainLine, flowThrough, keepUnchanged, NODE_WIDTH, projectGraph, routeDrop } from './projectGraph';

const track = (id: number, kind: Track['kind'], parent = 0, more: Partial<Track> = {}): Track =>
  ({ id, name: `T${id}`, kind, parent, folded: false, sends: {}, clips: {}, graph: { nodes: {}, connections: {} }, ...more }) as unknown as Track;

const send = (id: number, target: number, more: Partial<Send> = {}): Send => ({
  id,
  target,
  targetNode: 0,
  levelDb: -12,
  preFader: false,
  active: true,
  ...more,
});

const node = (id: number, type: string): GraphNode => ({ id, type }) as unknown as GraphNode;

function project(tracks: Track[]): Project {
  return {
    trackOrder: tracks.map((t) => t.id),
    tracks: Object.fromEntries(tracks.map((t) => [String(t.id), t])),
    master: track(9, 'master'),
  } as unknown as Project;
}

const name = (n: GraphNode) => (n.type === NODE_TYPES.compressor ? 'Compressor' : n.type === NODE_TYPES.gate ? 'Gate' : n.type);
const ends = (graph: ReturnType<typeof projectGraph>) =>
  graph.cables.map((c) => `${c.kind} ${c.from}:${c.fromHandle}>${c.to}:${c.toHandle}${c.count ? ` x${c.count}` : ''}`).sort();
const byId = (graph: ReturnType<typeof projectGraph>, id: number) => graph.nodes.find((n) => n.track.id === id)!;

describe('keepUnchanged', () => {
  it('keeps what an edit leaves alone, and all of it when nothing changed', () => {
    const [one, two, bus] = [track(1, 'instrument', 0, { sends: { '7': send(7, 3) } }), track(2, 'audio'), track(3, 'return')];
    const before = projectGraph(project([one, two, bus]), name);
    const master = before.nodes.find((n) => n.track.id === 9)!.track;
    const again = (tracks: Track[]) => projectGraph({ ...project(tracks), master } as Project, name);
    expect(keepUnchanged(null, before)).toBe(before);
    expect(keepUnchanged(before, again([one, two, bus]))).toBe(before);

    // A send's level: its track's node and its cable are new, the rest stays.
    const louder = { ...one, sends: { '7': send(7, 3, { levelDb: -3 }) } };
    const after = keepUnchanged(before, again([louder, two, bus]));
    expect(after.nodes.filter((n) => !before.nodes.includes(n)).map((n) => n.track.id)).toEqual([1]);
    expect(after.cables.filter((c) => !before.cables.includes(c)).map((c) => c.levelDb)).toEqual([-3]);
    expect(after.frames).toBe(before.frames);
  });
});

describe('projectGraph', () => {
  it('draws a lone track and the master: two nodes and one cable', () => {
    const graph = projectGraph(project([track(1, 'instrument')]), name);
    expect(graph.nodes.map((n) => n.track.id)).toEqual([1, 9]);
    expect(ends(graph)).toEqual(['main 1:out>9:in']);
    expect(byId(graph, 1).inputs).toEqual([]);
    expect(byId(graph, 9).outputs).toEqual([]);
    expect(byId(graph, 9).x).toBeGreaterThan(byId(graph, 1).x);
  });

  it('shows the master alone in an empty project', () => {
    const graph = projectGraph(project([]), name);
    expect(graph.nodes.map((n) => n.track.id)).toEqual([9]);
    expect(graph.cables).toEqual([]);
  });

  it('sends members to their group and nested groups to theirs, inside frames, the master rightmost', () => {
    // 1, group 2 { 3, group 4 { 5 } }, 6
    const graph = projectGraph(
      project([track(1, 'instrument'), track(2, 'group'), track(3, 'audio', 2), track(4, 'group', 2), track(5, 'instrument', 4), track(6, 'instrument')]),
      name,
    );
    expect(ends(graph)).toEqual(['main 1:out>9:in', 'main 2:out>9:in', 'main 3:out>2:in', 'main 4:out>2:in', 'main 5:out>4:in', 'main 6:out>9:in']);
    const x = (id: number) => byId(graph, id).x;
    expect(x(5)).toBeLessThan(x(4));
    expect(x(4)).toBeLessThan(x(2));
    expect(x(2)).toBeLessThan(x(9));
    expect(x(3)).toBe(x(1));
    // Rows in the mixer's order.
    const y = (id: number) => byId(graph, id).y;
    expect(y(1)).toBeLessThan(y(3));
    expect(y(3)).toBeLessThan(y(5));
    expect(y(5)).toBeLessThan(y(6));
    // Outer frames first, and each frame holds its members and its group.
    expect(graph.frames.map((f) => f.track.id)).toEqual([2, 4]);
    for (const frame of graph.frames)
      for (const id of frame.track.id === 2 ? [2, 3, 4, 5] : [4, 5]) {
        const n = byId(graph, id);
        expect(n.x).toBeGreaterThanOrEqual(frame.x);
        expect(n.x + NODE_WIDTH).toBeLessThanOrEqual(frame.x + frame.width);
        expect(n.y).toBeGreaterThanOrEqual(frame.y);
        expect(n.y + n.height).toBeLessThanOrEqual(frame.y + frame.height);
      }
    // 1 and 6 are outside group 2's frame.
    const outer = graph.frames[0];
    expect(byId(graph, 1).y + byId(graph, 1).height).toBeLessThanOrEqual(outer.y);
    expect(byId(graph, 6).y).toBeGreaterThanOrEqual(outer.y + outer.height);
  });

  it('draws sends to returns, the return before the master, with a Sends port; one that is off stays, marked off', () => {
    const graph = projectGraph(
      project([track(1, 'instrument', 0, { sends: { 1: send(1, 7), 2: send(2, 8, { active: false, preFader: true }) } }), track(7, 'return'), track(8, 'return')]),
      name,
    );
    expect(ends(graph)).toEqual(['main 1:out>9:in', 'main 7:out>9:in', 'main 8:out>9:in', 'send 1:sends>7:in', 'send 1:sends>8:in']);
    expect(byId(graph, 1).outputs.map((p) => p.handle)).toEqual(['out', 'sends']);
    const off = graph.cables.find((c) => c.to === 8 && c.kind === 'send')!;
    expect(off).toMatchObject({ active: false, preFader: true, levelDb: -12, send: { trackId: 1, sendId: 2 } });
    expect(byId(graph, 7).x).toBe(byId(graph, 8).x);
    expect(byId(graph, 7).x).toBeGreaterThan(byId(graph, 1).x);
    expect(byId(graph, 9).x).toBeGreaterThan(byId(graph, 7).x);
  });

  it('gives each keyed node on a track its own Sidechain port', () => {
    const bus = track(2, 'instrument', 0, {
      graph: { nodes: { 3: node(3, NODE_TYPES.compressor), 4: node(4, NODE_TYPES.gate), 5: node(5, NODE_TYPES.lfo) }, connections: {} },
    } as Partial<Track>);
    const kick = track(1, 'instrument', 0, { sends: { 1: send(1, 2, { targetNode: 3 }), 2: send(2, 2, { targetNode: 4 }) } });
    const graph = projectGraph(project([kick, bus]), name);
    expect(byId(graph, 2).inputs).toEqual([
      { handle: 'key:3', label: 'Compressor sidechain' },
      { handle: 'key:4', label: 'Gate sidechain' },
    ]);
    expect(ends(graph)).toEqual(['key 1:sends>2:key:3', 'key 1:sends>2:key:4', 'main 1:out>9:in', 'main 2:out>9:in']);
  });

  it('shows a modulation source\'s key port only once a track sends to it', () => {
    const bus = track(2, 'instrument', 0, { graph: { nodes: { 5: node(5, NODE_TYPES.lfo) }, connections: {} } } as Partial<Track>);
    expect(byId(projectGraph(project([track(1, 'instrument'), bus]), name), 2).inputs).toEqual([]);
    const keyed = track(1, 'instrument', 0, { sends: { 1: send(1, 2, { targetNode: 5 }) } });
    expect(byId(projectGraph(project([keyed, bus]), name), 2).inputs.map((p) => p.handle)).toEqual(['key:5']);
  });

  it('fans a track with output tracks out to them, Main first, instead of an Out', () => {
    const kit = track(1, 'instrument');
    const graph = projectGraph(
      project([kit, track(10, 'output', 0, { source: 1, name: 'Kick' }), track(11, 'output', 0, { source: 1, mainOutput: true })]),
      name,
    );
    expect(byId(graph, 1).outputs).toEqual([
      { handle: 'out:11', label: 'Main' },
      { handle: 'out:10', label: 'Kick' },
    ]);
    expect(ends(graph)).toEqual(['main 10:out>9:in', 'main 11:out>9:in', 'output 1:out:10>10:in', 'output 1:out:11>11:in']);
    expect(byId(graph, 10).x).toBeGreaterThan(byId(graph, 1).x);
  });

  it('folds a group\'s members away, bundling their sends into one cable with a count', () => {
    const graph = projectGraph(
      project([
        track(2, 'group', 0, { folded: true }),
        track(3, 'audio', 2, { sends: { 1: send(1, 7) } }),
        track(4, 'group', 2),
        track(5, 'instrument', 4, { sends: { 1: send(1, 7) } }),
        track(7, 'return'),
      ]),
      name,
    );
    expect(graph.nodes.map((n) => n.track.id)).toEqual([2, 7, 9]);
    expect(graph.frames).toEqual([]);
    expect(byId(graph, 2).folded).toBe(3);
    expect(byId(graph, 2).inputs[0].label).toBe('In · 3 tracks');
    expect(ends(graph)).toEqual(['main 2:out>9:in', 'main 7:out>9:in', 'send 2:sends>7:in x2']);
    expect(graph.cables.find((c) => c.kind === 'send')!.levelDb).toBeUndefined();
    expect(graph.cables.find((c) => c.kind === 'send')!.send).toBeUndefined();
  });
});

describe('flowThrough', () => {
  it('lights what feeds a node and what it feeds, not its siblings', () => {
    const graph = projectGraph(project([track(1, 'instrument'), track(2, 'group'), track(3, 'audio', 2), track(4, 'audio', 2)]), name);
    const lit = flowThrough(graph.cables, 3);
    expect([...lit.nodes].sort()).toEqual([2, 3, 9]);
    expect(lit.cables.size).toBe(2);
    expect([...flowThrough(graph.cables, 2).nodes].sort()).toEqual([2, 3, 4, 9]);
  });
});

describe('chainLine', () => {
  it('cuts a long chain off with a count', () => {
    expect(chainLine([])).toBe('');
    expect(chainLine(['EQ', 'Comp'])).toBe('EQ · Comp');
    expect(chainLine(['A', 'B', 'C', 'D', 'E'])).toBe('A · B · C +2');
  });
});

describe('routeDrop', () => {
  // 1 { in group 2 }, group 4 { group 5 }, 3 keys nothing yet, return 7 that 3 sends to; 6 has a compressor (node 8).
  const routed = project([
    track(2, 'group'),
    track(1, 'instrument', 2),
    track(3, 'audio', 0, { sends: { 1: send(1, 7) } }),
    track(4, 'group'),
    track(5, 'group', 4),
    track(6, 'instrument', 0, { graph: { nodes: { 8: node(8, NODE_TYPES.compressor) }, connections: {} } } as Partial<Track>),
    track(7, 'return'),
    track(10, 'output', 0, { source: 6 }),
  ]);
  const drop = (from: number, fromHandle: string, to: number, toHandle: string) =>
    routeDrop(routed, { track: from, handle: fromHandle }, { track: to, handle: toHandle });

  it('adds a send from Sends to a return, and a key send to a Sidechain port', () => {
    expect(drop(1, 'sends', 7, 'in')).toEqual({ command: { command: 'addSend', args: { trackId: 1, target: 7 } } });
    expect(drop(1, 'sends', 6, 'key:8')).toEqual({ command: { command: 'addSend', args: { trackId: 1, target: 6, targetNode: 8 } } });
  });

  it('refuses a send to what is not a return, to the same return twice, and to its own track', () => {
    expect(drop(1, 'sends', 2, 'in')).toHaveProperty('refused');
    expect(drop(3, 'sends', 7, 'in')).toEqual({ refused: 'T3 already sends to T7' });
    expect(drop(6, 'sends', 6, 'key:8')).toHaveProperty('refused');
    expect(drop(7, 'sends', 7, 'in')).toHaveProperty('refused');
  });

  it('moves a track into a group by its Out, and out of its groups onto the master', () => {
    expect(drop(3, 'out', 2, 'in')).toEqual({ command: { command: 'moveTracks', args: { ids: [3], parent: 2 } } });
    expect(drop(1, 'out', 9, 'in')).toEqual({ command: { command: 'moveTracks', args: { ids: [1], parent: 0 } } });
    expect(drop(1, 'out', 4, 'in')).toEqual({ command: { command: 'moveTracks', args: { ids: [1], parent: 4 } } });
  });

  it('refuses moves that change nothing, a group into itself, returns, and outputs onto anything else', () => {
    expect(drop(1, 'out', 2, 'in')).toHaveProperty('refused');
    expect(drop(3, 'out', 9, 'in')).toHaveProperty('refused');
    expect(drop(4, 'out', 5, 'in')).toEqual({ refused: "A group can't go inside itself" });
    expect(drop(7, 'out', 2, 'in')).toHaveProperty('refused');
    expect(drop(3, 'out', 7, 'in')).toHaveProperty('refused');
    expect(drop(3, 'out', 6, 'key:8')).toHaveProperty('refused');
    expect(drop(6, 'out:10', 2, 'in')).toHaveProperty('refused');
  });
});
