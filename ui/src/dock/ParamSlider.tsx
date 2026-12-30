import { useRef } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { MidiLearnable } from '../components/MidiLearn';
import { paramActive } from '../graph/lfo';
import { formatParam, fromPosition, toPosition } from '../graph/params';
import { ownerOf } from '../graph/voice';
import { dispatch, newGestureId } from '../store/store';
import { useModulationLink } from './Knob';
import type { SlotLink } from './macros';
import { snapPosition, TABLES } from './oscillatorWave';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';
import { useLinkMarks } from './useLinkMarks';
import { useParam } from './useParam';

// A parameter as an upright slider, for one that runs along an axis drawn beside it: the Oscillator's Position beside
// its wave (on its graph node and in its panel), a limiter's or clipper's ceiling beside its meter. Drag it up and down
// (Shift: fine), double-click to reset; the travel follows the parameter's taper, as a knob's does. Like a knob it takes
// a modulation source dropped on it, shows the swing its sources give it, sets the newest one's depth on an Alt-drag,
// learns a MIDI controller and shows its links. A parameter that does nothing now is dimmed and locked.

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

/** A drag's start and where it is, as shares of the travel (or a modulation depth on an Alt-drag). */
type Drag = { y: number; value: number; fine: boolean; last: number; depth?: { link: SlotLink; gesture: string } };

export interface ParamSliderProps {
  track: Track;
  node: GraphNode;
  param: ParamDescriptor;
  className?: string;
  style?: React.CSSProperties;
  /** Where a dragged value lands, if it snaps to some. */
  snap?: (value: number) => number;
  /** Why it is locked, when it is. */
  lockedTitle?: string;
}

export function ParamSlider({ track, node, param, className, style, snap, lockedTitle }: ParamSliderProps) {
  const edit = useParam(track, node, param);
  const applies = paramActive(node, param.id);
  const link = useModulationLink(track, node, param, edit.value);
  const marks = useLinkMarks(track.id, node.id, param.id);
  const drag = useRef<Drag | null>(null);
  const share = toPosition(param, edit.value);
  const swing = link.swing;
  const end = () => {
    const d = drag.current;
    if (!d) return;
    drag.current = null;
    if (!d.depth) edit.end();
  };

  return (
    <div
      className={`upright-slider nodrag nowheel ${applies ? '' : 'disabled'} ${link.classes} ${marks.classes} ${className ?? ''}`}
      inert={!applies}
      style={style}
      role="slider"
      aria-label={param.name}
      aria-valuemin={param.min}
      aria-valuemax={param.max}
      aria-valuenow={edit.value}
      aria-disabled={!applies}
      title={
        !applies
          ? (lockedTitle ?? `${param.name} does nothing now`)
          : edit.linking
            ? marks.title
            : `${param.name} ${formatParam(param, edit.value)}: drag up and down (Shift: fine), double-click to reset${
                link.depthLink ? '; Alt+drag: modulation depth' : ''
              }${marks.title ? `\n${marks.title}` : ''}`
      }
      {...link.drop}
      {...(link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})}
      {...marks.events}
    >
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
        <div
          className="upright-slider-track"
          onPointerDown={(e) => {
            e.stopPropagation();
            e.currentTarget.setPointerCapture(e.pointerId);
            if (e.altKey && link.depthLink) {
              e.preventDefault();
              const depth = link.depthLink.slot.depth;
              drag.current = { y: e.clientY, value: depth, fine: e.shiftKey, last: depth, depth: { link: link.depthLink, gesture: newGestureId() } };
              return;
            }
            drag.current = { y: e.clientY, value: share, fine: e.shiftKey, last: share };
            edit.begin();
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
            const next = Math.min(1, Math.max(0, d.value + (d.y - e.clientY) / Math.max(1, span)));
            d.last = next;
            const value = fromPosition(param, next);
            edit.drag(snap ? snap(value) : value);
          }}
          onPointerUp={end}
          onPointerCancel={end}
          onLostPointerCapture={end}
          onDoubleClick={() => edit.set(param.default)}
        >
          <span className="upright-slider-fill" style={{ height: `${share * 100}%` }} />
          {swing && (
            <span
              className="upright-slider-swing"
              style={{ bottom: `${Math.min(swing.low, swing.high) * 100}%`, height: `${Math.abs(swing.high - swing.low) * 100}%` }}
            />
          )}
          {swing?.now !== undefined && <span className="upright-slider-now" style={{ bottom: `${swing.now * 100}%` }} />}
        </div>
      </MidiLearnable>
    </div>
  );
}

/** The Oscillator's Position beside its wave: on Basic shapes and Analog waves it snaps to the shapes that have names; on the drawn cycle, which has
    one frame, it is locked. */
export function PositionSlider({ track, node, param, className }: { track: Track; node: GraphNode; param: ParamDescriptor; className?: string }) {
  const table = Math.round(node.params.table ?? TABLES.basic);
  return (
    <ParamSlider
      track={track}
      node={node}
      param={param}
      className={className}
      snap={node.fileId ? undefined : (value) => snapPosition(table, value)}
      lockedTitle="The drawn cycle has one frame: Position does nothing"
    />
  );
}
