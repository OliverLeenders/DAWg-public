import { useMemo, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { MidiLearnable } from '../components/MidiLearn';
import { paramHint, ValueText } from '../components/ValueText';
import { formatParam, fromPosition, parseParam, toPosition } from '../graph/params';
import { newGestureId } from '../store/store';
import { DEPTH_PIXELS, setDepth, useModulationLink } from './Knob';
import type { SlotLink } from './macros';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';
import { useLinkMarks } from './useLinkMarks';
import { useParam } from './useParam';

// A part of a picture that is a parameter's control: a line, an edge or a fader to take hold of, where a knob would only
// repeat what the picture shows (OTT's bands, docs/design/modern-bass.md, section 3; an upright slider, ParamSlider.tsx).
// It does what a knob does: a drag (Shift: fine), a double-click to reset, a modulation source dropped on it, that
// modulation's depth on an Alt-drag, a MIDI controller, automation, links and Map mode. How it looks is the caller's.

/** How a drag moves the value. */
export interface Travel {
  axis: 'x' | 'y';
  /** The pixels from the lowest value to the highest, given what is held; less than 0 where the value grows downwards. */
  pixels: (held: HTMLElement) => number;
  /** A value's share of the way, 0 to 1, and back. The parameter's own taper if not given. */
  toShare?: (value: number) => number;
  fromShare?: (share: number) => number;
  /** Where a dragged value lands, if it snaps to some. */
  snap?: (value: number) => number;
}

/** A drag's start and where it is, as shares of the way (or a modulation depth on an Alt-drag). */
type Drag = { at: number; share: number; fine: boolean; last: number; depth?: { link: SlotLink; gesture: string } };

const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));

export function useGrip(track: Track, node: GraphNode, param: ParamDescriptor, travel: Travel) {
  const edit = useParam(track, node, param);
  const link = useModulationLink(track, node, param, edit.value);
  const marks = useLinkMarks(track.id, node.id, param.id);
  const drag = useRef<Drag | null>(null);
  const [held, setHeld] = useState(false);
  const toShare = travel.toShare ?? ((value: number) => toPosition(param, value));
  const fromShare = travel.fromShare ?? ((share: number) => fromPosition(param, share));
  const at = (e: React.PointerEvent) => (travel.axis === 'x' ? e.clientX : -e.clientY);
  // Where modulation takes it, in the parameter's unit.
  const swing = useMemo(
    () =>
      link.swing && {
        low: fromPosition(param, Math.min(link.swing.low, link.swing.high)),
        high: fromPosition(param, Math.max(link.swing.low, link.swing.high)),
        now: link.swing.now === undefined ? undefined : fromPosition(param, link.swing.now),
      },
    [link.swing, param],
  );

  const end = () => {
    const d = drag.current;
    if (!d) return;
    drag.current = null;
    setHeld(false);
    if (!d.depth) edit.end();
  };

  const handlers = {
    onPointerDown: (e: React.PointerEvent<HTMLElement>) => {
      e.stopPropagation();
      if (e.button !== 0) return;
      e.currentTarget.setPointerCapture(e.pointerId);
      setHeld(true);
      if (e.altKey && link.depthLink) {
        e.preventDefault();
        const depth = link.depthLink.slot.depth;
        drag.current = { at: at(e), share: depth, fine: e.shiftKey, last: depth, depth: { link: link.depthLink, gesture: newGestureId() } };
        return;
      }
      const share = toShare(edit.value);
      drag.current = { at: at(e), share, fine: e.shiftKey, last: share };
      edit.begin();
    },
    onPointerMove: (e: React.PointerEvent<HTMLElement>) => {
      const d = drag.current;
      if (!d) return;
      // Pressing or letting go of Shift carries on from where it is.
      if (e.shiftKey !== d.fine) Object.assign(d, { at: at(e), share: d.last, fine: e.shiftKey });
      const moved = (at(e) - d.at) / (d.fine ? 10 : 1);
      if (d.depth) {
        d.last = clamp(d.share + moved / DEPTH_PIXELS, -1, 1);
        setDepth(track, d.depth.link, d.last, d.depth.gesture);
        return;
      }
      const pixels = travel.pixels(e.currentTarget);
      d.last = clamp(d.share + moved / (Math.abs(pixels) < 1 ? 1 : pixels), 0, 1);
      const value = clamp(fromShare(d.last), param.min, param.max);
      edit.drag(travel.snap ? travel.snap(value) : value);
    },
    onPointerUp: end,
    onPointerCancel: end,
    onLostPointerCapture: end,
    onDoubleClick: () => edit.set(param.default),
  };

  const title = edit.linking
    ? marks.title
    : edit.mapping
      ? 'Map mode: move it to map it to the macro at that depth'
      : `${param.name} ${formatParam(param, edit.value)}: drag ${travel.axis === 'x' ? 'sideways' : 'up and down'} (Shift: fine), double-click to reset${
          link.depthLink ? '; Alt+drag: modulation depth' : ''
        }${marks.title ? `\n${marks.title}` : ''}`;

  return { track, node, param, edit, value: edit.value, link, marks, swing, held, title, handlers };
}

export type GripState = ReturnType<typeof useGrip>;

/** What is taken hold of (`children`), and beside it what isn't, such as its name and value. */
export function Grip({ grip, className, style, bodyClass, children, beside }: {
  grip: GripState;
  className?: string;
  style?: CSSProperties;
  bodyClass?: string;
  children?: ReactNode;
  beside?: ReactNode;
}) {
  const { track, node, param, link, marks } = grip;
  return (
    <div
      className={`grip nodrag nowheel ${grip.held ? 'held' : ''} ${link.classes} ${marks.classes} ${className ?? ''}`}
      style={style}
      {...link.drop}
      {...(link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})}
      {...marks.events}
    >
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
        <div
          className={bodyClass}
          role="slider"
          aria-label={param.name}
          aria-valuemin={param.min}
          aria-valuemax={param.max}
          aria-valuenow={grip.value}
          aria-valuetext={formatParam(param, grip.value)}
          title={grip.title}
          {...grip.handlers}
        >
          {children}
        </div>
      </MidiLearnable>
      {beside}
    </div>
  );
}

/** A grip's value, to click and type into; `narrow` leaves out dB, for a place no wider than the number. */
export function GripValue({ grip, className, narrow }: { grip: GripState; className?: string; narrow?: boolean }) {
  const { param, value, edit } = grip;
  const text = formatParam(param, value);
  return (
    <ValueText
      className={className}
      text={narrow ? text.replace(/ dB$/, '') : text}
      title={param.name}
      parse={(typed) => parseParam(param, typed)}
      hint={paramHint(param, value)}
      onSet={(v) => edit.set(v)}
    />
  );
}

/** A grip's name, and in its place its value while the grip is pointed at, as a small knob shows them. */
export function GripLabel({ grip, name }: { grip: GripState; name: string }) {
  const { track, node, param } = grip;
  return (
    <span className="grip-label">
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }}>
        <span className="grip-name">{name}</span>
      </MidiLearnable>
      <GripValue grip={grip} className="grip-value" narrow />
    </span>
  );
}
