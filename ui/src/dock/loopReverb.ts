import type { LoopReverbCurves } from '../bridge/protocol';

// What the Loop Reverb's panel (LoopReverbPanel.tsx) draws and drags over. The numbers are the engine's, from the gains and
// delays the reverb plays with (loopReverbResponse() in engine/src/LoopReverb.cpp); here they are only placed in the pictures.

/** The time line's latest time, past the longest tail, and the time up to which it is more linear than logarithmic, in seconds. */
const LATEST = 26;
const EARLIEST = 0.008;

/** Where a time is on the time line, 0 to 1, and back. It never rescales, so that settings can be compared by eye. */
export const timeToShare = (t: number) => Math.log(1 + Math.max(0, t) / EARLIEST) / Math.log(1 + LATEST / EARLIEST);
export const shareToTime = (share: number) => EARLIEST * (Math.exp(share * Math.log(1 + LATEST / EARLIEST)) - 1);

/** The times that get a line and a name. */
export const TIME_TICKS = [0.01, 0.05, 0.2, 1, 5, 20];

export const timeName = (t: number) => (t < 1 ? `${Math.round(t * 1000)} ms` : t < 10 ? `${t.toFixed(1)} s` : `${Math.round(t)} s`);

/** The value of a table that the engine gives at 0, 10, ... 100 % of a parameter. */
export function tableAt(table: number[], percent: number): number {
  const at = (Math.min(100, Math.max(0, percent)) / 100) * (table.length - 1);
  const i = Math.min(table.length - 2, Math.floor(at));
  return table[i] + (table[i + 1] - table[i]) * (at - i);
}

/** Where such a table, which only rises or only falls, has a value, in percent. */
export function percentAt(table: number[], value: number): number {
  const last = table.length - 1;
  const rises = table[last] > table[0];
  const before = (a: number, b: number) => (rises ? a < b : a > b);
  if (!before(table[0], value)) return 0;
  if (!before(value, table[last])) return 100;
  const i = table.findIndex((_, k) => before(value, table[k + 1]));
  return ((i + (value - table[i]) / (table[i + 1] - table[i])) / last) * 100;
}

/** The same for times, which a parameter multiplies rather than adds to. */
export const timeAt = (table: number[], percent: number) => Math.exp(tableAt(table.map(Math.log), percent));
export const percentAtTime = (table: number[], t: number) => percentAt(table.map(Math.log), Math.log(Math.max(1e-6, t)));

/** How high the tail stands `t` seconds after the reverb starts, 0 to 1 over its 60 dB: it builds up over the early reflections, then
    falls evenly until it is 60 dB down. */
export function tailHeight(t: number, early: number, decay: number): number {
  if (t <= 0 || t >= decay) return 0;
  return 0.74 * Math.sqrt(Math.min(1, t / Math.max(1e-6, early))) * (1 - t / decay);
}

/** How high an early reflection stands, from its level below the loudest in dB. */
export const reflectionHeight = (db: number) => Math.max(0.1, 1 + db / 34);

/** When the early reflections come on average, by their energy, in seconds after the reverb starts. */
export function reflectionsCentre(early: LoopReverbCurves['early']): number {
  let energy = 0;
  let moment = 0;
  for (const { ms, db } of early)
    ms.forEach((time, i) => {
      const e = Math.pow(10, db[i] / 10);
      energy += e;
      moment += (e * time) / 1000;
    });
  return energy > 0 ? moment / energy : 0;
}

/** A repeatable sequence of numbers from 0 to 1. */
function sequence(seed: number) {
  let state = seed >>> 0;
  return () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    return state / 4294967296;
  };
}

/** Echoes of the tail for its picture, where Diffusion leaves them apart: about one for each time the sound goes round, in seconds after
    the reverb starts, each with how much lower than the tail it stands. They show what it is like, not the very echoes of the sound. */
export function tailEchoes(pass: number, decay: number, seed: number): Array<{ t: number; height: number }> {
  const random = sequence(seed * 31 + 9);
  const echoes: Array<{ t: number; height: number }> = [];
  for (let t = pass * 0.55; t < decay && echoes.length < 4000; t += Math.max(1e-4, pass) * (0.45 + 0.5 * random())) echoes.push({ t, height: 0.55 + 0.45 * random() });
  return echoes;
}

/** The tone's picture: 0 dB this far from its top, in pixels, and this many dB from there to its foot. */
export const TONE_TOP = 12;
export const TONE_FOOT = 14;
export const TONE_RANGE = 52;

/** How far down the tone's picture a level is, 0 (0 dB) to 1. */
export const toneDown = (db: number) => Math.min(1, Math.max(0, -db / TONE_RANGE));
