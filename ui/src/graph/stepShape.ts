import type { ShapePoint } from './modShapes';

// What the Steps source plays, for its editor and its node's picture (docs/design/sound-nodes.md, ND17): the same reading of
// its parameters as the engine's (engine/src/Steps.cpp).

export const MAX_STEPS = 16;

/** What a new Steps plays, once in its first eight steps and again in the others (defaultValues in engine/src/Steps.cpp). */
const DEFAULT_VALUES = [100, 25, 60, 0, 80, 40, 10, 50];

/** A parameter of a Steps node that sets its sequence, or what it is while it was never set. */
export function stepParam(params: Record<string, number>, id: string): number {
  if (id in params) return params[id];
  if (id === 'steps') return DEFAULT_VALUES.length;
  if (id.startsWith('value')) return DEFAULT_VALUES[(Number(id.slice('value'.length)) - 1) % DEFAULT_VALUES.length];
  return id.startsWith('length') ? 1 : 0;
}

export interface Step {
  /** -1 to 1. */
  value: number;
  /** In units of the sequence's own step. */
  length: number;
  /** The share of the step it spends gliding from the one before, 0 to 1. */
  glide: number;
}

const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));

/** The steps that play, by the node's parameters. */
export function stepsOf(value: (id: string) => number): Step[] {
  const count = clamp(Math.round(value('steps')), 1, MAX_STEPS);
  return Array.from({ length: count }, (_, i) => ({
    value: clamp(value(`value${i + 1}`) / 100, -1, 1),
    length: Math.max(1, Math.round(value(`length${i + 1}`))),
    glide: clamp(value(`glide${i + 1}`) / 100, 0, 1),
  }));
}

/** Where each step starts, as a share of the sequence, and the end of the last: one more than there are steps. */
export function stepStarts(steps: Step[]): number[] {
  const total = steps.reduce((sum, step) => sum + step.length, 0);
  let at = 0;
  return [0, ...steps.map((step) => (at += step.length) / total)];
}

/** The step at a place in the sequence, 0..1; outside it, the first or the last. */
export function stepAt(starts: number[], x: number): number {
  const next = starts.findIndex((start, i) => i > 0 && x < start);
  return next < 0 ? starts.length - 2 : next - 1;
}

/** One time round as a line, x 0..1 and y -1..1, as it plays once it has gone round: the first step glides from the last. */
export function stepLine(steps: Step[]): ShapePoint[] {
  const starts = stepStarts(steps);
  return steps.flatMap((step, i): ShapePoint[] => {
    const before = steps[(i + steps.length - 1) % steps.length].value;
    const reached = starts[i] + (starts[i + 1] - starts[i]) * step.glide;
    return [
      [starts[i], step.glide > 0 ? before : step.value],
      [reached, step.value],
      [starts[i + 1], step.value],
    ];
  });
}

/** A value (-1..1) at the nearest twelfth: a semitone where the whole way up is an octave. */
export const toTwelfth = (value: number) => Math.round(value * 12) / 12;
