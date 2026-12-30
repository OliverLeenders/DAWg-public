import { useEffect, useState } from 'react';
import * as bridge from '../bridge/bridge';
import { NODE_TYPES } from '../bridge/protocol';
import { engineTable, fromEngine, keepEngineTable } from './oscillatorWave';

// The built-in wavetables whose cycles only the engine can work out (those after Drawn), asked for once each.

const asked = new Map<number, Promise<void>>();

function load(table: number) {
  let request = asked.get(table);
  if (!request) {
    request = bridge.call('nodes.response', { type: NODE_TYPES.oscillator, params: { table } }).then((picture) => {
      if (picture) keepEngineTable(table, picture.x.length, picture.y);
    });
    // A failed request is made again the next time the table is shown.
    request.catch(() => asked.delete(table));
    asked.set(table, request);
  }
  return request;
}

/** Gets a table's cycles from the engine if it has to, and renders again once they are here. Returns whether the table can
    be drawn. */
export function useEngineTable(table: number) {
  const [, setLoaded] = useState(0);
  const ready = !fromEngine(table) || engineTable(table) !== undefined;

  useEffect(() => {
    if (ready || !bridge.isConnected()) return;
    let shown = true;
    load(table)
      .then(() => shown && setLoaded((n) => n + 1))
      .catch(() => {});
    return () => {
      shown = false;
    };
  }, [table, ready]);

  return ready;
}
