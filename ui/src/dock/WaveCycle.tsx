import { TICKS_PER_BEAT, type GraphNode } from '../bridge/protocol';
import { SINE } from '../graph/LfoShapeEditor';
import { evaluateCurve } from '../pianoroll/geometry';
import { useEngineTable } from './engineTables';
import { shapedCycle, TABLES, waveCycle, waveShapeOf, type WaveShape } from './oscillatorWave';

// The Oscillator's wave in 2D (its graph node and its panel): the one cycle it plays, its table's frames at the
// Position crossfaded, or its drawn curve, shaped as the engine does.

const POINTS = 256;

/** One cycle of what the oscillator plays at `position`, -1..1, or with other shaping than its own (`instead`); none for a
    file's table, whose frames the UI hasn't. */
export function cycleOf(node: GraphNode, position: number, count = POINTS, instead: Partial<WaveShape> = {}): number[] | undefined {
  if (node.fileId) return undefined;
  const shape = { ...waveShapeOf(node.params), position, ...instead };
  if (shape.table !== TABLES.drawn) return waveCycle(shape, count);
  const points = node.modulationShape && node.modulationShape.length > 0 ? node.modulationShape : SINE;
  return shapedCycle((t) => evaluateCurve(points, t * TICKS_PER_BEAT, 0), shape, count);
}

/** The height of zero and of a full value in the line's box of 100 by 30. */
const MIDDLE = 15;
const REACH = 12;

/** How far down its box the line is at a value, as a share of it. */
export const lineShare = (value: number) => (MIDDLE - value * REACH) / (2 * MIDDLE);

/** A cycle as a line filling its box of 100 by 30, closed on its first value. */
export const cyclePath = (values: number[]) =>
  [...values, values[0]].map((v, i) => `${i ? 'L' : 'M'}${((i / values.length) * 100).toFixed(2)} ${(MIDDLE - v * REACH).toFixed(2)}`).join('');

/** The cycle as a line around zero, filling its box, or "File" for a file's table. */
export function WaveCycle({ node, position, className }: { node: GraphNode; position: number; className?: string }) {
  useEngineTable(node.fileId ? TABLES.basic : waveShapeOf(node.params).table);
  const values = cycleOf(node, position);
  return (
    <svg className={`wave-cycle ${className ?? ''}`} viewBox="0 0 100 30" preserveAspectRatio="none" role="img" aria-label="The cycle it plays">
      <line x1={0} x2={100} y1={15} y2={15} className="wave-cycle-zero" />
      {values ? <path d={cyclePath(values)} className="wave-cycle-line" /> : <text x={50} y={19} className="wave-cycle-file">File</text>}
    </svg>
  );
}
