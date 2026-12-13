import { useRef } from 'react';
import type { GraphNode, NodeTypeInfo, Track } from '../bridge/protocol';
import { snapPosition, TABLES, waveShapeOf } from '../dock/oscillatorWave';
import { useParam } from '../dock/useParam';
import { WaveCycle } from '../dock/WaveCycle';
import { WavetableLandscape } from '../dock/WavetableLandscape';
import { dispatch, newGestureId } from '../store/store';
import { layout, useLayout } from '../store/layoutStore';
import { paramApplies } from './lfo';
import { formatParam } from './params';

// The Oscillator's few controls on its graph node (docs/design/voice-instrument-roadmap.md, C8): its table on a chip
// in the header, the cycle it plays with Position on a slider beside it, and Pitch and Level below. The rest is in
// its panel.

/** The table's name on the node's header: a click steps to the next table (Shift: the one before). A loaded file
    plays instead of the tables, so the chip only names it. */
export function OscillatorTableChip({ trackId, node, info }: { trackId: number; node: GraphNode; info: NodeTypeInfo | undefined }) {
  const param = info?.params.find((p) => p.id === 'table');
  if (!param) return null;
  const table = Math.round(node.params.table ?? param.default);

  if (node.fileId) {
    return (
      <span className="osc-node-chip" title="Plays its file's wavetable; change it in the panel">
        File
      </span>
    );
  }

  const count = param.choices.length;
  return (
    <button
      className="osc-node-chip nodrag"
      title={`Table: ${param.choices[table]}. Click for the next one (Shift: the one before)`}
      onClick={(e) =>
        dispatch(
          { command: 'setNodeParam', args: { trackId, nodeId: node.id, param: 'table', value: (table + (e.shiftKey ? count - 1 : 1)) % count } },
          newGestureId(),
        )
      }
    >
      {param.choices[table]}
    </button>
  );
}

/** The wave, and Position on a slider to its right: drag it up and down (Shift: fine), double-click to reset. A click
    on the wave switches between the cycle it plays (2D) and its table as a landscape (3D). */
export function OscillatorStrip({ track, node, info }: { track: Track; node: GraphNode; info: NodeTypeInfo }) {
  const positionParam = info.params.find((p) => p.id === 'position')!;
  const position = useParam(track, node, positionParam);
  const applies = paramApplies(node, 'position');
  const drag = useRef<{ y: number; value: number; fine: boolean; last: number } | null>(null);
  const table = Math.round(node.params.table ?? TABLES.basic);
  const wants3d = useLayout((s) => s.oscillatorNode3d);
  // Only a built-in table has frames to show as a landscape.
  const landscape = wants3d && !node.fileId && table !== TABLES.drawn;
  const pressed = useRef<{ x: number; y: number } | null>(null);
  const share = (position.value - positionParam.min) / (positionParam.max - positionParam.min);
  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    position.end();
  };

  return (
    <div className={`osc-node-strip ${landscape ? 'landscape' : ''}`}>
      <div
        className="osc-node-wave"
        title={wants3d ? 'Click for the cycle it plays (2D)' : 'Click for its table as a landscape (3D)'}
        onPointerDown={(e) => (pressed.current = { x: e.clientX, y: e.clientY })}
        onClick={(e) => {
          // A click, not the end of dragging the node.
          const at = pressed.current;
          if (at && Math.hypot(e.clientX - at.x, e.clientY - at.y) < 4) layout.toggleOscillator3d('oscillatorNode3d');
        }}
      >
        {landscape ? (
          <WavetableLandscape shape={{ ...waveShapeOf(node.params), position: position.value }} />
        ) : (
          <WaveCycle node={node} position={position.value} />
        )}
      </div>
      <div
        className={`osc-node-position nodrag nowheel ${applies ? '' : 'disabled'}`}
        role="slider"
        aria-label={positionParam.name}
        aria-valuemin={positionParam.min}
        aria-valuemax={positionParam.max}
        aria-valuenow={Math.round(position.value)}
        aria-disabled={!applies}
        title={
          applies
            ? `${positionParam.name} ${formatParam(positionParam, position.value)}: drag up and down (Shift: fine), double-click to reset`
            : 'The drawn cycle has one frame: Position does nothing'
        }
        onPointerDown={(e) => {
          if (!applies) return;
          e.stopPropagation();
          e.currentTarget.setPointerCapture(e.pointerId);
          drag.current = { y: e.clientY, value: position.value, fine: e.shiftKey, last: position.value };
          position.begin();
        }}
        onPointerMove={(e) => {
          const d = drag.current;
          if (!d) return;
          if (e.shiftKey !== d.fine) Object.assign(d, { y: e.clientY, value: d.last, fine: e.shiftKey });
          const span = e.currentTarget.getBoundingClientRect().height * (d.fine ? 10 : 1);
          const { min, max } = positionParam;
          const next = Math.min(max, Math.max(min, d.value + ((d.y - e.clientY) / Math.max(1, span)) * (max - min)));
          d.last = next;
          position.drag(node.fileId ? next : snapPosition(table, next));
        }}
        onPointerUp={end}
        onPointerCancel={end}
        onLostPointerCapture={end}
        onDoubleClick={() => applies && position.set(positionParam.default)}
      >
        <span className="osc-node-position-fill" style={{ height: `${share * 100}%` }} />
      </div>
    </div>
  );
}
