// The Oscillator panel's picture of what it plays (OscillatorPanel.tsx): one cycle of its waveform as the engine shapes
// it (engine/src/Oscillator.cpp), and the built-in wavetables' frames (engine/src/Wavetable.cpp). The pictures leave
// out what one cycle can't show (unison, FM, the oversampling's band limiting).

export const WAVEFORMS = { sine: 0, triangle: 1, saw: 2, pulse: 3, noise: 4, custom: 5, wavetable: 6, pink: 7, brown: 8 } as const;

/** How many frames a built-in wavetable has. */
export const BUILTIN_FRAMES = 64;

const frac = (x: number) => x - Math.floor(x);
const sineOfCycles = (c: number) => Math.sin(2 * Math.PI * c);

/** The built-in tables' four basic shapes: sine, triangle, saw and square. */
function basicShape(shape: number, t: number) {
  if (shape === 0) return sineOfCycles(t);
  if (shape === 1) return t < 0.25 ? 4 * t : t < 0.75 ? 2 - 4 * t : 4 * t - 4;
  if (shape === 2) return 2 * frac(t + 0.5) - 1;
  return t < 0.5 ? 1 : -1;
}

/** Frame `frame` of built-in table `table` (Basic, Pulse width, Harmonics, Sync) at phase `t`. */
export function builtinSample(table: number, frame: number, t: number) {
  const f = frame / (BUILTIN_FRAMES - 1);
  if (table === 0) {
    const position = f * 3;
    const from = Math.min(Math.floor(position), 2);
    const mix = position - from;
    return (1 - mix) * basicShape(from, t) + mix * basicShape(from + 1, t);
  }
  if (table === 1) return t < 0.5 - 0.48 * f ? 1 : -1;
  if (table === 2) {
    let sum = 0;
    for (let n = 1; n <= frame + 1; n++) sum += Math.sin(2 * Math.PI * n * t) / n;
    return sum;
  }
  return 2 * frac(t * (1 + 7 * f)) - 1;
}

/** The frame a wavetable's Position (0..100 %) plays. */
export const frameAt = (position: number) => Math.round((Math.min(100, Math.max(0, position)) / 100) * (BUILTIN_FRAMES - 1));

/** Phase distortion (0..100 %): the first half of the cycle read in the part of it up to the knee. */
export function distortPhase(t: number, amount: number) {
  const knee = 0.5 - 0.48 * Math.min(1, Math.max(0, amount / 100));
  if (knee >= 0.5) return t;
  return t < knee ? (0.5 * t) / knee : 0.5 + (0.5 * (t - knee)) / (1 - knee);
}

/** The sine wavefolder (0..100 %), mixed in over the first quarter of the amount. */
export function fold(x: number, amount: number) {
  const a = Math.min(1, Math.max(0, amount / 100));
  if (a <= 0) return x;
  const drive = 1 + 7 * a;
  const wet = Math.min(1, 4 * a);
  return x + (sineOfCycles(0.25 * drive * x) - x) * wet;
}

/** A repeatable noise for the noise waveforms' picture: white, or smoothed for pink and brown. */
function noiseCycle(count: number, smoothing: number) {
  let seed = 12345;
  const random = () => {
    seed = (seed * 1103515245 + 12345) & 0x7fffffff;
    return (seed / 0x7fffffff) * 2 - 1;
  };
  const values: number[] = [];
  let last = 0;
  for (let i = 0; i < count; i++) {
    last = last * smoothing + random() * (1 - smoothing);
    values.push(last);
  }
  const peak = Math.max(1e-6, ...values.map(Math.abs));
  return values.map((v) => v / peak);
}

/** The shapes' parameters the picture follows. */
export type WaveShape = {
  waveform: number;
  pulseWidth: number;
  table: number;
  position: number;
  fold: number;
  phaseDistortion: number;
};

export function waveShapeOf(params: Record<string, number | undefined>): WaveShape {
  return {
    waveform: Math.round(params.waveform ?? WAVEFORMS.saw),
    pulseWidth: params.pulseWidth ?? 50,
    table: Math.round(params.table ?? 0),
    position: params.position ?? 0,
    fold: params.fold ?? 0,
    phaseDistortion: params.phaseDistortion ?? 0,
  };
}

/**
 * `count` values of one cycle of the waveform, -1..1, with the phase distortion and the fold the engine applies.
 * `frame` picks a built-in wavetable's frame (its Position's by default). Custom isn't drawn here: its curve editor
 * is its picture.
 */
export function waveCycle(shape: WaveShape, count: number, frame = frameAt(shape.position)): number[] {
  const { waveform } = shape;
  if (waveform === WAVEFORMS.noise || waveform === WAVEFORMS.pink || waveform === WAVEFORMS.brown) {
    return noiseCycle(count, waveform === WAVEFORMS.noise ? 0 : waveform === WAVEFORMS.pink ? 0.6 : 0.92);
  }
  const width = Math.min(99, Math.max(1, shape.pulseWidth)) / 100;
  const at = (t: number) => {
    if (waveform === WAVEFORMS.sine) return sineOfCycles(t);
    if (waveform === WAVEFORMS.triangle) return 1 - Math.abs(t - 0.5) * 4;
    if (waveform === WAVEFORMS.saw) return t * 2 - 1;
    if (waveform === WAVEFORMS.pulse) return t < width ? 1 : -1;
    if (waveform === WAVEFORMS.wavetable) return builtinSample(shape.table, frame, t);
    return 0;
  };
  const values: number[] = [];
  for (let i = 0; i < count; i++) {
    const t = distortPhase(i / count, shape.phaseDistortion);
    values.push(fold(at(t), shape.fold));
  }
  // The Harmonics frames sum past 1; the picture fits them in.
  if (waveform === WAVEFORMS.wavetable && shape.table === 2) {
    const peak = Math.max(1, ...values.map(Math.abs));
    return values.map((v) => v / peak);
  }
  return values;
}
