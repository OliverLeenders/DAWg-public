import {
  useEffect,
  useRef,
  useState,
  type MouseEvent as ReactMouseEvent,
  type PointerEvent as ReactPointerEvent,
  type ReactNode,
} from 'react';
import { TICKS_PER_BEAT, type CurvePoint } from '../bridge/protocol';
import { newGestureId } from '../store/store';
import { evaluateCurve } from '../pianoroll/geometry';
import {
  addPoint,
  bendSegmentToPointer,
  curveCursor,
  deletePoints,
  handlePosition,
  handleTimeFor,
  hitCurve,
  hitLine,
  liveCurve,
  LINE_SLOP,
  moveLimits,
  movePoints,
  pullPoint,
  type CurveMapping,
  type CurveTarget,
  straightenSegment,
} from '../pianoroll/curveEditing';
import { quarterLines, snapCurvePoint, type CurvePlot, type Snap } from './curveSnap';

// The one-cycle curve editor (docs/design/modulation.md, M4): an LFO's shape, an Oscillator's drawn cycle, a Curve
// utility's remapping and a Waveshaper's drawn curve. It draws in pixels, so points and handles stay round however its
// box is stretched. A point that is added or dragged snaps, within 6 px, to the quarter grid, the other points' heights
// and the neutral line (a height, or for a remapping the diagonal where output equals input); the lines that hold it
// light up, and Ctrl/Cmd places it freely. A drag never reorders the points: they stop just short of their neighbours.
// A drag sends the curve as it goes, so it sounds while it moves: every step carries the drag's gesture id, which makes
// the steps one undo step, and the command queue drops a step still waiting when a newer one comes. Dragging the line
// itself pulls a new point out of it, as dragging the EQ's line adds a band. The cursor tells what a press would take.

const cycle = TICKS_PER_BEAT;

/** The gestures, shown under or over every curve editor. */
export const CURVE_HINT =
  'Drag the line or double-click to add a point; double-click a point to delete it; click selects, Shift selects more; drag moves it, snapping ' +
  'to the grid, the other points and the neutral line (Ctrl: freely); drag a handle to bend; double-click a handle to ' +
  'straighten';

/** The default inset from the box's edges, in pixels, so points and the curve stay clear of the border. */
const PAD = 6;

export interface CurveEditorProps {
  /** The points the editor shows; it keeps its own copy while editing. */
  points: CurvePoint[];
  /** What makes the editor take `points` again (the node, its stored shape) and clear its selection. */
  sync: readonly unknown[];
  /** Called with the edited points: once for a click's edit, and at every step of a drag, with the drag's gesture. */
  onCommit: (points: CurvePoint[], gesture?: string) => void;
  /** The value at the bottom; the top is 1. */
  low?: number;
  /** The first point stays at time 0 and moves only freely (a symmetric Waveshaper's origin). */
  anchorStart?: boolean;
  /** Applied to the points after every edit (a symmetric Waveshaper keeps its first point at the origin). */
  pin?: (points: CurvePoint[]) => CurvePoint[];
  /** The neutral line is the diagonal, output = input, rather than the zero height. */
  diagonal?: boolean;
  /** A fixed size in pixels; without it, the editor fills its box (sized by CSS) and follows it. */
  size?: { width: number; height: number };
  /** The inset from the box's edges, in pixels. */
  pad?: number;
  className?: string;
  /** Lines drawn under the curve, given the mapping from curve to pixels. */
  background?: (mapping: CurveMapping, size: { width: number; height: number }) => ReactNode;
}

