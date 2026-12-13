import { useStore } from '@xyflow/react';
import { NODE_TYPES, TICKS_PER_BEAT, type GraphNode, type NodeTypeInfo } from '../bridge/protocol';
import { lfoEnvelope, lfoSynced } from './lfo';
import { IDENTITY, SINE } from './LfoShapeEditor';
import { adsrLine, adsrStages, randomLine, sampleCurve, slewLines, zeroHeight, type Shape, type ShapePoint } from './modShapes';
import { toPosition } from './params';

// A small picture of what a node does, under its ports in the graph (docs/design/node-displays.md): the modulation
// sources' shapes for now. It is drawn from the node's settings alone, so it costs nothing while the graph is open, and
// from the same geometry as the node's panel (modShapes), so the two always agree. Too far zoomed out to read, it
// is left out.

/** Below this zoom the picture is too small to read, so the node leaves it out. */
export const DISPLAY_MIN_ZOOM = 0.55;

const WIDTH = 100;
const HEIGHT = 30;
/** Room at the top and bottom, in the picture's units, so a line along an edge stays whole. */
const INSET = 2;

/** The node types that have a display. */
export const hasDisplay = (type: string) =>
  type === NODE_TYPES.lfo ||
  type === NODE_TYPES.adsr ||
  type === NODE_TYPES.modCurve ||
  type === NODE_TYPES.random ||
  type === NODE_TYPES.slew;

/** What a node's display shows: its lines (the first the main one, any others faint) and its zero and marks. */
export interface Display {
  shape: Shape;
  /** A faint line behind the shape: the Slew's input. */
  behind?: ShapePoint[];
  /** Fill under the shape down to its zero, as an envelope's. */
  fill?: boolean;
  label: string;
}

/** The display for a node, or null for one that has none. */
export function displayFor(node: GraphNode, info: NodeTypeInfo | undefined): Display | null {
  const param = (id: string) => info?.params.find((p) => p.id === id);
  const value = (id: string, fallback = 0) => node.params[id] ?? param(id)?.default ?? fallback;
  const position = (id: string) => {
    const p = param(id);
    return p ? toPosition(p, value(id)) : 0;
  };
  const shape = node.modulationShape && node.modulationShape.length > 0 ? node.modulationShape : null;

  if (node.type === NODE_TYPES.lfo) {
    const envelope = lfoEnvelope(node);
    return {
      shape: {
        line: sampleCurve(shape ?? SINE, TICKS_PER_BEAT),
        zero: zeroHeight(Math.round(value('zero', 1))),
        marks: envelope ? [Math.max(0, Math.min(1, value('sustain', 100) / 100))] : [],
      },
      label: envelope ? 'The LFO plays its shape once from each note, holding at the mark' : 'The LFO’s shape, one cycle',
    };
  }
  if (node.type === NODE_TYPES.modCurve) {
    return {
      shape: { line: sampleCurve(shape ?? IDENTITY, TICKS_PER_BEAT), zero: 0.5, marks: [0.5] },
      label: 'The Curve: its input across, its output up',
    };
  }
  if (node.type === NODE_TYPES.adsr) {
    const stages = adsrStages({
      delay: value('delayMs') > 0 ? position('delayMs') : 0,
      attack: position('attackMs'),
      hold: value('holdMs') > 0 ? position('holdMs') : 0,
      decay: position('decayMs'),
      release: position('releaseMs'),
    });
    const handle = (segment: string) => ({
      time: Math.max(0, Math.min(1, value(`${segment}HandleTime`, 50) / 100)),
      level: Math.max(0, Math.min(1, value(`${segment}HandleLevel`, 50) / 100)),
    });
    const sustain = Math.max(0, Math.min(1, value('sustain', 70) / 100));
    // The panel keeps room for each stage at its longest; a node this small stretches the envelope to fill its width.
    const end = Math.max(1e-6, stages.release);
    const line = adsrLine(stages, sustain, { attack: handle('attack'), decay: handle('decay'), release: handle('release') }, 24);
    return {
      shape: {
        line: line.map(([x, y]): ShapePoint => [x / end, y]),
        zero: 0,
        marks: [],
      },
      fill: true,
      label: 'The envelope: attack, decay, sustain and release',
    };
  }
  if (node.type === NODE_TYPES.random) {
    const mode = Math.round(value('mode', 1));
    const levels = Math.round(value('steps'));
    // The smoothing as a share of a step: of the rate when it runs free; tempo-synced, of a nominal half second.
    const stepMs = lfoSynced(node) ? 500 : Math.max(1, value('rateMs', 250));
    return {
      shape: {
        line: randomLine(mode, levels === 0 ? 0 : levels + 1, value('smoothMs') / stepMs, value('seed')),
        zero: zeroHeight(Math.round(value('zero', 1))),
        marks: [],
      },
      label: ['A new value on each trigger', 'A new value on each step', 'Gliding from value to value'][mode] ?? 'Random values',
    };
  }
  if (node.type === NODE_TYPES.slew) {
    const { input, output } = slewLines(value('riseMs', 100), value('fallMs', 100));
    return {
      shape: { line: output, zero: null, marks: [] },
      behind: input,
      label: 'The Slew: a jump up and back down (faint), and how its output follows',
    };
  }
  return null;
}

const toSvg = (line: ShapePoint[]) =>
  line.map(([x, y]) => `${(x * WIDTH).toFixed(2)},${(INSET + (1 - y) * (HEIGHT - 2 * INSET)).toFixed(2)}`).join(' ');

export function NodeDisplay({ node, info }: { node: GraphNode; info: NodeTypeInfo | undefined }) {
  const readable = useStore((s) => s.transform[2] >= DISPLAY_MIN_ZOOM);
  const display = readable ? displayFor(node, info) : null;
  if (!display) return null;
  const { shape } = display;
  const y = (level: number) => INSET + (1 - level) * (HEIGHT - 2 * INSET);
  const line = toSvg(shape.line);
  return (
    <svg className="node-display" viewBox={`0 0 ${WIDTH} ${HEIGHT}`} preserveAspectRatio="none" role="img" aria-label={display.label}>
      <title>{display.label}</title>
      {shape.zero !== null && <line className="node-display-zero" x1={0} x2={WIDTH} y1={y(shape.zero)} y2={y(shape.zero)} />}
      {shape.marks.map((mark) => (
        <line key={mark} className="node-display-mark" x1={mark * WIDTH} x2={mark * WIDTH} y1={0} y2={HEIGHT} />
      ))}
      {display.fill && <polygon className="node-display-fill" points={`${line} ${WIDTH},${y(0)} 0,${y(0)}`} />}
      {display.behind && <polyline className="node-display-behind" points={toSvg(display.behind)} />}
      <polyline className="node-display-line" points={line} />
    </svg>
  );
}
