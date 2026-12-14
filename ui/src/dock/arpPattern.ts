// The arpeggio the Arpeggiator plays from a set of keys, worked out as the engine's arpPick and playStep do
// (engine/src/MidiEffects.cpp, ME10), for its panel's picture. Keep the two in step.

import { swungLine } from '../time/swing';

/** The modes, in the engine's order. */
export const ARP_MODES = ['Up', 'Down', 'Up-Down', 'Down-Up', 'Up & Down', 'As played', 'Random', 'Chord'] as const;
const [UP, DOWN, UP_DOWN, DOWN_UP, UP_AND_DOWN, AS_PLAYED, RANDOM, CHORD] = ARP_MODES.map((_, i) => i);

/** One step: the key it plays (an index into the keys, -1 for all of them) and the octave above them. */
export interface ArpPick {
  key: number;
  octave: number;
}

/** The engine's arpPick: which key and octave step `step` plays. `random` is the engine's random word for the step. */
export function arpPick(mode: number, count: number, octaves: number, step: number, random = 0): ArpPick {
  count = Math.max(1, count);
  octaves = Math.min(4, Math.max(1, octaves));
  const length = count * octaves;
  const pick = (index: number): ArpPick => ({ key: index % count, octave: Math.floor(index / count) });
  switch (mode) {
    case UP:
    case AS_PLAYED:
      return pick(step % length);
    case DOWN:
      return pick(length - 1 - (step % length));
    case UP_DOWN:
    case DOWN_UP: {
      if (length === 1) return pick(0);
      const cycle = 2 * length - 2;
      const p = step % cycle;
      const index = p < length ? p : cycle - p;
      return pick(mode === UP_DOWN ? index : length - 1 - index);
    }
    case UP_AND_DOWN: {
      const p = step % (2 * length);
      return pick(p < length ? p : 2 * length - 1 - p);
    }
    case RANDOM:
      return pick(random % length);
    case CHORD:
      return { key: -1, octave: step % octaves };
  }
  return pick(0);
}

/** How many steps the pattern takes before it repeats (Random: none, so a bar of 16). */
export function arpCycle(mode: number, count: number, octaves: number) {
  const length = Math.max(1, count) * Math.min(4, Math.max(1, octaves));
  if (mode === UP_DOWN || mode === DOWN_UP) return Math.max(1, 2 * length - 2);
  if (mode === UP_AND_DOWN) return 2 * length;
  if (mode === RANDOM) return 16;
  if (mode === CHORD) return Math.min(4, Math.max(1, octaves));
  return length;
}

/** The steps a picture shows: whole cycles, at least 8 steps, at most 32. */
export function arpStepsShown(mode: number, count: number, octaves: number) {
  const cycle = arpCycle(mode, count, octaves);
  return Math.min(32, Math.max(cycle, Math.ceil(8 / cycle) * cycle));
}

/** One step of the picture: its key (as arpPick's) and the pitches it plays. */
export interface ArpStep extends ArpPick {
  pitches: number[];
}

/**
 * The first `steps` steps from the held keys (by pitch, or in the order played for As played: `keys` as given).
 * Random follows the engine's generator from its start, so it is one of the patterns it may play.
 */
export function arpSteps(keys: number[], mode: number, octaves: number, steps: number): ArpStep[] {
  if (keys.length === 0) return [];
  const ordered = mode === AS_PLAYED ? keys : [...keys].sort((a, b) => a - b);
  let random = 0x9e3779b9;
  return Array.from({ length: steps }, (_, step) => {
    random = (Math.imul(random, 1664525) + 1013904223) >>> 0;
    const pick = arpPick(mode, ordered.length, octaves, step, random >>> 8);
    const pitches = pick.key < 0 ? ordered.map((k) => k + 12 * pick.octave) : [ordered[pick.key] + 12 * pick.octave];
    return { ...pick, pitches };
  });
}

/** The keys a picture shows until some are held: C major from C4. */
export const EXAMPLE_KEYS = [60, 64, 67];

/** A note of a pattern's picture, in a unit box: x and width across, y (from the top) and height down, all 0 to 1. */
export interface PatternBar {
  x: number;
  y: number;
  width: number;
  height: number;
  /** The step it belongs to. */
  step: number;
  /** The key it plays, as arpPick's (-1 for the whole chord); the step sequencer's row. */
  key: number;
  /** How loud, 0 to 1, where the picture shows it. */
  level?: number;
}

/**
 * The arpeggio as a little piano roll in a unit box, below a band of `top` kept free: time across (each step on the swung
 * grid, a note as long as the gate, which past 100 % runs into the next step), pitch up, at least an octave's rows so
 * a few keys don't make tall bars. The Arpeggiator's panel and its graph node both draw from this.
 */
export function arpBars(steps: ArpStep[], gate: number, swing: number, top = 0): PatternBar[] {
  if (steps.length === 0) return [];
  const all = steps.flatMap((s) => s.pitches);
  const low = Math.min(...all);
  const high = Math.max(...all);
  const rows = Math.max(13, high - low + 1);
  const row = (1 - top) / rows;
  const first = top + ((rows - (high - low + 1)) / 2) * row;
  const width = 1 / steps.length;
  return steps.flatMap((step, i) => {
    const x = swungLine(i, 1, swing) * width;
    return step.pitches.map((pitch) => ({
      x,
      y: first + (high - pitch) * row + row * 0.1,
      width: Math.max(0.004, Math.min(1 - x, gate * width)),
      height: row * 0.8,
      step: i,
      key: step.key,
    }));
  });
}
