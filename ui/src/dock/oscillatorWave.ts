// The Oscillator panel's picture of what it plays (OscillatorPanel.tsx): the built-in wavetables' frames
// (engine/src/Wavetable.cpp), each cycle as the engine shapes it (engine/src/Oscillator.cpp). The pictures leave out
// what one cycle can't show (unison, FM, the band limiting).

/** The Table choice: the built-in tables, then the drawn cycle. A loaded file plays instead of any of them. */
export const TABLES = { basic: 0, pulseWidth: 1, harmonics: 2, sync: 3, drawn: 4 } as const;

/** How many frames a built-in wavetable has. */
export const BUILTIN_FRAMES = 64;

/** The Basic table's four pure shapes and the Positions (0..100 %) they stand at: frames 0, 21, 42 and 63. */
export const BASIC_SHAPES = [
  { name: 'Sine', position: 0 },
  { name: 'Triangle', position: 100 / 3 },
  { name: 'Saw', position: 200 / 3 },
  { name: 'Square', position: 100 },
] as const;

/** How near (in %) a dragged Position snaps to one of the Basic table's pure shapes. */
export const SNAP = 1.5;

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
  if (table === TABLES.basic) {
    const position = f * 3;
    const from = Math.min(Math.floor(position), 2);
    const mix = position - from;
    return (1 - mix) * basicShape(from, t) + mix * basicShape(from + 1, t);
  }
  if (table === TABLES.pulseWidth) return t < 0.5 - 0.48 * f ? 1 : -1;
  if (table === TABLES.harmonics) {
    let sum = 0;
    for (let n = 1; n <= frame + 1; n++) sum += Math.sin(2 * Math.PI * n * t) / n;
    return sum;
  }
  return 2 * frac(t * (1 + 7 * f)) - 1;
}

let harmonicsPeak: number | undefined;

/** How the engine scales a built-in table to -1..1: one gain for all its frames, by the highest of them, before any
    shaping. Only Harmonics goes past 1: each harmonic raises the peak, so its last frame has it. */
function tableScale(table: number) {
  if (table !== TABLES.harmonics) return 1;
  if (harmonicsPeak === undefined) {
    harmonicsPeak = 0;
    // The peak lies half a period of the highest harmonic in.
    for (let i = 0; i < 2048 / BUILTIN_FRAMES; i++)
      harmonicsPeak = Math.max(harmonicsPeak, builtinSample(TABLES.harmonics, BUILTIN_FRAMES - 1, i / 2048));
  }
  return 1 / harmonicsPeak;
}

/** The Basic table's pure shape at a Position, if it stands on one. */
export const basicShapeAt = (position: number) => BASIC_SHAPES.find((s) => Math.abs(s.position - position) < 0.01);

/** A Position dragged near one of the Basic table's pure shapes lands on it. */
export function snapPosition(table: number, position: number) {
  if (table !== TABLES.basic) return position;
  return BASIC_SHAPES.find((s) => Math.abs(s.position - position) < SNAP)?.position ?? position;
}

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

/** The shapes' parameters the picture follows. */
export type WaveShape = {
  table: number;
  position: number;
  fold: number;
  phaseDistortion: number;
};

export function waveShapeOf(params: Record<string, number | undefined>): WaveShape {
  return {
    table: Math.round(params.table ?? TABLES.basic),
    position: params.position ?? BASIC_SHAPES[2].position,
    fold: params.fold ?? 0,
    phaseDistortion: params.phaseDistortion ?? 0,
  };
}

/**
 * `count` values of one cycle of a built-in table, -1..1, with the phase distortion and the fold the engine applies:
 * of `frame`, or else what its Position plays, the two frames either side crossfaded as the engine does. The drawn
 * cycle isn't drawn here: its curve editor is its picture.
 */
export function waveCycle(shape: WaveShape, count: number, frame?: number): number[] {
  const x = frame ?? (Math.min(100, Math.max(0, shape.position)) / 100) * (BUILTIN_FRAMES - 1);
  const from = Math.min(Math.floor(x), BUILTIN_FRAMES - 2);
  const mix = x - from;
  const scale = tableScale(shape.table);
  const values: number[] = [];
  for (let i = 0; i < count; i++) {
    const t = distortPhase(i / count, shape.phaseDistortion);
    const sample = (1 - mix) * builtinSample(shape.table, from, t) + (mix > 0 ? mix * builtinSample(shape.table, from + 1, t) : 0);
    values.push(fold(sample * scale, shape.fold));
  }
  return values;
}
