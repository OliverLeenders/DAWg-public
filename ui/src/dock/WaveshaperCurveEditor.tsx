import { useEffect, useRef, useState, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { TICKS_PER_BEAT, type CurvePoint, type GraphNode, type Track } from '../bridge/protocol';
import { dispatch } from '../store/store';
import { evaluateCurve } from '../pianoroll/geometry';
import {
  addPoint,
  bendSegmentToPointer,
  deletePoints,
  handlePosition,
  handleTimeFor,
  hitCurve,
  moveLimits,
  movePoints,
  type CurveMapping,
  type CurveTarget,
  straightenSegment,
} from '../pianoroll/curveEditing';
import { drawnPoints, mirrored, pinOrigin, PLOT_PAD, positiveHalf, snapPoint, type Snap } from './waveshaper';

// The waveshaper's drawn curve (docs/design/waveshaper.md, S6, S12): an SVG over the panel's plot square, edited with
// the LFO shape editor's gestures. The curve is f(u) for the shaper's input u from -1
// to 1 (times 0..TICKS_PER_BEAT) and values -1..1; a commit dispatches setModulationShape, as the LFO's editor does.
// Symmetric, the editor shows only the positive half (u and values 0..1) filling the square, with its first point
// pinned at the origin. A point snaps to the grid, the other points' heights and the neutral line, each shown while it
// holds the point; Ctrl/Cmd moves it freely. A commit stores that half with its mirror image, so the whole curve always plays as drawn.

const cycle = TICKS_PER_BEAT;

const HINT =
  'Double-click adds a point, or deletes the one under it; drag moves it, snapping to the grid, the other points and the ' +
  'neutral line (Ctrl: freely); drag a handle to bend; double-click a handle to straighten';

export function WaveshaperCurveEditor({
  track,
  node,
  size,
  symmetric,
}: {
  track: Track;
  node: GraphNode;
  size: number;
  symmetric: boolean;
}) {
  const shown = (n: GraphNode) => (symmetric ? positiveHalf(drawnPoints(n)) : drawnPoints(n));
  const [points, setPoints] = useState<CurvePoint[]>(() => shown(node));
  const [selected, setSelected] = useState<ReadonlySet<number>>(new Set());
  const svg = useRef<SVGSVGElement>(null);
  const drag = useRef<
    | { kind: 'points'; start: CurvePoint[]; target: Extract<CurveTarget, { kind: 'point' }>; indices: number[]; moved: boolean }
    | { kind: 'bend'; target: Extract<CurveTarget, { kind: 'handle' }>; grab: { x: number; y: number } }
    | null
  >(null);
  const preview = useRef(points);
  const [guides, setGuides] = useState<Snap | null>(null);

  useEffect(() => {
    const next = shown(node);
    setPoints(next);
    preview.current = next;
    setSelected(new Set());
  }, [node.id, node.modulationShape, symmetric]);

  const commit = (next: CurvePoint[]) => {
    setPoints(next);
    preview.current = next;
    dispatch({
      command: 'setModulationShape',
      args: { trackId: track.id, nodeId: node.id, points: symmetric ? mirrored(next) : next },
    });
  };

  // Keeps the symmetric half's first point at the origin while it's dragged.
  const pinned = (next: CurvePoint[]) => (symmetric ? pinOrigin(next) : next);

  // Pixels within the square, the same mapping the panel's canvas uses.
  const inner = size - 2 * PLOT_PAD;
  const low = symmetric ? 0 : -1;
  const mapping: CurveMapping = {
    toX: (time) => PLOT_PAD + (time / cycle) * inner,
    toY: (value) => PLOT_PAD + ((1 - value) / (1 - low)) * inner,
    fromX: (x) => ((x - PLOT_PAD) / inner) * cycle,
    fromY: (y) => 1 - ((y - PLOT_PAD) / inner) * (1 - low),
    min: low,
    max: 1,
    maxTime: cycle,
    neutral: 0,
    anchorStart: symmetric,
    keepOrder: true,
  };

  const snapAt = (x: number, y: number, others: CurvePoint[], between?: [number, number]) =>
    snapPoint(mapping.fromX(x), mapping.fromY(y), low, inner, others, between);

  /** The mapping with the pointer held at a snapped position, so the position comes through exactly. */
  const held = (at: Snap): CurveMapping => ({ ...mapping, fromX: () => at.time, fromY: () => at.value });

  const add = (at: { x: number; y: number }, free: boolean) => {
    const added = addPoint(points, at.x, at.y, free ? mapping : held(snapAt(at.x, at.y, points)), free);
    setSelected(new Set([added.index]));
    commit(pinned(added.points));
  };

  const position = (e: ReactPointerEvent<SVGElement> | ReactMouseEvent<SVGElement>) => {
    const rect = svg.current?.getBoundingClientRect();
    if (!rect) return { x: 0, y: 0 };
    return { x: e.clientX - rect.left, y: e.clientY - rect.top };
  };

  const finish = (e?: ReactPointerEvent<SVGSVGElement>) => {
    const current = drag.current;
    if (!current) return;
    drag.current = null;
    setGuides(null);
    if (e && svg.current?.hasPointerCapture(e.pointerId)) svg.current.releasePointerCapture(e.pointerId);
    if (current.kind === 'points' && current.moved) commit(preview.current);
    if (current.kind === 'bend') commit(preview.current);
  };

  // Sampled, with each bent segment's control point included, so the path doesn't skip the bend.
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

  return (
    <svg
        ref={svg}
        className="waveshaper-editor"
        width={size}
        height={size}
        viewBox={`0 0 ${size} ${size}`}
        onPointerDown={(e) => {
          const at = position(e);
          const target = hitCurve(points, at.x, at.y, mapping);
          if (!target) {
            if (e.altKey) {
              add(at, e.ctrlKey || e.metaKey);
            } else {
              setSelected(new Set());
            }
            return;
          }
          if (target.kind === 'handle') {
            const handle = handlePosition(points, target.segment, mapping);
            drag.current = { kind: 'bend', target, grab: { x: at.x - handle.x, y: at.y - handle.y } };
          } else {
            const indices = e.shiftKey ? [...selected, target.index] : selected.has(target.index) ? [...selected] : [target.index];
            setSelected(new Set(indices));
            drag.current = { kind: 'points', start: points, target, indices, moved: false };
          }
          svg.current?.setPointerCapture(e.pointerId);
        }}
        onPointerMove={(e) => {
          const current = drag.current;
          if (!current) return;
          const at = position(e);
          if (current.kind === 'bend') {
            preview.current = pinned(bendSegmentToPointer(points, current.target.segment, mapping, at.x, at.y, current.grab).points);
          } else {
            // A point stops at its neighbours (keepOrder), so a drag never reorders the curve; it snaps between them.
            const { start, indices, target } = current;
            const free = e.ctrlKey || e.metaKey || (symmetric && target.index === 0);
            const [back, forward] = moveLimits(start, indices, mapping);
            const from = start[target.index][0];
            const snap = free ? null : snapAt(at.x, at.y, start.filter((_, i) => !indices.includes(i)), [from + back, from + forward]);
            const moved = movePoints(start, indices, target.index, at.x, at.y, snap ? held(snap) : mapping, true);
            // The move adds a difference to the value; at equal heights the segment between must be exactly flat.
            const point = moved.points[moved.indices[indices.indexOf(target.index)]];
            const landed = snap !== null && Math.abs(point[0] - snap.time) < 1 && Math.abs(point[1] - snap.value) < 1e-9;
            if (landed) point[1] = snap.value;
            setGuides(landed ? snap : null);
            preview.current = pinned(moved.points);
            setSelected(new Set(moved.indices));
            current.moved = true;
          }
          setPoints(preview.current);
        }}
        onDoubleClick={(e) => {
          const at = position(e);
          const target = hitCurve(points, at.x, at.y, mapping);
          if (target?.kind === 'point') {
            setSelected(new Set());
            commit(pinned(deletePoints(points, [target.index], mapping.anchorStart)));
          } else if (target?.kind === 'handle') {
            commit(straightenSegment(points, target.segment));
          } else if (!target && !e.altKey) {
            add(at, e.ctrlKey || e.metaKey);
          }
        }}
        onPointerUp={finish}
        onPointerCancel={() => finish()}
        onLostPointerCapture={() => finish()}
      >
        <title>{HINT}</title>
        {guides?.column !== undefined && (
          <line className="waveshaper-guide" x1={mapping.toX(guides.column)} x2={mapping.toX(guides.column)} y1={0} y2={size} />
        )}
        {guides?.row !== undefined && (
          <line className="waveshaper-guide" x1={0} x2={size} y1={mapping.toY(guides.row)} y2={mapping.toY(guides.row)} />
        )}
        {guides?.diagonal && (
          <line className="waveshaper-guide" x1={mapping.toX(0)} x2={mapping.toX(cycle)} y1={mapping.toY(low)} y2={mapping.toY(1)} />
        )}
        <path d={path} className="waveshaper-curve" />
        {points.map(([time, value], index) => (
          <circle
            key={`${index}-${time}`}
            cx={mapping.toX(time)}
            cy={mapping.toY(value)}
            r={selected.has(index) ? 4.5 : 3.5}
            className={selected.has(index) ? 'waveshaper-point selected' : 'waveshaper-point'}
          />
        ))}
        {points.slice(0, -1).map((point, index) => {
          if (point[1] === points[index + 1][1]) return null;
          const handle = handlePosition(points, index, mapping);
          return <circle key={`handle-${index}`} cx={handle.x} cy={handle.y} r={2} className="waveshaper-handle" />;
        })}
      </svg>
  );
}
