import { useRef } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { MidiLearnable } from '../components/MidiLearn';
import { paramActive } from '../graph/lfo';
import { formatParam } from '../graph/params';
import { ownerOf } from '../graph/voice';
import { dispatch, newGestureId } from '../store/store';
import { useModulationLink } from './Knob';
import type { SlotLink } from './macros';
import { snapPosition, TABLES } from './oscillatorWave';
import { useLinkMarks } from './useLinkMarks';
import { useParam } from './useParam';

// The Oscillator's Position as an upright slider beside its wave, on its graph node and in its panel: drag it up and
// down (Shift: fine; on Basic shapes it snaps to the pure shapes), double-click to reset. Like a knob it takes a
// modulation source dropped on it, shows the swing its sources give it, sets the newest one's depth on an Alt-drag, and
// learns a MIDI controller. On the drawn cycle, which has one frame, it is dimmed and locked.

/** The pixels of Alt-drag that move a modulation's depth from none to full, as on a knob. */
const DEPTH_PIXELS = 160;

function setDepth(track: Track, link: SlotLink, depth: number, gesture: string) {
  const owner = ownerOf(track, link.node.id);
  dispatch(
    {
      command: 'setModulation',
      args: {
        trackId: track.id,
        ...(owner ? { voiceNodeId: owner.id } : {}),
        nodeId: link.node.id,
        port: link.port,
        param: link.slot.param,
        depth: Math.round(Math.min(1, Math.max(-1, depth)) * 1000) / 1000,
      },
    },
    gesture,
  );
}

type Drag = { y: number; value: number; fine: boolean; last: number; depth?: { link: SlotLink; gesture: string } };

export function PositionSlider({ track, node, param, className }: { track: Track; node: GraphNode; param: ParamDescriptor; className?: string }) {
  const position = useParam(track, node, param);
  const applies = paramActive(node, param.id);
  const link = useModulationLink(track, node, param, position.value);
  const marks = useLinkMarks(track.id, node.id, param.id);
  const drag = useRef<Drag | null>(null);
  const table = Math.round(node.params.table ?? TABLES.basic);
  const share = (position.value - param.min) / (param.max - param.min);
  const swing = link.swing;
  const end = () => {
    const d = drag.current;
    if (!d) return;
    drag.current = null;
    if (!d.depth) position.end();
  };

  return (
    <div
      className={`position-slider nodrag nowheel ${applies ? '' : 'disabled'} ${link.classes} ${marks.classes} ${className ?? ''}`}
      inert={!applies}
      role="slider"
      aria-label={param.name}
      aria-valuemin={param.min}
      aria-valuemax={param.max}
      aria-valuenow={Math.round(position.value)}
      aria-disabled={!applies}
      title={
        !applies
          ? 'The drawn cycle has one frame: Position does nothing'
          : position.linking
            ? marks.title
            : `${param.name} ${formatParam(param, position.value)}: drag up and down (Shift: fine), double-click to reset${
                link.depthLink ? '; Alt+drag: modulation depth' : ''
              }${marks.title ? `\n${marks.title}` : ''}`
      }
      {...link.drop}
      {...marks.events}
    >
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
        <div
          className="position-slider-track"
          onPointerDown={(e) => {
            e.stopPropagation();
            e.currentTarget.setPointerCapture(e.pointerId);
            if (e.altKey && link.depthLink) {
              e.preventDefault();
              const depth = link.depthLink.slot.depth;
              drag.current = { y: e.clientY, value: depth, fine: e.shiftKey, last: depth, depth: { link: link.depthLink, gesture: newGestureId() } };
              return;
            }
            drag.current = { y: e.clientY, value: position.value, fine: e.shiftKey, last: position.value };
            position.begin();
          }}
          onPointerMove={(e) => {
            const d = drag.current;
            if (!d) return;
            if (e.shiftKey !== d.fine) Object.assign(d, { y: e.clientY, value: d.last, fine: e.shiftKey });
            if (d.depth) {
              const depth = Math.min(1, Math.max(-1, d.value + (d.y - e.clientY) / (d.fine ? DEPTH_PIXELS * 10 : DEPTH_PIXELS)));
              d.last = depth;
              setDepth(track, d.depth.link, depth, d.depth.gesture);
              return;
            }
            const span = e.currentTarget.getBoundingClientRect().height * (d.fine ? 10 : 1);
            const { min, max } = param;
            const next = Math.min(max, Math.max(min, d.value + ((d.y - e.clientY) / Math.max(1, span)) * (max - min)));
            d.last = next;
            position.drag(node.fileId ? next : snapPosition(table, next));
          }}
          onPointerUp={end}
          onPointerCancel={end}
          onLostPointerCapture={end}
          onDoubleClick={() => position.set(param.default)}
        >
          <span className="position-slider-fill" style={{ height: `${share * 100}%` }} />
          {swing && (
            <span
              className="position-slider-swing"
              style={{ bottom: `${Math.min(swing.low, swing.high) * 100}%`, height: `${Math.abs(swing.high - swing.low) * 100}%` }}
            />
          )}
          {swing?.now !== undefined && <span className="position-slider-now" style={{ bottom: `${swing.now * 100}%` }} />}
        </div>
      </MidiLearnable>
    </div>
  );
}