export function CurveEditor({
  points: source,
  sync,
  onCommit,
  low = -1,
  anchorStart = false,
  pin = (next) => next,
  diagonal = false,
  size: fixed,
  pad = PAD,
  className,
  background,
}: CurveEditorProps) {
  const [points, setPoints] = useState<CurvePoint[]>(source);
  const [selected, setSelected] = useState<ReadonlySet<number>>(new Set());
  const [measured, setMeasured] = useState({ width: 0, height: 0 });
  const [guides, setGuides] = useState<Snap | null>(null);
  const [cursor, setCursor] = useState('crosshair');
  const svg = useRef<SVGSVGElement>(null);
  const drag = useRef<
    | {
        kind: 'points';
        start: CurvePoint[];
        target: Extract<CurveTarget, { kind: 'point' }>;
        indices: number[];
        send: (points: CurvePoint[]) => void;
      }
    | { kind: 'bend'; target: Extract<CurveTarget, { kind: 'handle' }>; grab: { x: number; y: number }; send: (points: CurvePoint[]) => void }
    | { kind: 'line'; press: { x: number; y: number }; at: { time: number; value: number } }
    | null
  >(null);
  const preview = useRef(points);
  /** Where a press landed, until the pointer leaves it. */
  const pressedAt = useRef<{ x: number; y: number } | null>(null);
  /** Whether the stored curve came back during the drag, so the drag's end shows it (as the command anchored it). */
  const missed = useRef(false);

  // The stored curve comes back after each step of a drag; the drag's own points stay until it ends.
  useEffect(() => {
    if (drag.current) {
      missed.current = true;
      return;
    }
    setPoints(source);
    preview.current = source;
    setSelected(new Set());
  }, sync);

  useEffect(() => {
    const element = svg.current;
    if (!element || fixed) return;
    const update = () => {
      const bounds = element.getBoundingClientRect();
      setMeasured({ width: bounds.width, height: bounds.height });
    };
    update();
    const observer = new ResizeObserver(update);
    observer.observe(element);
    return () => observer.disconnect();
  }, [fixed !== undefined]);

  const size = fixed ?? measured;
  const plot: CurvePlot = {
    low,
    high: 1,
    maxTime: cycle,
    width: Math.max(1, size.width - 2 * pad),
    height: Math.max(1, size.height - 2 * pad),
  };
  const mapping: CurveMapping = {
    toX: (time) => pad + (time / cycle) * plot.width,
    toY: (value) => pad + ((1 - value) / (1 - low)) * plot.height,
    fromX: (x) => ((x - pad) / plot.width) * cycle,
    fromY: (y) => 1 - ((y - pad) / plot.height) * (1 - low),
    min: low,
    max: 1,
    maxTime: cycle,
    neutral: 0,
    anchorStart,
  };
  const lines = quarterLines(plot, diagonal);

  const commit = (next: CurvePoint[]) => {
    setPoints(next);
    preview.current = next;
    onCommit(next);
  };

  /** Sends a drag's steps, all with its gesture, but not one that leaves the curve as it was. */
  const sender = () => {
    const gesture = newGestureId();
    return liveCurve(points, (next) => onCommit(next, gesture));
  };

  const snapAt = (x: number, y: number, others: CurvePoint[], between?: [number, number]) =>
    snapCurvePoint(mapping.fromX(x), mapping.fromY(y), plot, lines, others, between);

  /** The mapping with the pointer held at a snapped position, so the position comes through exactly. */
  const held = (at: Snap): CurveMapping => ({ ...mapping, fromX: () => at.time, fromY: () => at.value });

  const add = (at: { x: number; y: number }, free: boolean) => {
    const added = addPoint(points, at.x, at.y, free ? mapping : held(snapAt(at.x, at.y, points)), free);
    setSelected(new Set([added.index]));
    commit(pin(added.points));
  };

  const position = (e: ReactPointerEvent<SVGElement> | ReactMouseEvent<SVGElement>) => {
    const rect = svg.current?.getBoundingClientRect();
    if (!rect) return { x: 0, y: 0 };
    return { x: e.clientX - rect.left, y: e.clientY - rect.top };
  };

  /** What a press here would do. The anchored first point is pinned, so it can't even move vertically. */
  const cursorAt = (x: number, y: number) => {
    const over = curveCursor(points, x, y, mapping);
    return over === 'ns-resize' ? 'default' : (over ?? 'crosshair');
  };

  const finish = (e?: ReactPointerEvent<SVGSVGElement>) => {
    const current = drag.current;
    if (!current) return;
    drag.current = null;
    setGuides(null);
    if (current.kind === 'points') setCursor('grab');
    if (e && svg.current?.hasPointerCapture(e.pointerId)) svg.current.releasePointerCapture(e.pointerId);
    // Every step was sent as it came. The stored curve so far replaces the drag's points; a later one still on its way
    // replaces it in turn.
    if (missed.current) {
      setPoints(source);
      preview.current = source;
    }
    missed.current = false;
  };

  const press = (e: ReactPointerEvent<SVGSVGElement>) => {
    const at = position(e);
    pressedAt.current = at;
    const target = hitCurve(points, at.x, at.y, mapping);
    if (!target) {
      if (e.altKey) {
        add(at, e.ctrlKey || e.metaKey);
        return;
      }
      setSelected(new Set());
      const line = hitLine(points, at.x, at.y, mapping);
      if (!line) return;
      missed.current = false;
      drag.current = { kind: 'line', press: at, at: line };
      svg.current?.setPointerCapture(e.pointerId);
      return;
    }
    if (target.kind === 'handle') {
      const handle = handlePosition(points, target.segment, mapping);
      missed.current = false;
      drag.current = { kind: 'bend', target, grab: { x: at.x - handle.x, y: at.y - handle.y }, send: sender() };
    } else {
      const indices = e.shiftKey ? [...selected, target.index] : selected.has(target.index) ? [...selected] : [target.index];
      setSelected(new Set(indices));
      missed.current = false;
      drag.current = { kind: 'points', start: points, target, indices, send: sender() };
      if (!(anchorStart && target.index === 0)) setCursor('grabbing');
    }
    svg.current?.setPointerCapture(e.pointerId);
  };

  const move = (e: ReactPointerEvent<SVGSVGElement>) => {
    const at = position(e);
    let current = drag.current;
    if (!current) {
      setCursor(cursorAt(at.x, at.y));
      return;
    }
    // A press can bring a move without any: it changes nothing yet.
    if (pressedAt.current && pressedAt.current.x === at.x && pressedAt.current.y === at.y) return;
    pressedAt.current = null;
    if (current.kind === 'line') {
      if (Math.hypot(at.x - current.press.x, at.y - current.press.y) <= LINE_SLOP) return;
      // The new point starts on the line, and the drag goes on as that point's.
      const added = pullPoint(points, current.at, mapping);
      current = {
        kind: 'points',
        start: added.points,
        target: { kind: 'point', index: added.index },
        indices: [added.index],
        send: sender(),
      };
      drag.current = current;
      setCursor('grabbing');
    }
    if (current.kind === 'bend') {
      preview.current = pin(bendSegmentToPointer(points, current.target.segment, mapping, at.x, at.y, current.grab).points);
    } else {
      // A point stops at its neighbours (moveLimits) and snaps between them.
      const { start, indices, target } = current;
      const free = e.ctrlKey || e.metaKey || (anchorStart && target.index === 0);
      const [back, forward] = moveLimits(start, indices, mapping);
      const from = start[target.index][0];
      const snap = free ? null : snapAt(at.x, at.y, start.filter((_, i) => !indices.includes(i)), [from + back, from + forward]);
      const moved = movePoints(start, indices, target.index, at.x, at.y, snap ? held(snap) : mapping, true);
      // The move adds a difference to the value; at equal heights the segment between must be exactly flat.
      const point = moved.points[moved.indices[indices.indexOf(target.index)]];
      const landed = snap !== null && Math.abs(point[0] - snap.time) < 1 && Math.abs(point[1] - snap.value) < 1e-9;
      if (landed) point[1] = snap.value;
      setGuides(landed ? snap : null);
      preview.current = pin(moved.points);
      setSelected(new Set(moved.indices));
    }
    setPoints(preview.current);
    current.send(preview.current);
  };

  const doubleClick = (e: ReactMouseEvent<SVGSVGElement>) => {
    const at = position(e);
    const target = hitCurve(points, at.x, at.y, mapping);
    // The pointer was captured by the press, so a double-click on a handle or a point arrives here too.
    if (target?.kind === 'point') {
      setSelected(new Set());
      commit(pin(deletePoints(points, [target.index], anchorStart)));
    } else if (target?.kind === 'handle') {
      commit(straightenSegment(points, target.segment));
    } else if (!target && !e.altKey) {
      add(at, e.ctrlKey || e.metaKey);
    }
  };

  // Sampled, with each point and each bent segment's control point included, so the path doesn't skip the bend.
  const times = new Set<number>();
  for (let i = 0; i <= 200; i++) times.add((i / 200) * cycle);
  for (let i = 0; i + 1 < points.length; i++) {
    times.add(points[i][0]);
    if (points[i][1] !== points[i + 1][1]) times.add(handleTimeFor(points, i));
  }
  const path = [...times]
    .sort((a, b) => a - b)
    .map((time, index) => `${index === 0 ? 'M' : 'L'} ${mapping.toX(time)} ${mapping.toY(evaluateCurve(points, time, 0))}`)
    .join(' ');
  const ready = size.width > 2 * pad && size.height > 2 * pad;

  return (
    <svg
      ref={svg}
      className={`curve-editor ${className ?? ''}`}
      width={fixed?.width}
      height={fixed?.height}
      style={{ cursor }}
      viewBox={ready ? `0 0 ${size.width} ${size.height}` : undefined}
      onPointerDown={press}
      onPointerMove={move}
      onDoubleClick={doubleClick}
      onPointerUp={finish}
      onPointerCancel={() => finish()}
      onLostPointerCapture={() => finish()}
    >
      <title>{CURVE_HINT}</title>
      {ready && (
        <>
          {background?.(mapping, size)}
          {guides?.column !== undefined && (
            <line className="curve-guide" x1={mapping.toX(guides.column)} x2={mapping.toX(guides.column)} y1={0} y2={size.height} />
          )}
          {guides?.row !== undefined && (
            <line className="curve-guide" x1={0} x2={size.width} y1={mapping.toY(guides.row)} y2={mapping.toY(guides.row)} />
          )}
          {guides?.diagonal && (
            <line className="curve-guide" x1={mapping.toX(0)} x2={mapping.toX(cycle)} y1={mapping.toY(low)} y2={mapping.toY(1)} />
          )}
          <path d={path} className="curve-line" />
          {points.map(([time, value], index) => (
            <circle
              key={`${index}-${time}`}
              cx={mapping.toX(time)}
              cy={mapping.toY(value)}
              r={selected.has(index) ? 4.5 : 3.5}
              className={selected.has(index) ? 'curve-point selected' : 'curve-point'}
            />
          ))}
          {points.slice(0, -1).map((point, index) => {
            if (point[1] === points[index + 1][1]) return null;
            const handle = handlePosition(points, index, mapping);
            return <circle key={`handle-${index}`} cx={handle.x} cy={handle.y} r={2} className="curve-handle" />;
          })}
        </>
      )}
    </svg>
  );
}
