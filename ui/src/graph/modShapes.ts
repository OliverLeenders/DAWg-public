import type { CurvePoint } from '../bridge/protocol';
import { FREE_SHAPE } from '../pianoroll/curveEditing';
import { evaluateCurve } from '../pianoroll/geometry';
import { MAX_FREQ, MIN_FREQ } from '../dock/panelDraw';

// The shapes of the modulation sources as pure geometry (docs/design/node-displays.md): what an LFO, Curve, ADSR,
// Random or Slew does, as points in a unit box, x from 0 to 1 across and y from 0 (bottom) to 1 (top). The dock's
// editors and the graph nodes' small displays draw from these, so a node and its panel always show the same shape.

/** A point of a shape: x from 0 to 1 across, y from 0 at the bottom to 1 at the top. */
export type ShapePoint = [number, number];

/** A shape to draw: its line, where its zero lies (0 to 1 up, or null for none), and marks across (0 to 1). */
export interface Shape {
  line: ShapePoint[];
  zero: number | null;
  marks: number[];
}

/** Points sampled across a curve that runs over `length` ticks, its -1..1 values mapped to 0..1 up. */
export function sampleCurve(points: CurvePoint[], length: number, samples = 96): ShapePoint[] {
  const line: ShapePoint[] = [];
  for (let i = 0; i <= samples; i++) {
    const x = i / samples;
    const value = Math.max(-1, Math.min(1, evaluateCurve(points, x * length, 0)));
    line.push([x, (value + 1) / 2]);
  }
  return line;
}

/** Where a zero position (0: the top, 1: the middle, 2: the bottom) puts the output's zero in the shape's box. */
export const zeroHeight = (zero: number) => (zero === 0 ? 1 : zero === 2 ? 0 : 0.5);

// ---------------------------------------------------------------------------------------------------------------------
// ADSR

/** Share of the width for each of attack, decay and release at their longest. */
export const ADSR_SLOT = 0.27;
/** Share of the width for the sustain plateau. */
export const ADSR_PLATEAU = 1 - 3 * ADSR_SLOT;
/** Share, before narrowing, for the delay and for the hold at their longest. */
export const ADSR_STAGE_SLOT = 0.15;

/** Where an ADSR's stages end across its width (0 to 1), and the width a whole attack, decay or release slot takes. */
export interface AdsrStages {
  delay: number;
  attack: number;
  top: number;
  decay: number;
  hold: number;
  release: number;
  slot: number;
  /** Whether the delay and hold have any length, so their corners show. */
  hasDelay: boolean;
  hasHold: boolean;
}

/**
 * The stages' ends from their knobs' positions (0 to 1, as `toPosition` gives): each of attack, decay and release
 * fills a slot along its knob's travel, so a corner moves the way the knob turns; the sustain plateau has a fixed
 * width; a delay before the attack and a hold at the top take narrower slots, and the rest narrows to make room.
 * A stage whose time is zero passes 0.
 */
export function adsrStages(p: { delay: number; attack: number; hold: number; decay: number; release: number }): AdsrStages {
  const delayShare = ADSR_STAGE_SLOT * p.delay;
  const holdShare = ADSR_STAGE_SLOT * p.hold;
  const width = 1 / (1 + delayShare + holdShare);
  const slot = ADSR_SLOT * width;
  const delay = delayShare * width;
  const attack = delay + slot * p.attack;
  const top = attack + holdShare * width;
  const decay = top + slot * p.decay;
  const hold = decay + ADSR_PLATEAU * width;
  const release = hold + slot * p.release;
  return { delay, attack, top, decay, hold, release, slot, hasDelay: delayShare > 0, hasHold: holdShare > 0 };
}

/** A sloped segment's tension point, in fractions of its rectangle (0 to 1 each; 0.5, 0.5 is straight). */
export interface AdsrHandle {
  time: number;
  level: number;
}

export type AdsrSegment = 'attack' | 'decay' | 'release';

/** A segment's ends across (0 to 1) and its levels at them. */
export function adsrSegments(stages: AdsrStages, sustain: number) {
  return {
    attack: { x0: stages.delay, x1: stages.attack, from: 0, to: 1 },
    decay: { x0: stages.top, x1: stages.decay, from: 1, to: sustain },
    release: { x0: stages.hold, x1: stages.release, from: sustain, to: 0 },
  } satisfies Record<AdsrSegment, { x0: number; x1: number; from: number; to: number }>;
}

/** A segment's level part of the way along it (0 to 1), bent by its tension point. */
export function adsrLevel(from: number, to: number, handle: AdsrHandle, progress: number) {
  return evaluateCurve([[0, from, FREE_SHAPE, 0, handle.time, handle.level], [1, to, 0, 0]], progress, from);
}

/** The envelope as a line: flat through the delay, each sloped segment sampled, flat through the hold and sustain. */
export function adsrLine(stages: AdsrStages, sustain: number, handles: Record<AdsrSegment, AdsrHandle>, samples = 48): ShapePoint[] {
  const segments = adsrSegments(stages, sustain);
  const line: ShapePoint[] = [
    [0, 0],
    [stages.delay, 0],
  ];
  const sample = (segment: AdsrSegment) => {
    const { x0, x1, from, to } = segments[segment];
    for (let i = 1; i <= samples; i++) line.push([x0 + ((x1 - x0) * i) / samples, adsrLevel(from, to, handles[segment], i / samples)]);
  };
  sample('attack');
  line.push([stages.top, 1]);
  sample('decay');
  line.push([stages.hold, sustain]);
  sample('release');
  return line;
}

