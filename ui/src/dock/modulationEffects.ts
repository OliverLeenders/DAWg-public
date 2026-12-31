import { NODE_TYPES } from '../bridge/protocol';

// The sweeps the Chorus, Flanger and Phaser panels draw (docs/design/modulation-effects.md, X3, X5, X7, X8, X10), with
// the engine's formulas (EffectNodes.cpp, dawg/ModulationEffects.h).

export type ModulationType = typeof NODE_TYPES.chorus | typeof NODE_TYPES.flanger | typeof NODE_TYPES.phaser;

export const SAMPLE_RATE = 48000;
/** The shortest delay a tap reads, in ms: two samples. */
export const MIN_DELAY_MS = (2 / SAMPLE_RATE) * 1000;
/** The Flanger's through-zero reference, in ms (X8). */
export const REFERENCE_MS = 5;
const PHASER_OCTAVES = 4;
const PHASER_MIN_HZ = 20;
const PHASER_MAX_RATIO = 0.45;

/** The LFO's value at a phase: 0 Sine, 1 Triangle; -1..1, 0 at phase 0 and rising. */
export function lfoValue(shape: number, phase: number): number {
  const fraction = phase - Math.floor(phase);
  if (Math.round(shape) === 1) {
    const shifted = fraction + 0.25 - Math.floor(fraction + 0.25);
    return 1 - 4 * Math.abs(shifted - 0.5);
  }
  return Math.sin(2 * Math.PI * fraction);
}

/** The Chorus's and Flanger's tap delay in ms for an LFO value (X5, X7), or through zero around the reference (X8). */
export function tapDelayMs(delayMs: number, depthPercent: number, m: number, throughZero = false): number {
  const depth = depthPercent / 100;
  if (throughZero) return REFERENCE_MS + Math.min(delayMs * depth, REFERENCE_MS - MIN_DELAY_MS) * m;
  return Math.max(MIN_DELAY_MS, delayMs * (1 + depth * m));
}

/** The Phaser's allpass frequency for an LFO value (X10), clamped as the engine clamps it. */
export function phaserFrequency(centre: number, depthPercent: number, m: number, sampleRate = SAMPLE_RATE): number {
  const f = centre * Math.pow(2, PHASER_OCTAVES * (depthPercent / 100) * m);
  return Math.min(PHASER_MAX_RATIO * sampleRate, Math.max(PHASER_MIN_HZ, f));
}

/** How many taps (voices) a channel has. */
export function voiceCount(type: string, params: Record<string, number>): number {
  return type === NODE_TYPES.chorus ? Math.min(4, Math.max(1, Math.round(params.voices ?? 2))) : 1;
}

/** The phase offsets of a channel's taps from the left phase, in cycles: voice k at k / V, and the right channel
    Spread / 360 further (over V for the Chorus, so 180 degrees puts its voices halfway between the left ones). */
export function tapOffsets(type: string, params: Record<string, number>, channel: 0 | 1): number[] {
  const voices = voiceCount(type, params);
  const spread = channel === 0 ? 0 : (params.spread ?? 90) / 360 / (type === NODE_TYPES.chorus ? voices : 1);
  return Array.from({ length: voices }, (_, k) => spread + k / voices);
}

/** What a tap sweeps at an LFO value: ms for the Chorus and the Flanger, Hz for the Phaser. */
export function sweepValue(type: string, params: Record<string, number>, m: number): number {
  if (type === NODE_TYPES.phaser) return phaserFrequency(params.centre ?? 700, params.depth ?? 60, m);
  const defaults = type === NODE_TYPES.chorus ? { delay: 15, depth: 15 } : { delay: 2, depth: 70 };
  return tapDelayMs(params.delay ?? defaults.delay, params.depth ?? defaults.depth, m, (params.throughZero ?? 0) >= 0.5);
}

/** The Phaser's axis, in Hz: the hearing range, as on a spectrum. */
const AXIS_LOW = 20;
const AXIS_DECADES = 3;
/** The octaves over the whole of that axis, and what a Depth of 100 % sweeps of them to either side. */
export const DEPTH_SHARE = PHASER_OCTAVES / (AXIS_DECADES * Math.log2(10));
export const hzToShare = (hz: number) => Math.min(1, Math.max(0, Math.log10(hz / AXIS_LOW) / AXIS_DECADES));
export const shareToHz = (share: number) => AXIS_LOW * 10 ** (share * AXIS_DECADES);

/** The height of a picture of a sweep up to `top` ms, a round number with room to drag its top further up. */
export function sweepSpan(top: number): number {
  const wanted = Math.max(top, 0.01) * 1.25;
  const ten = 10 ** Math.floor(Math.log10(wanted));
  return ten * ([1, 1.2, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10].find((step) => step * ten >= wanted * (1 - 1e-9)) ?? 10);
}

/** The slowest and the fastest an LFO goes, synced ones included, in Hz. */
const SLOWEST = 0.01;
const FASTEST = 50;
/** How much of the picture's width one cycle takes at those two. */
const WIDEST = 0.97;
const NARROWEST = 0.15;

/** A rate's share of the way from the slowest to the fastest, by its logarithm, and back. */
export const rateToShare = (hz: number) => Math.min(1, Math.max(0, Math.log(hz / SLOWEST) / Math.log(FASTEST / SLOWEST)));
export const shareToRate = (share: number) => SLOWEST * (FASTEST / SLOWEST) ** share;
/** How much narrower the fastest cycle is drawn than the slowest, as a share of the picture. */
export const CYCLE_TRAVEL = WIDEST - NARROWEST;
/** How much of the picture's width one cycle takes: a fast LFO's waves stand close together. */
export const cycleShare = (hz: number) => WIDEST - rateToShare(hz) * CYCLE_TRAVEL;

/** The level in dB of a frequency that comes out of the Flanger or the Phaser with its tap at `swept` (ms or Hz): the dry sound
    and the one that is fed back through the tap or the allpass stages, mixed. */
export function effectResponseDb(type: string, params: Record<string, number>, swept: number, hz: number): number {
  const w = (2 * Math.PI * hz) / SAMPLE_RATE;
  const feedback = (params.feedback ?? 0) / 100;
  const mix = (params.mix ?? 50) / 100;
  let dry = 0;
  let turn: number;
  let loop: number;
  if (type === NODE_TYPES.phaser) {
    const stages = 2 * (Math.round(params.stages ?? 1) + 1);
    turn = -2 * stages * Math.atan(Math.tan(w / 2) / Math.tan((Math.PI * swept) / SAMPLE_RATE));
    // The Phaser feeds back what came out a sample before.
    loop = turn - w;
  } else {
    turn = loop = (-2 * Math.PI * hz * swept) / 1000;
    if ((params.throughZero ?? 0) >= 0.5) dry = (-2 * Math.PI * hz * REFERENCE_MS) / 1000;
  }
  // wet = e^(j turn) / (1 - feedback e^(j loop)), turned over with a negative feedback (X15)
  const wetMix = feedback < 0 ? -mix : mix;
  const [re, im] = [1 - feedback * Math.cos(loop), -feedback * Math.sin(loop)];
  const size = re * re + im * im;
  const wetRe = (Math.cos(turn) * re + Math.sin(turn) * im) / size;
  const wetIm = (Math.sin(turn) * re - Math.cos(turn) * im) / size;
  const outRe = (1 - mix) * Math.cos(dry) + wetMix * wetRe;
  const outIm = (1 - mix) * Math.sin(dry) + wetMix * wetIm;
  return 10 * Math.log10(Math.max(1e-8, outRe * outRe + outIm * outIm));
}
