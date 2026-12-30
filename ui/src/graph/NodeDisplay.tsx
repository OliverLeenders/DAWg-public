import { useStore } from '@xyflow/react';
import { NODE_TYPES, TICKS_PER_BEAT, type GraphNode, type NodeTypeInfo, type ResponseCurve } from '../bridge/protocol';
import { useResponse } from '../dock/analysis';
import { arpBars, arpSteps, arpStepsShown, EXAMPLE_KEYS, type PatternBar } from '../dock/arpPattern';
import { transfer as crushed } from '../dock/bitCrusher';
import { patternName, shownSteps, stepBars } from '../dock/stepGrid';
import { CLOSED_DB, expanderGainChangeDb, gateFloorDb } from '../dock/dynamicsCurves';
import { outputRange } from '../dock/SaturatorPanel';
import { lfoEnvelope, lfoSynced } from './lfo';
import { IDENTITY, SINE } from './LfoShapeEditor';
import {
  adsrLine,
  adsrStages,
  stagesLine,
  stagesPoints,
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
import { stepLine, stepParam, stepsOf } from './stepShape';

// A small picture of what a node does, under its ports in the graph (docs/design/node-displays.md): the modulation
// sources' shapes for now. It is drawn from the node's settings alone, so it costs nothing while the graph is open, and
// from the same geometry as the node's panel (modShapes), so the two always agree. Too far zoomed out to read, it
// is left out, but keeps its place, so that a node measures the same at every zoom.

/** Below this zoom the picture is too small to read, so the node leaves its place empty. */
export const DISPLAY_MIN_ZOOM = 0.55;

const WIDTH = 100;
const HEIGHT = 30;
/** A transfer curve's height: taller, so its slopes read (the node's CSS matches). */
const TRANSFER_HEIGHT = 48;
/** Room at the top and bottom, in the picture's units, so a line along an edge stays whole. */
const INSET = 2;

/** The node types whose display is their frequency response, which the engine computes. */
const hasFrequencyResponse = (type: string) => type === NODE_TYPES.filter || type === NODE_TYPES.eq;
/** The shapers and the Compressor: their transfer curve, which the engine computes. */
const hasTransferResponse = (type: string) =>
  type === NODE_TYPES.saturator || type === NODE_TYPES.clipper || type === NODE_TYPES.waveshaper || type === NODE_TYPES.compressor;
/** The node types whose display asks the engine for its curve. */
const hasResponse = (type: string) => hasFrequencyResponse(type) || hasTransferResponse(type);

/** The node types whose display takes the taller box: the transfer curves and the note patterns. */
export const isTall = (type: string) =>
  hasTransferResponse(type) ||
  type === NODE_TYPES.gate ||
  type === NODE_TYPES.expander ||
  type === NODE_TYPES.bitcrusher ||
  type === NODE_TYPES.arpeggiator ||
  type === NODE_TYPES.stepSequencer;

/** The node types that have a display. */
export const hasDisplay = (type: string) =>
  hasResponse(type) ||
  type === NODE_TYPES.gate ||
  type === NODE_TYPES.expander ||
  type === NODE_TYPES.bitcrusher ||
  type === NODE_TYPES.arpeggiator ||
  type === NODE_TYPES.stepSequencer ||
  type === NODE_TYPES.lfo ||
  type === NODE_TYPES.adsr ||
  type === NODE_TYPES.stages ||
  type === NODE_TYPES.steps ||
  type === NODE_TYPES.modCurve ||
  type === NODE_TYPES.random ||
  type === NODE_TYPES.slew ||
  type === NODE_TYPES.noise;

/** What a node's display shows: its lines (the first the main one, any others faint) and its zero and marks. */
export interface Display {
  shape: Shape;
  /** A faint line behind the shape: the Slew's input. */
  behind?: ShapePoint[];
  /** Fill between the shape and its zero (or the bottom, with none), as an envelope's or a response's. */
  fill?: boolean;
  /** The colour: a modulation shape's (--mod) or an audio response's (the accent, as its panel draws it). */
  tone?: 'mod' | 'audio';
  /** A transfer curve, input across and output up, which takes a taller box so its slopes read. */
  transfer?: boolean;
  /** Notes in place of a line: a pattern, in the taller box, from the top down (PatternBar). */
  bars?: PatternBar[];
  label: string;
}

/** dB at the top and bottom of a response picture: the Filter's and EQ's panels' range. */
export const RESPONSE_RANGE = 24;

/** The Compressor's, Gate's and Expander's levels, bottom to top of their pictures, as on their panels. */
export const COMPRESSOR_DB = [-60, 6] as const;
export const GATE_DB = [CLOSED_DB, 6] as const;

const across = (value: number, [low, high]: readonly [number, number]) => (value - low) / (high - low);

/** A transfer curve's display: output over input, the identity dashed behind, as its panel draws it. */
function transferPicture(line: ShapePoint[], identity: ShapePoint[], zero: number | null, label: string): Display {
  return { shape: { line, zero, marks: zero === null ? [] : [0.5] }, behind: identity, tone: 'audio', transfer: true, label };
}

/**
 * The display for a shaper or the Compressor from the transfer curve the engine gives its panel. The shapers' curves run
 * over -1..1 in and out, the output axis following the curve's peak as the panels' do (never under 1 but on the
 * Saturator's, whose panel zooms in); the Compressor's over -60..6 dB in and out.
 */
export function transferDisplay(type: string, curve: ResponseCurve): Display {
  if (type === NODE_TYPES.compressor) {
    const line = curve.x.map((x, i): ShapePoint => [across(x, COMPRESSOR_DB), across(curve.y[i], COMPRESSOR_DB)]);
    return transferPicture(line, [[0, 0], [1, 1]], null, 'The compressor\u2019s curve: input level across, output up, -60 to +6 dB');
  }
  const peak = outputRange(curve.y);
  const range = type === NODE_TYPES.saturator ? peak : Math.max(1, peak);
  const line = curve.x.map((x, i): ShapePoint => [(x + 1) / 2, (curve.y[i] / range + 1) / 2]);
  const identity: ShapePoint[] = [[0, (1 - 1 / range) / 2], [1, (1 + 1 / range) / 2]];
  return transferPicture(line, identity, 0.5, `The transfer curve: input across, output up${range === 1 ? '' : `, \u00b1${range}`}`);
}

/** The Gate's and Expander's curves, as their panel computes them: the Gate at its open threshold, the Expander with its knee. */
export function dynamicsDisplay(type: string, value: (id: string) => number): Display {
  const threshold = value('threshold');
  const range = value('range');
  const at = (db: number) => across(db, GATE_DB);
  const identity: ShapePoint[] = [[0, 0], [1, 1]];
  if (type === NODE_TYPES.gate) {
    const floor = gateFloorDb(range);
    const closed = (db: number) => (floor === -Infinity ? 0 : Math.max(0, at(db + floor)));
    const line: ShapePoint[] = [[0, closed(GATE_DB[0])], [at(threshold), closed(threshold)], [at(threshold), at(threshold)], [1, 1]];
    return transferPicture(line, identity, null, 'The gate\u2019s curve: closed below the threshold, open above');
  }
  const ratio = value('ratio');
  const line: ShapePoint[] = [];
  for (let db = GATE_DB[0]; db <= GATE_DB[1]; db += 1) line.push([at(db), Math.max(0, at(db + expanderGainChangeDb(db, threshold, ratio, range)))]);
  return transferPicture(line, identity, null, 'The expander\u2019s curve: input level across, output up');
}

/** The Bit Crusher's staircase, as its panel draws it: each value held until the next. */
export function crusherDisplay(params: Record<string, number>): Display {
  const samples = 160;
  const line: ShapePoint[] = [];
  let previous = 0;
  for (let i = 0; i <= samples; i++) {
    const x = -1 + (2 * i) / samples;
    const y = Math.max(-1, Math.min(1, crushed(x, params)));
    if (i > 0) line.push([(x + 1) / 2, (previous + 1) / 2]);
    line.push([(x + 1) / 2, (y + 1) / 2]);
    previous = y;
  }
  return transferPicture(line, [[0, 0], [1, 1]], 0.5, 'The bit crusher\u2019s steps: input across, output up');
}

const noShape: Shape = { line: [], zero: null, marks: [] };

/** The Arpeggiator's pattern from C E G, as its panel shows until keys are held: mode, octaves, gate and swing. */
export function arpDisplay(value: (id: string) => number): Display {
  const mode = Math.round(value('mode'));
  const octaves = Math.round(value('octaves'));
  const steps = arpSteps(EXAMPLE_KEYS, mode, octaves, arpStepsShown(mode, EXAMPLE_KEYS.length, octaves));
  const beats = steps.length;
  return {
    shape: { ...noShape, marks: Array.from({ length: Math.floor((beats - 1) / 4) }, (_, i) => ((i + 1) * 4) / beats) },
    bars: arpBars(steps, value('gate') / 100, value('swing') / 100),
    label: 'The arpeggio from C E G: time across, pitch up',
  };
}

/** The step sequencer's first pattern, as its panel's grid: rows down, steps across, brighter for louder. */
export function sequencerDisplay(node: GraphNode): Display | null {
  const steps = node.steps;
  if (!steps || steps.patterns.length === 0) return null;
  const count = shownSteps(steps, 0);
  return {
    shape: { ...noShape, marks: Array.from({ length: Math.floor((count - 1) / 4) }, (_, i) => ((i + 1) * 4) / count) },
    bars: stepBars(steps, 0),
    label: `Pattern ${patternName(0)}: rows down, steps across${steps.patterns.length > 1 ? ` (of ${steps.patterns.length} patterns)` : ''}`,
  };
}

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

/** How fast each of the Noise's colours falls, in dB an octave: white, pink and brown. */
export const NOISE_SLOPES = [0, -3, -6];
const NOISE_NAMES = ['White', 'Pink', 'Brown'];
/** dB from the top of the Noise's picture to its bottom: brown's fall over the ten octaves shown, with a little room. */
const NOISE_RANGE = 70;

/** The Noise's spectrum for its colour (C1): level up over 20 Hz to 20 kHz across, a straight line on these log axes,
    flat for white and falling 3 or 6 dB an octave for pink and brown. */
export function noiseDisplay(colour: number): Display {
  const index = Math.max(0, Math.min(NOISE_SLOPES.length - 1, Math.round(colour)));
  const slope = NOISE_SLOPES[index];
  const octaves = Math.log2(1000);
  const top = 0.9;
  return {
    shape: {
      line: [0, 1].map((x): ShapePoint => [x, top + (slope * octaves * x) / NOISE_RANGE]),
      zero: null,
      marks: [100, 1000, 10000].map(frequencyAcross),
    },
    fill: true,
    tone: 'audio',
    label:
      slope === 0
        ? `${NOISE_NAMES[index]} noise: the same level at every frequency, 20 Hz to 20 kHz`
        : `${NOISE_NAMES[index]} noise: falling ${-slope} dB an octave, 20 Hz to 20 kHz`,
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

  if (node.type === NODE_TYPES.gate || node.type === NODE_TYPES.expander) return dynamicsDisplay(node.type, (id) => value(id));
  if (node.type === NODE_TYPES.noise) return noiseDisplay(value('colour'));
  if (node.type === NODE_TYPES.arpeggiator) return arpDisplay((id) => value(id));
  if (node.type === NODE_TYPES.stepSequencer) return sequencerDisplay(node);
  if (node.type === NODE_TYPES.bitcrusher)
    return crusherDisplay(Object.fromEntries((info?.params ?? []).map((p) => [p.id, value(p.id)])));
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
  if (node.type === NODE_TYPES.stages) {
    const points = stagesPoints([1, 2, 3, 4].map((stage) => position(`time${stage}Ms`)));
    const levels = [1, 2, 3, 4].map((stage) => Math.max(0, Math.min(1, value(`level${stage}`) / 100)));
    const end = Math.max(1e-6, points.ends[3]);
    return {
      shape: { line: stagesLine(points, levels, value('curve') >= 0.5).map(([x, y]): ShapePoint => [x / end, y]), zero: 0, marks: [] },
      fill: true,
      label: 'The envelope: three stages, the hold and the end',
    };
  }
  if (node.type === NODE_TYPES.steps) {
    return {
      shape: { line: stepLine(stepsOf((id) => stepParam(node.params, id))).map(([x, y]): ShapePoint => [x, (y + 1) / 2]), zero: 0.5, marks: [] },
      fill: true,
      label: 'The steps, once round',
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

const toSvg = (line: ShapePoint[], height: number) =>
  line.map(([x, y]) => `${(x * WIDTH).toFixed(2)},${(INSET + (1 - y) * (height - 2 * INSET)).toFixed(2)}`).join(' ');

export function NodeDisplay({ node, info }: { node: GraphNode; info: NodeTypeInfo | undefined }) {
  const readable = useStore((s) => s.transform[2] >= DISPLAY_MIN_ZOOM);
  if (node.type === NODE_TYPES.stepSequencer && !node.steps?.patterns.length) return null;
  if (!readable) return <EmptyPicture type={node.type} />;
  if (hasResponse(node.type)) return <ResponseDisplay node={node} info={info} />;
  const display = displayFor(node, info);
  return display ? <Picture display={display} /> : null;
}

/** The place of a picture that isn't drawn, or hasn't arrived yet. */
const EmptyPicture = ({ type }: { type: string }) => <div className={`node-display${isTall(type) ? ' transfer' : ''}`} aria-hidden />;

/** A response asked of the engine as the node's panel does, again only when a parameter changes. */
function ResponseDisplay({ node, info }: { node: GraphNode; info: NodeTypeInfo | undefined }) {
  const params = Object.fromEntries((info?.params ?? []).map((p) => [p.id, node.params[p.id] ?? p.default]));
  const curve = useResponse(node.type, params);
  if (!curve) return <EmptyPicture type={node.type} />;
  return <Picture display={hasTransferResponse(node.type) ? transferDisplay(node.type, curve) : responseDisplay(node.type, curve)} />;
}

/** The Noise's spectrum in its dock card, larger than on the node. */
export function NoiseSpectrum({ node, info }: { node: GraphNode; info: NodeTypeInfo | undefined }) {
  const display = displayFor(node, info);
  return display ? <Picture display={display} className="noise-spectrum" /> : null;
}

function Picture({ display, className = '' }: { display: Display; className?: string }) {
  const { shape } = display;
  const height = display.transfer || display.bars ? TRANSFER_HEIGHT : HEIGHT;
  const y = (level: number) => INSET + (1 - level) * (height - 2 * INSET);
  const line = toSvg(shape.line, height);
  const floor = y(shape.zero ?? 0);
  const first = shape.line[0]?.[0] ?? 0;
  const last = shape.line[shape.line.length - 1]?.[0] ?? 1;
  return (
    <svg
      className={`node-display${display.tone === 'audio' || display.bars ? ' audio' : ''}${display.transfer || display.bars ? ' transfer' : ''}${className ? ` ${className}` : ''}`}
      viewBox={`0 0 ${WIDTH} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label={display.label}
    >
      <title>{display.label}</title>
      {shape.zero !== null && <line className="node-display-zero" x1={0} x2={WIDTH} y1={y(shape.zero)} y2={y(shape.zero)} />}
      {shape.marks.map((mark) => (
        <line key={mark} className="node-display-mark" x1={mark * WIDTH} x2={mark * WIDTH} y1={0} y2={height} />
      ))}
      {display.fill && line && (
        <polygon className="node-display-fill" points={`${line} ${(last * WIDTH).toFixed(2)},${floor} ${(first * WIDTH).toFixed(2)},${floor}`} />
      )}
      {display.behind && <polyline className="node-display-behind" points={toSvg(display.behind, height)} />}
      {display.bars?.map((bar, i) => (
        <rect
          key={i}
          className="node-display-bar"
          x={bar.x * WIDTH}
          y={bar.y * height}
          width={bar.width * WIDTH}
          height={bar.height * height}
          fillOpacity={bar.level === undefined ? undefined : 0.3 + 0.7 * bar.level}
        />
      ))}
      {shape.line.length > 0 && <polyline className="node-display-line" points={line} />}
    </svg>
  );
}
