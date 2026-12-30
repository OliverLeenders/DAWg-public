import { TICKS_PER_BEAT, type GraphNode } from '../bridge/protocol';
import { SINE } from '../graph/LfoShapeEditor';
import { evaluateCurve } from '../pianoroll/geometry';
import { useEngineTable } from './engineTables';
import { TABLES, waveCycle, waveShapeOf } from './oscillatorWave';

// The Oscillator's wave in 2D (its graph node and its panel): the one cycle it plays, its table's frames at the
// Position crossfaded, or its drawn curve.

const POINTS = 256;

/** One cycle of what the oscillator plays at `position`, -1..1; none for a file's table, whose frames the UI hasn't. */
export function cycleOf(node: GraphNode, position: number, count = POINTS): number[] | undefined {
  if (node.fileId) return undefined;
  const shape = { ...waveShapeOf(node.params), position };
  if (shape.table !== TABLES.drawn) return waveCycle(shape, count);
  const points = node.modulationShape && node.modulationShape.length > 0 ? node.modulationShape : SINE;
  return Array.from({ length: count }, (_, i) => evaluateCurve(points, (i / count) * TICKS_PER_BEAT, 0));
}

/** The cycle as a line around zero, filling its box, or "File" for a file's table. */
export function WaveCycle({ node, position, className }: { node: GraphNode; position: number; className?: string }) {
  useEngineTable(node.fileId ? TABLES.basic : waveShapeOf(node.params).table);
  const values = cycleOf(node, position);
  const path = values
    ? [...values, values[0]].map((v, i) => `${i ? 'L' : 'M'}${((i / values.length) * 100).toFixed(2)} ${(15 - v * 12).toFixed(2)}`).join('')
    : '';
  return (
    <svg className={`wave-cycle ${className ?? ''}`} viewBox="0 0 100 30" preserveAspectRatio="none" role="img" aria-label="The cycle it plays">
      <line x1={0} x2={100} y1={15} y2={15} className="wave-cycle-zero" />
      {values ? <path d={path} className="wave-cycle-line" /> : <text x={50} y={19} className="wave-cycle-file">File</text>}
    </svg>
  );
}
