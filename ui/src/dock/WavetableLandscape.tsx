import { useEffect, useMemo, useRef, useState } from 'react';
import { useEngineTable } from './engineTables';
import { frameCount, peakText, valueAt, waveCycle, type WaveShape } from './oscillatorWave';
import { facetsOf, fitBox, project, type Point2, type Projected } from './landscapeGeometry';

// A built-in table as a landscape (landscapeGeometry.ts), drawn on a canvas: the surface in facets, furthest first,
// shaded by height, and the cycle its Position plays as a bright line across it.

/** Rows along Position and points along the phase. */
const ROWS = 32;
const COLUMNS = 48;
const PEAK_COLUMNS = 144; // with a phase shape that has a peak, whose cycle has many waves
/** The played cycle's points. */
const LINE_POINTS = 256;
const MARGIN = 6;

/** One cycle at Position w (0..1), closed on its first value. */
function rowAt(shape: WaveShape, count: number, w: number) {
  const values = waveCycle(shape, count, w * (frameCount(shape.table) - 1));
  return [...values, values[0]];
}

/** `start` is the phase a note starts at, marked on the played cycle. */
export function WavetableLandscape({ shape, start }: { shape: WaveShape; start?: number }) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const [size, setSize] = useState({ width: 0, height: 0 });
  const { table, fold, phaseDistortion, phaseShape, feedback } = shape;
  const ready = useEngineTable(table);
  const columns = peakText(shape) ? PEAK_COLUMNS : COLUMNS;
  // The surface only changes with the table and its shaping, not with the Position.
  const rows = useMemo(
    () => Array.from({ length: ROWS + 1 }, (_, r) => rowAt({ table, fold, phaseDistortion, phaseShape, feedback, position: 0 }, columns, r / ROWS)),
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [table, fold, phaseDistortion, phaseShape, feedback, columns, ready],
  );

  useEffect(() => {
    const element = canvas.current;
    if (!element) return;
    const observer = new ResizeObserver(([entry]) =>
      setSize({ width: entry.contentRect.width, height: entry.contentRect.height }),
    );
    observer.observe(element);
    return () => observer.disconnect();
  }, []);

  useEffect(() => {
    const element = canvas.current;
    const context = element?.getContext('2d');
    if (!element || !context || size.width === 0 || size.height === 0) return;
    const ratio = window.devicePixelRatio || 1;
    element.width = Math.round(size.width * ratio);
    element.height = Math.round(size.height * ratio);
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, size.width, size.height);

    const style = getComputedStyle(element);
    const accent = style.getPropertyValue('--accent').trim() || '#6cf';
    const ground = style.getPropertyValue('--lcd').trim() || '#111';
    const edge = style.getPropertyValue('--border-strong').trim() || '#555';
    const fit = fitBox(size.width, size.height, MARGIN);
    const place = (p: Projected): Point2 => ({ x: fit.x + p.x * fit.scale, y: fit.y + p.y * fit.scale });
    const at = (t: number, v: number, w: number) => place(project(t, v, w));
    const polygon = (points: Point2[]) => {
      context.beginPath();
      points.forEach((p, i) => (i ? context.lineTo(p.x, p.y) : context.moveTo(p.x, p.y)));
      context.closePath();
    };

    // The box's floor, under the lowest the surface reaches.
    context.setLineDash([2, 3]);
    context.strokeStyle = edge;
    context.lineWidth = 1;
    polygon([at(0, -1, 0), at(1, -1, 0), at(1, -1, 1), at(0, -1, 1)]);
    context.stroke();
    context.setLineDash([]);

    // The played cycle in pieces, each painted in turn among the facets, just in front of the one it lies on.
    const w = Math.min(100, Math.max(0, shape.position)) / 100;
    const played = rowAt(shape, LINE_POINTS, w);
    const line = played.map((v, i) => project(i / LINE_POINTS, v, w));
    type Item = { depth: number; draw: () => void };
    const items: Item[] = facetsOf(rows, place).map((facet) => ({
      depth: facet.depth,
      draw: () => {
        polygon(facet.corners);
        context.globalAlpha = 1;
        context.fillStyle = ground;
        context.fill();
        // Lit from the left: a face rising along the phase is darker, one falling lighter, and higher is lighter.
        const light = 0.5 - 0.5 * Math.tanh(facet.slope / 6);
        context.globalAlpha = 0.06 + 0.22 * light + 0.12 * ((facet.height + 1) / 2);
        context.fillStyle = accent;
        context.fill();
        // The frame line along its far edge.
        context.globalAlpha = 0.4;
        context.strokeStyle = accent;
        context.lineWidth = 0.7;
        context.beginPath();
        context.moveTo(facet.corners[0].x, facet.corners[0].y);
        context.lineTo(facet.corners[1].x, facet.corners[1].y);
        context.stroke();
      },
    }));
    for (let i = 0; i < line.length - 1; i++) {
      const [a, b] = [line[i], line[i + 1]];
      items.push({
        depth: (a.depth + b.depth) / 2 - 0.02,
        draw: () => {
          const [p, q] = [place(a), place(b)];
          context.globalAlpha = 1;
          context.strokeStyle = accent;
          context.lineWidth = 1.8;
          context.lineCap = 'round';
          context.beginPath();
          context.moveTo(p.x, p.y);
          context.lineTo(q.x, q.y);
          context.stroke();
        },
      });
    }
    items.sort((a, b) => b.depth - a.depth).forEach((item) => item.draw());
    context.globalAlpha = 1;
    if (start !== undefined) {
      const dot = at(start, valueAt(played.slice(0, -1), start), w);
      context.fillStyle = ground;
      context.strokeStyle = style.getPropertyValue('--text').trim() || '#fff';
      context.lineWidth = 2;
      context.beginPath();
      context.arc(dot.x, dot.y, 3.5, 0, 2 * Math.PI);
      context.fill();
      context.stroke();
    }
    // The rows change with the table and its shaping; the shape itself is a new object at every render.
  }, [rows, shape.position, start, size]);

  return <canvas ref={canvas} className="osc-wave-landscape" />;
}