// ---------------------------------------------------------------------------------------------------------------------
// Random

/** A small, repeatable pseudo-random sequence (a seed's values), for a picture that doesn't jump on every render. */
function sequence(seed: number, count: number): number[] {
  let state = (Math.floor(seed) * 2654435761 + 1013904223) >>> 0 || 1;
  return Array.from({ length: count }, () => {
    state ^= state << 13;
    state >>>= 0;
    state ^= state >>> 17;
    state ^= state << 5;
    state >>>= 0;
    return state / 4294967296;
  });
}

/** Random modes, as the node's Mode choices. */
export const RANDOM_ON_TRIGGER = 0;
export const RANDOM_STEPPED = 1;
export const RANDOM_SMOOTH = 2;

/**
 * An example of what a Random plays over a few steps: held values that change on each step (Stepped), or on each
 * trigger, at uneven times (On trigger), or glide from one to the next (Smooth). `levels` snaps them to that many
 * levels (0 for none); `smoothing` (0 to 1, as a share of a step) rounds the corners of the stepped modes. The values
 * are the seed's, so the picture is the same each time it is drawn, though not the ones a performance will play.
 */
export function randomLine(mode: number, levels: number, smoothing: number, seed: number, steps = 8): ShapePoint[] {
  const raw = sequence(seed, steps + 1);
  const snap = (v: number) => (levels >= 2 ? Math.round(v * (levels - 1)) / (levels - 1) : v);
  const values = raw.map(snap);
  const line: ShapePoint[] = [];
  if (mode === RANDOM_SMOOTH) {
    // Cosine glides between the values, one per step.
    const samples = 12;
    for (let s = 0; s < steps; s++)
      for (let i = 0; i < samples; i++) {
        const t = i / samples;
        const eased = (1 - Math.cos(Math.PI * t)) / 2;
        line.push([(s + t) / steps, values[s] + (values[s + 1] - values[s]) * eased]);
      }
    line.push([1, values[steps]]);
    return line;
  }
  // Step edges: even for Stepped, uneven (the triggers of notes) for On trigger.
  const edges =
    mode === RANDOM_ON_TRIGGER
      ? (() => {
          const gaps = sequence(seed + 7, steps).map((g) => 0.4 + g);
          const total = gaps.reduce((a, b) => a + b, 0);
          let at = 0;
          return [0, ...gaps.map((g) => (at += g / total))];
        })()
      : Array.from({ length: steps + 1 }, (_, i) => i / steps);
  const ramp = Math.max(0, Math.min(1, smoothing));
  for (let s = 0; s < steps; s++) {
    const x0 = edges[s];
    const x1 = edges[s + 1];
    const from = s === 0 ? values[0] : values[s - 1];
    // Smoothing glides from the last value over its share of the step; none jumps straight there.
    const glide = (x1 - x0) * ramp;
    line.push([x0, from]);
    if (glide > 0) {
      for (let i = 1; i <= 6; i++) {
        const t = i / 6;
        line.push([x0 + glide * t, from + (values[s] - from) * (1 - Math.exp(-4 * t)) / (1 - Math.exp(-4))]);
      }
    } else line.push([x0, values[s]]);
    line.push([x1, values[s]]);
  }
  return line;
}

// ---------------------------------------------------------------------------------------------------------------------
// Slew

/**
 * What a Slew does to a jump up and a jump back down: its input a square from bottom to top and back, its output a
 * line that climbs a whole swing in the rise time and falls one in the fall time (as SlewNode does, at a constant
 * rate). The picture spans long enough for both to finish, with room to see the input's edges.
 */
export function slewLines(riseMs: number, fallMs: number): { input: ShapePoint[]; output: ShapePoint[] } {
  const rise = Math.max(0, riseMs);
  const fall = Math.max(0, fallMs);
  const half = Math.max(rise, fall, 1) * 1.25;
  const span = 2 * half + half * 0.2;
  const x = (ms: number) => ms / span;
  const up = half * 0.1;
  const down = up + half;
  const input: ShapePoint[] = [
    [0, 0],
    [x(up), 0],
    [x(up), 1],
    [x(down), 1],
    [x(down), 0],
    [1, 0],
  ];
  const output: ShapePoint[] = [
    [0, 0],
    [x(up), 0],
    [x(up + rise), 1],
    [x(down), 1],
    [x(down + fall), 0],
    [1, 0],
  ];
  return { input, output };
}

// ---------------------------------------------------------------------------------------------------------------------
// Frequency responses

/** Where a frequency lies across a response picture: 20 Hz at 0, 20 kHz at 1, on the panels' log axis. */
export const frequencyAcross = (hz: number) => Math.log(hz / MIN_FREQ) / Math.log(MAX_FREQ / MIN_FREQ);

/**
 * A response curve from the engine (the one the Filter's and EQ's panels draw) as a line: frequency across on the
 * panels' log axis, gain up with 0 dB in the middle and `range` dB at the top and bottom, clipped there.
 */
export function responseLine(xs: number[], ys: number[], range: number): ShapePoint[] {
  const line: ShapePoint[] = [];
  for (let i = 0; i < xs.length; i++) {
    const x = frequencyAcross(xs[i]);
    if (x < 0 || x > 1 || !Number.isFinite(ys[i])) continue;
    line.push([x, 0.5 + Math.max(-range, Math.min(range, ys[i])) / (2 * range)]);
  }
  return line;
}
