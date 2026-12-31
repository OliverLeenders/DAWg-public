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
  /** The control goes both ways from its middle: what is pressed below it (or left of it) grows the other way. */
  mirrored?: boolean;
  /** Where a dragged value lands, if it snaps to some. */
  snap?: (value: number) => number;
  /** What else a drag to a value changes, sent with the drag's gesture so that it is the same undo step. */
  along?: (value: number, gesture: string) => void;
}

/** A drag's start and where it is, as shares of the way (or a modulation depth on an Alt-drag). */
type Drag = { at: number; share: number; fine: boolean; last: number; way: 1 | -1; gesture: string; pixels?: number; depth?: SlotLink };

const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));

export function useGrip(track: Track, node: GraphNode, param: ParamDescriptor, travel: Travel) {
  const edit = useParam(track, node, param);
  const link = useModulationLink(track, node, param, edit.value);
  const marks = useLinkMarks(track.id, node.id, param.id);
  const drag = useRef<Drag | null>(null);
  const [held, setHeld] = useState(false);
  // What has been typed on it, which opens its value's field (GripValue).
  const [typed, setTyped] = useState<string | null>(null);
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

  // Which way a press makes it grow.
  const wayOf = (e: React.PointerEvent): 1 | -1 => {
    if (!travel.mirrored) return 1;
    const box = e.currentTarget.getBoundingClientRect();
    const beyond = travel.axis === 'x' ? e.clientX - (box.left + box.width / 2) : box.top + box.height / 2 - e.clientY;
    return beyond < 0 ? -1 : 1;
  };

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
      const gesture = newGestureId();
      if (e.altKey && link.depthLink) {
        e.preventDefault();
        const depth = link.depthLink.slot.depth;
        drag.current = { at: at(e), share: depth, fine: e.shiftKey, last: depth, way: 1, gesture, depth: link.depthLink };
        return;
      }
      const share = toShare(edit.value);
      drag.current = { at: at(e), share, fine: e.shiftKey, last: share, way: wayOf(e), gesture };
      edit.begin(gesture);
    },
    onPointerMove: (e: React.PointerEvent<HTMLElement>) => {
      const d = drag.current;
      if (!d) return;
      // Pressing or letting go of Shift carries on from where it is.
      if (e.shiftKey !== d.fine) Object.assign(d, { at: at(e), share: d.last, fine: e.shiftKey });
      if (d.depth) {
        const moved = (at(e) - d.at) / (d.fine ? 10 : 1);
        d.last = clamp(d.share + moved / DEPTH_PIXELS, -1, 1);
        setDepth(track, d.depth, d.last, d.gesture);
        return;
      }
      const pixels = travel.pixels(e.currentTarget);
      // A picture that changed its scale under the drag carries on from where it is too.
      if (d.pixels !== undefined && Math.abs(pixels - d.pixels) > 0.5) Object.assign(d, { at: at(e), share: d.last });
      d.pixels = pixels;
      const moved = (at(e) - d.at) / (d.fine ? 10 : 1);
      d.last = clamp(d.share + (d.way * moved) / (Math.abs(pixels) < 1 ? 1 : pixels), 0, 1);
      const value = clamp(fromShare(d.last), param.min, param.max);
      const landed = travel.snap ? travel.snap(value) : value;
      edit.drag(landed);
      if (!edit.mapping && !edit.linking) travel.along?.(landed, d.gesture);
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

  return { track, node, param, axis: travel.axis, edit, value: edit.value, link, marks, swing, held, title, handlers, typed, setTyped };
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
  // A click gives it the focus, and a number typed then goes into its value's field; Enter opens the field as it is.
  const onKeyDown = (e: React.KeyboardEvent) => {
    if (e.ctrlKey || e.metaKey || e.altKey || !(e.key === 'Enter' || /^[-+.,\d]$/.test(e.key))) return;
    e.preventDefault();
    e.stopPropagation();
    grip.setTyped(e.key === 'Enter' ? '' : e.key);
  };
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
          tabIndex={0}
          onKeyDown={onKeyDown}
          aria-label={param.name}
          aria-valuemin={param.min}
          aria-valuemax={param.max}
          aria-valuenow={grip.value}
          aria-valuetext={formatParam(param, grip.value)}
          title={grip.edit.linking || grip.edit.mapping ? grip.title : `${grip.title}\nTo set a number, click it and type`}
          {...grip.handlers}
        >
          {children}
        </div>
      </MidiLearnable>
      {beside}
    </div>
  );
}

/** A grip's value, to click and type into; `narrow` leaves out dB and octaves, for a place no wider than the number, and `shown` stands for
    the value where it has a name of its own, such as −∞ dB. */
export function GripValue({ grip, className, narrow, shown }: { grip: GripState; className?: string; narrow?: boolean; shown?: string }) {
  const { param, value, edit } = grip;
  const text = shown ?? formatParam(param, value);
  return (
    <ValueText
      className={className}
      text={narrow ? text.replace(/ (dB|oct)$/, '') : text}
      title={param.name}
      parse={(typed) => parseParam(param, typed)}
      hint={paramHint(param, value)}
      onSet={(v) => edit.set(v)}
      start={grip.typed}
      onDone={() => grip.setTyped(null)}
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
