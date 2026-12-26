import { describe, expect, it } from 'vitest';
import { createWatchList, type Watched } from './watchList';

const node = (nodeId: number): Watched => ({ trackId: 1, nodeId });

describe('the watch list', () => {
  it('keeps every caller\'s nodes when another one changes or goes', () => {
    const sent: number[][] = [];
    const list = createWatchList((nodes) => sent.push(nodes.map((n) => n.nodeId)));
    const strip = {};
    const column = {};

    list.set(strip, [node(1), node(2)]);
    list.set(column, []); // no source open: the strip's nodes stay
    list.set(column, [node(3)]);
    list.set(strip, [node(2)]);
    list.set(column, []);
    list.set(strip, []);

    expect(sent).toEqual([[1, 2], [1, 2, 3], [2, 3], [2], []]);
  });

  it('sends a node two callers watch once, and keeps it until both let go', () => {
    const sent: number[][] = [];
    const list = createWatchList((nodes) => sent.push(nodes.map((n) => n.nodeId)));
    const a = {};
    const b = {};

    list.set(a, [node(1)]);
    list.set(b, [node(1)]);
    list.set(a, []);
    list.set(b, []);

    expect(sent).toEqual([[1], []]);
  });
});
