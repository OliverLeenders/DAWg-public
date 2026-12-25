import { useRef, useState } from 'react';
import type { CurvePoint } from '../bridge/protocol';
import { manualPosition } from '../automation/automation';
import {
  addPoint,
  bendSegmentToPointer,
  curveCursor,
  deletePoints,
  handlePosition,
  hitCurve,
  hitLine,
  liveCurve,
  LINE_SLOP,
  movePoints,
  pointsInRect,
  pullPoint,
  type CurveMapping,
  straightenSegment,
} from '../pianoroll/curveEditing';
import { tickToX, xToTick, type View } from '../pianoroll/geometry';
import type { TempoMap } from '../time/tempoMap';
import { dispatch, newGestureId, useDawg } from '../store/store';
import { AUTOMATION_PAD } from './draw';
import { automationAt, type AutomationRow, type Lane } from './layout';
import { useClickCount } from '../timeline/useClickCount';

// Editing automation lanes in the arrangement (docs/design/phase10-automation.md, section 5), with the piano roll's
// curve tools: click selects a point, Shift toggles it, Alt+click or double-click on empty space adds one, dragging the line
// pulls one out of it, drag moves points (Ctrl/Cmd: off the grid), the handle between points bends a segment, dragging
// empty space box-selects points (Shift adds, and draws a box even from the line), and double-click or Delete removes
// points. A drag sends the curve as it goes, so it sounds while it moves, as one undo step.

interface Box {
  x0: number;
  y0: number;
  x1: number;
  y1: number;
}

/** Shows a drag's curve and sends it. */
type Send = (points: CurvePoint[]) => void;

type Drag =
  | { kind: 'points'; row: AutomationRow; points: CurvePoint[]; indices: number[]; grab: number; send: Send }
  | { kind: 'bend'; row: AutomationRow; points: CurvePoint[]; segment: number; grab: { x: number; y: number }; send: Send }
  | { kind: 'line'; row: AutomationRow; x: number; y: number; at: { time: number; value: number } }
  | { kind: 'band'; row: AutomationRow; box: Box; base: ReadonlySet<number> };

export interface AutomationPreview {
  laneId: number;
  points: CurvePoint[];
}

