import { useStore } from '@xyflow/react';
import { NODE_TYPES, TICKS_PER_BEAT, type GraphNode, type NodeTypeInfo, type ResponseCurve } from '../bridge/protocol';
import { useResponse } from '../dock/analysis';
import { lfoEnvelope, lfoSynced } from './lfo';
import { IDENTITY, SINE } from './LfoShapeEditor';
import {
  adsrLine,
  adsrStages,
  frequencyAcross,
  randomLine,
  responseLine,
  sampleCurve,
  slewLines,
  zeroHeight,
  type Shape,
  type ShapePoint,
} from './modShapes';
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

/** The node types whose display is their frequency response, which the engine computes. */
const hasResponse = (type: string) => type === NODE_TYPES.filter || type === NODE_TYPES.eq;

/** The node types that have a display. */
export const hasDisplay = (type: string) =>
  hasResponse(type) ||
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
  /** Fill between the shape and its zero (or the bottom, with none), as an envelope's or a response's. */
  fill?: boolean;
  /** The colour: a modulation shape's (--mod) or an audio response's (the accent, as its panel draws it). */
  tone?: 'mod' | 'audio';
  label: string;
}

/** dB at the top and bottom of a response picture: the Filter's and EQ's panels' range. */
export const RESPONSE_RANGE = 24;

/** The display for a Filter or EQ from its response curve: 0 dB across the middle, faint marks at 100 Hz, 1k and 10k. */
export function responseDisplay(type: string, curve: ResponseCurve): Display {
  const eq = type === NODE_TYPES.eq;
  return {
    shape: {
      line: responseLine(curve.x, curve.y, RESPONSE_RANGE),
      zero: 0.5,
      marks: [100, 1000, 10000].map(frequencyAcross),
    },
    ...(curve.side ? { behind: responseLine(curve.x, curve.side, RESPONSE_RANGE) } : {}),
    fill: true,
    tone: 'audio',
    label: eq
      ? `The EQ's response, 20 Hz to 20 kHz, \u00b1${RESPONSE_RANGE} dB${curve.side ? ' (the side faint)' : ''}`
      : `The filter's response, 20 Hz to 20 kHz, \u00b1${RESPONSE_RANGE} dB`,
  };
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
  if (!readable) return null;
  if (hasResponse(node.type)) return <ResponseDisplay node={node} info={info} />;
  const display = displayFor(node, info);
  return display ? <Picture display={display} /> : null;
}

/** A Filter's or EQ's response, asked of the engine as its panel does, again only when a parameter changes. */
function ResponseDisplay({ node, info }: { node: GraphNode; info: NodeTypeInfo | undefined }) {
  const params = Object.fromEntries((info?.params ?? []).map((p) => [p.id, node.params[p.id] ?? p.default]));
  const curve = useResponse(node.type, params);
  return curve ? <Picture display={responseDisplay(node.type, curve)} /> : null;
}

function Picture({ display }: { display: Display }) {
  const { shape } = display;
  const y = (level: number) => INSET + (1 - level) * (HEIGHT - 2 * INSET);
  const line = toSvg(shape.line);
  const floor = y(shape.zero ?? 0);
  const first = shape.line[0]?.[0] ?? 0;
  const last = shape.line[shape.line.length - 1]?.[0] ?? 1;
  return (
    <svg
      className={`node-display${display.tone === 'audio' ? ' audio' : ''}`}
      viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
      preserveAspectRatio="none"
      role="img"
      aria-label={display.label}
    >
      <title>{display.label}</title>
      {shape.zero !== null && <line className="node-display-zero" x1={0} x2={WIDTH} y1={y(shape.zero)} y2={y(shape.zero)} />}
      {shape.marks.map((mark) => (
        <line key={mark} className="node-display-mark" x1={mark * WIDTH} x2={mark * WIDTH} y1={0} y2={HEIGHT} />
      ))}
      {display.fill && line && (
        <polygon className="node-display-fill" points={`${line} ${(last * WIDTH).toFixed(2)},${floor} ${(first * WIDTH).toFixed(2)},${floor}`} />
      )}
      {display.behind && <polyline className="node-display-behind" points={toSvg(display.behind)} />}
      <polyline className="node-display-line" points={line} />
    </svg>
  );
}
