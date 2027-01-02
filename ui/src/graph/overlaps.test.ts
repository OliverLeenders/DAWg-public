import { describe, expect, it } from 'vitest';
import type { GraphNode, TrackGraph } from '../bridge/protocol';
import { clearOverlaps, GrowthWatch } from './overlaps';

const box = (x: number, y: number, width = 140, height = 100) => ({ x, y, width, height });

describe('clearOverlaps', () => {
  it('leaves nodes that are clear of each other', () => {
    expect(clearOverlaps(new Map([[1, box(0, 0)], [2, box(0, 120)], [3, box(200, 0)]])).size).toBe(0);
  });

  it('pushes a covered node below the one above it, by grid steps past a gap', () => {
    const moves = clearOverlaps(new Map([[1, box(0, 0, 140, 170)], [2, box(100, 140)]]));
    expect(moves).toEqual(new Map([[2, { x: 100, y: 200 }]]));
  });

  it('pushes on down through the nodes below, and leaves the ones beside alone', () => {
    const moves = clearOverlaps(
      new Map([
        [1, box(0, 0, 140, 160)],
        [2, box(0, 120)],
        [3, box(0, 240)],
        [4, box(300, 120)],
      ]),
    );
    expect(moves).toEqual(new Map([[2, { x: 0, y: 180 }], [3, { x: 0, y: 300 }]]));
  });
});

describe('GrowthWatch', () => {
  const node = (id: number, more = {}): GraphNode => ({ id, type: 'dawg.oscillator', params: {}, x: 0, y: 0, bypassed: false, ...more });
  const graph = (nodes: GraphNode[], connections: TrackGraph['connections'] = {}): TrackGraph => ({
    nodes: Object.fromEntries(nodes.map((n) => [String(n.id), n])),
    connections,
  });
  const sizes = (height: number) => new Map([[1, { width: 140, height }], [2, { width: 140, height: 80 }]]);
  const watching = () => {
    const watch = new GrowthWatch();
    watch.follow(graph([node(1), node(2)]), false, 0);
    expect(watch.measure(sizes(80), 0)).toBe(false);
    return watch;
  };

  it('takes no size for growth when only the view has changed', () => {
    expect(watching().measure(sizes(120), 100)).toBe(false);
  });

  it('sees an edited node grow, but not shrink', () => {
    const watch = watching();
    watch.follow(graph([node(1, { params: { fold: 1 } }), node(2)]), false, 100);
    expect(watch.measure(sizes(60), 110)).toBe(false);
    expect(watch.measure(sizes(120), 120)).toBe(true);
  });

  it('sees a node grow by a cable', () => {
    const watch = watching();
    watch.follow(graph([node(1), node(2)], { a: { fromNode: 2, fromPort: 0, toNode: 1, toPort: 3 } }), false, 100);
    expect(watch.measure(sizes(120), 120)).toBe(true);
  });

  it("sees a node that has taken a smaller one's place", () => {
    const watch = watching();
    watch.follow(graph([node(3, { type: 'dawg.eq' }), node(2, { y: 200 })]), false, 100);
    const replaced = (height: number) => new Map([[3, { width: 140, height }], [2, { width: 140, height: 80 }]]);
    expect(watch.measure(replaced(120), 120)).toBe(true);

    const smaller = watching();
    smaller.follow(graph([node(3, { type: 'dawg.eq' }), node(2, { y: 200 })]), false, 100);
    expect(smaller.measure(replaced(60), 120)).toBe(false);
  });

  it('takes a move, an opened project and a turned graph for no edit', () => {
    const moved = watching();
    moved.follow(graph([node(1, { x: 40 }), node(2)]), false, 100);
    expect(moved.measure(sizes(120), 120)).toBe(false);

    const opened = watching();
    opened.follow(graph([node(1, { type: 'dawg.eq' }), node(2)]), true, 100);
    expect(opened.measure(sizes(120), 120)).toBe(false);

    const turned = watching();
    turned.follow(graph([node(1, { bypassed: true }), node(2)]), false, 100);
    turned.forget();
    expect(turned.measure(sizes(120), 120)).toBe(false);
  });

  it('forgets an edit after a while', () => {
    const watch = watching();
    watch.follow(graph([node(1, { bypassed: true }), node(2)]), false, 100);
    expect(watch.measure(sizes(120), 60_000)).toBe(false);
  });
});
