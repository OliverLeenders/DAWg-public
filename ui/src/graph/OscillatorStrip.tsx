import { useRef } from 'react';
import type { GraphNode, NodeTypeInfo, Track } from '../bridge/protocol';
import { TABLES, waveShapeOf } from '../dock/oscillatorWave';
import { PositionSlider } from '../dock/PositionSlider';
import { useParam } from '../dock/useParam';
import { WaveCycle } from '../dock/WaveCycle';
import { WavetableLandscape } from '../dock/WavetableLandscape';
import { dispatch, newGestureId } from '../store/store';
import { layout, useLayout } from '../store/layoutStore';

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

/** The wave, and Position on a slider to its right (PositionSlider.tsx). A click on the wave switches between the cycle it plays (2D) and its table as a landscape (3D). */
export function OscillatorStrip({ track, node, info }: { track: Track; node: GraphNode; info: NodeTypeInfo }) {
  const positionParam = info.params.find((p) => p.id === 'position')!;
  const position = useParam(track, node, positionParam);
  const table = Math.round(node.params.table ?? TABLES.basic);
  const wants3d = useLayout((s) => s.oscillatorNode3d);
  // Only a built-in table has frames to show as a landscape.
  const landscape = wants3d && !node.fileId && table !== TABLES.drawn;
  const pressed = useRef<{ x: number; y: number } | null>(null);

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
      <PositionSlider track={track} node={node} param={positionParam} />
    </div>
  );
}