export function useAutomationEditing({
  lanes,
  view,
  scrollY,
  gridTicks,
  map,
}: {
  lanes: Lane[];
  view: View;
  scrollY: number;
  gridTicks: number;
  map: TempoMap;
}) {
  const types = useDawg((s) => s.nodeTypes);
  const [preview, setPreview] = useState<AutomationPreview | null>(null);
  const [selection, setSelection] = useState<{ laneId: number; indices: Set<number> } | null>(null);
  const [box, setBox] = useState<Box | null>(null);
  /** The cursor over an automation lane; null elsewhere, where the clips' editing sets it. */
  const [cursor, setCursor] = useState<string | null>(null);
  const clickCount = useClickCount();
  const drag = useRef<Drag | null>(null);

  const mapping = (row: AutomationRow): CurveMapping => {
    const top = row.top - scrollY + AUTOMATION_PAD;
    const span = Math.max(1, row.height - 2 * AUTOMATION_PAD);
    return {
      toX: (t) => tickToX(view, t),
      toY: (v) => top + (1 - v) * span,
      fromX: (x) => xToTick(view, x),
      fromY: (y) => 1 - (y - top) / span,
      min: 0,
      max: 1,
      maxTime: Number.MAX_SAFE_INTEGER,
      neutral: manualPosition(row.lane, row.track, types),
      snapTime: (t) => Math.max(0, map.snap(t, gridTicks, true)),
    };
  };

  const commit = (row: AutomationRow, points: CurvePoint[]) => {
    setPreview(null);
    dispatch({ command: 'setAutomationPoints', args: { trackId: row.track.id, laneId: row.lane.id, points } });
  };

  /** Shows a drag's curve and sends it, all under one gesture. */
  const live = (row: AutomationRow): Send => {
    const gesture = newGestureId();
    const args = { trackId: row.track.id, laneId: row.lane.id };
    const send = liveCurve(row.lane.points, (points) =>
      dispatch({ command: 'setAutomationPoints', args: { ...args, points } }, gesture),
    );
    return (points) => {
      setPreview({ laneId: row.lane.id, points });
      send(points);
    };
  };

  /** Handles a press in the lanes canvas; returns false when it isn't on an automation lane. */
  const onPointerDown = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (e.button !== 0) return false;
    const { offsetX: x, offsetY: y } = e.nativeEvent;
    const row = automationAt(lanes, y, scrollY);
    if (!row) return false;

    e.currentTarget.setPointerCapture(e.pointerId);
    const map = mapping(row);
    const points = row.lane.points;
    const hit = hitCurve(points, x, y, map);
    const clicks = clickCount(x, y);

    if (hit?.kind === 'point' && clicks >= 2) {
      const remaining = deletePoints(points, [hit.index]);
      setSelection(null);
      commit(row, remaining);
      return true;
    }

    if (hit?.kind === 'handle' && clicks >= 2) {
      commit(row, straightenSegment(points, hit.segment));
      return true;
    }

    if (hit?.kind === 'handle') {
      const handle = handlePosition(points, hit.segment, map);
      drag.current = {
        kind: 'bend',
        row,
        points,
        segment: hit.segment,
        grab: { x: x - handle.x, y: y - handle.y },
        send: live(row),
      };
      return true;
    }

    if (hit?.kind === 'point') {
      if (e.shiftKey) {
        const indices = selection?.laneId === row.lane.id ? new Set(selection.indices) : new Set<number>();
        if (indices.has(hit.index)) indices.delete(hit.index);
        else indices.add(hit.index);
        setSelection(indices.size > 0 ? { laneId: row.lane.id, indices } : null);
        return true;
      }
      const indices =
        selection?.laneId === row.lane.id && selection.indices.has(hit.index) ? [...selection.indices] : [hit.index];
      setSelection({ laneId: row.lane.id, indices: new Set(indices) });
      setCursor('grabbing');
      drag.current = { kind: 'points', row, points, indices, grab: hit.index, send: live(row) };
      return true;
    }

    if (e.altKey || clicks >= 2) {
      // Alt+click or a double-click on empty space adds a point, picked up right away.
      const added = addPoint(points, x, y, map, e.ctrlKey || e.metaKey);
      setSelection({ laneId: row.lane.id, indices: new Set([added.index]) });
      const send = live(row);
      send(added.points);
      setCursor('grabbing');
      drag.current = { kind: 'points', row, points: added.points, indices: [added.index], grab: added.index, send };
      return true;
    }

    const line = e.shiftKey ? null : hitLine(points, x, y, map);
    if (line) {
      setSelection(null);
      drag.current = { kind: 'line', row, x, y, at: line };
      return true;
    }

    // Empty space starts a box selection; Shift adds to the current selection.
    const base =
      e.shiftKey && selection?.laneId === row.lane.id ? new Set(selection.indices) : new Set<number>();
    if (!e.shiftKey) setSelection(null);
    const next = { x0: x, y0: y, x1: x, y1: y };
    setBox(next);
    drag.current = { kind: 'band', row, box: next, base };
    return true;
  };

  const onPointerMove = (e: React.PointerEvent<HTMLCanvasElement>) => {
    let d = drag.current;
    const { offsetX: x, offsetY: y } = e.nativeEvent;
    if (!d) {
      if (e.buttons !== 0) return false; // a clip's drag may cross the lane
      const row = automationAt(lanes, y, scrollY);
      setCursor(row ? (curveCursor(row.lane.points, x, y, mapping(row)) ?? 'default') : null);
      return row !== undefined;
    }

    if (d.kind === 'line') {
      if (Math.hypot(x - d.x, y - d.y) <= LINE_SLOP) return true;
      // The new point starts on the line, and the drag goes on as that point's.
      const { row } = d;
      const pulled = pullPoint(row.lane.points, d.at, mapping(row));
      d = { kind: 'points', row, points: pulled.points, indices: [pulled.index], grab: pulled.index, send: live(row) };
      drag.current = d;
      setCursor('grabbing');
    }

    if (d.kind === 'band') {
      // Keep the box in its lane: a selection belongs to one lane's points.
      const top = d.row.top - scrollY;
      const bottom = top + d.row.height;
      d.box = { ...d.box, x1: x, y1: Math.min(bottom, Math.max(top, y)) };
      setBox(d.box);
      return true;
    }

    if (d.kind === 'bend') {
      const bent = bendSegmentToPointer(d.points, d.segment, mapping(d.row), x, y, d.grab);
      d.send(bent.points);
      return true;
    }

    const moved = movePoints(d.points, d.indices, d.grab, x, y, mapping(d.row), e.ctrlKey || e.metaKey);
    d.send(moved.points);
    setSelection({ laneId: d.row.lane.id, indices: new Set(moved.indices) });
    return true;
  };

  const onPointerUp = () => {
    const d = drag.current;
    if (!d) return false;
    drag.current = null;
    if (d.kind === 'line') return true; // a click on the line
    if (d.kind === 'points') setCursor('grab');

    if (d.kind === 'band') {
      const inside = pointsInRect(d.row.lane.points, mapping(d.row), d.box.x0, d.box.y0, d.box.x1, d.box.y1);
      const indices = new Set([...d.base, ...inside]);
      setSelection(indices.size > 0 ? { laneId: d.row.lane.id, indices } : null);
      setBox(null);
    }

    setPreview(null); // every step was sent as it came
    return true;
  };

  /** Delete / Backspace removes the selected points; returns false when no points are selected. */
  const onKeyDown = (e: React.KeyboardEvent) => {
    if (!selection || (e.key !== 'Delete' && e.key !== 'Backspace')) return false;
    const row = lanes.flatMap((l) => l.automation).find((r) => r.lane.id === selection.laneId);
    if (!row) return false;
    e.preventDefault();
    commit(row, deletePoints(row.lane.points, [...selection.indices]));
    setSelection(null);
    return true;
  };

  /** The points to draw for a lane (the preview while editing). */
  const pointsOf = (row: AutomationRow) => (preview?.laneId === row.lane.id ? preview.points : row.lane.points);
  const selectedOf = (row: AutomationRow): ReadonlySet<number> =>
    selection?.laneId === row.lane.id ? selection.indices : new Set<number>();

  return {
    onPointerDown,
    onPointerMove,
    onPointerUp,
    onKeyDown,
    pointsOf,
    selectedOf,
    mapping,
    box,
    cursor,
    clearSelection: () => {
      setSelection(null);
      setBox(null);
    },
  };
}
