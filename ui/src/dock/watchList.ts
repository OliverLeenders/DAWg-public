/** A node whose analysers run. */
export type Watched = { trackId: number; nodeId: number };

/** What a window watches, from several callers: the engine keeps one list per window, so `send` always gets every
    caller's nodes, each once, and only when they change. */
export function createWatchList(send: (nodes: Watched[]) => void) {
  const byCaller = new Map<object, Watched[]>();
  let sent = '';

  return {
    /** Replaces one caller's nodes; none forgets the caller. */
    set(caller: object, nodes: Watched[]) {
      if (nodes.length > 0) byCaller.set(caller, nodes);
      else byCaller.delete(caller);

      const all = new Map([...byCaller.values()].flat().map((n) => [`${n.trackId}:${n.nodeId}`, n]));
      const key = [...all.keys()].sort().join(',');
      if (key === sent) return;
      sent = key;
      send([...all.values()]);
    },
  };
}
