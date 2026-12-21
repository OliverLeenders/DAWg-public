import type { CurvePoint } from '../bridge/protocol';

// Snapping for the curve editors (CurveEditor.tsx): the LFO's shape, the Oscillator's drawn cycle, the Curve
// utility's remapping and the Waveshaper's drawn curve all snap a point the same way.

/** How near a point must come to a line to snap to it, in pixels. */
export const SNAP_PX = 6;

/** Quarters of an axis, its edges included: the grid every curve editor snaps to. */
export const QUARTERS = [0, 0.25, 0.5, 0.75, 1];

/** The plot a curve is drawn in: its value range, its length in ticks and its size in pixels, without its inset. */
export interface CurvePlot {
  low: number;
  high: number;
  maxTime: number;
  width: number;
  height: number;
}

/** What a point snaps to: grid columns (times), rows (values), and the neutral diagonal from (0, low) to (maxTime, high). */
export interface SnapLines {
  columns: number[];
  rows: number[];
  diagonal?: boolean;
}

/** The quarter grid of a plot, with the diagonal where the curve's neutral is output = input. */
export function quarterLines(plot: Pick<CurvePlot, 'low' | 'high' | 'maxTime'>, diagonal = false): SnapLines {
  return {
    columns: QUARTERS.map((part) => part * plot.maxTime),
    rows: QUARTERS.map((part) => plot.low + part * (plot.high - plot.low)),
    diagonal,
  };
}

/** Where a dragged point lands, and the lines it snapped to: a grid column's time, a height, the neutral diagonal. */
export interface Snap {
  time: number;
  value: number;
  column?: number;
  row?: number;
  diagonal?: boolean;
}

/**
 * Snaps a point to a plot's grid lines, the other points' heights and, where the plot has one, the neutral diagonal.
 * Of what is in reach, a crossing of two lines beats a single line, and the nearest wins. A position whose time another
 * point has is left out: the point would replace that one.
 *
 * @param others  The points that stay where they are.
 * @param between The times the point may take: a dragged one stays between its neighbours.
 */
export function snapCurvePoint(
  time: number,
  value: number,
  plot: CurvePlot,
  lines: SnapLines,
  others: CurvePoint[],
  between: [number, number] = [0, plot.maxTime],
): Snap {
  const { low, high, maxTime } = plot;
  time = Math.max(between[0], Math.min(between[1], time));
  const valueOn = (t: number) => low + (high - low) * (t / maxTime);
  const timeOn = (v: number) => Math.round(((v - low) / (high - low)) * maxTime);
  const dx = (t: number) => (Math.abs(t - time) / maxTime) * plot.width;
  const dy = (v: number) => (Math.abs(v - value) / (high - low)) * plot.height;

  const free = { time: Math.round(time), value: Math.max(low, Math.min(high, value)) };
  const columns = lines.columns.filter((t) => dx(t) <= SNAP_PX);
  const rows = [...lines.rows, ...others.map((p) => p[1])].filter((v) => dy(v) <= SNAP_PX);

  const crossings: Snap[] = columns.flatMap((column) =>
    rows.map((row) => ({ time: column, value: row, column, row, diagonal: lines.diagonal === true && valueOn(column) === row })),
  );
  const lineSnaps: Snap[] = [
    ...columns.map((column) => ({ ...free, time: column, column })),
    ...rows.map((row) => ({ ...free, value: row, row })),
  ];
  if (lines.diagonal) {
    crossings.push(
      ...columns.map((column) => ({ time: column, value: valueOn(column), column, diagonal: true })),
      ...rows.map((row) => ({ time: timeOn(row), value: row, row, diagonal: true })),
    );
    const onDiagonal = Math.round((free.time + timeOn(free.value)) / 2);
    lineSnaps.push({ time: onDiagonal, value: valueOn(onDiagonal), diagonal: true });
  }

  const taken = new Set(others.map((p) => p[0]));
  const distance = (s: Snap) => Math.hypot(dx(s.time), dy(s.value));
  const nearest = (snaps: Snap[]) =>
    snaps
      .filter((s) => s.time >= between[0] && s.time <= between[1] && !taken.has(s.time) && dx(s.time) <= SNAP_PX && dy(s.value) <= SNAP_PX)
      .sort((a, b) => distance(a) - distance(b))[0];
  return nearest(crossings) ?? nearest(lineSnaps) ?? free;
}
