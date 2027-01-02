// The Oscillator panel's picture of what it plays (OscillatorPanel.tsx): the built-in wavetables' frames
// (engine/src/Wavetable.cpp), each cycle as the engine shapes it (engine/src/Oscillator.cpp), Feedback included, whose
// modulator is the oscillator itself. The pictures leave out what one cycle can't show (unison, the band limiting) and FM,
// as what is cabled in has a shape and a pitch of its own. The tables after Drawn come from a model of a voice
// (engine/src/VoicedTables.cpp) or of an analog circuit (LadderTables.cpp, AnalogTables.cpp), so the engine sends their
// cycles (engineTables.ts).

/** The Table choice: the built-in tables and the drawn cycle. A loaded file plays instead of any of them. */
export const TABLES = {
  basic: 0,
  pulseWidth: 1,
  harmonics: 2,
  sync: 3,
  drawn: 4,
  growl: 5,
  vowels: 6,
  ladderSweep: 7,
  drivenLadder: 8,
  analogWaves: 9,
  choppedSaw: 10,
  acidSquare: 11,
  foldedSine: 12,
} as const;

/** Whether a table's cycles come from the engine. */
export const fromEngine = (table: number) => table > TABLES.drawn;

/** How many frames a built-in wavetable has that is drawn here. */
export const BUILTIN_FRAMES = 64;

/** The Basic table's four pure shapes and the Positions (0..100 %) they stand at: frames 0, 21, 42 and 63. */
export const BASIC_SHAPES = [
  { name: 'Sine', position: 0 },
  { name: 'Triangle', position: 100 / 3 },
  { name: 'Saw', position: 200 / 3 },
  { name: 'Square', position: 100 },
] as const;

/** The Analog waves table's six waves and their Positions: every twelfth of its 61 frames. */
export const ANALOG_WAVES = [
  { name: 'Triangle', position: 0 },
  { name: 'Shark tooth', position: 20 },
  { name: 'Saw', position: 40 },
  { name: 'Square', position: 60 },
  { name: 'Wide pulse', position: 80 },
  { name: 'Narrow pulse', position: 100 },
] as const;

/** How near (in %) a dragged Position snaps to a shape that has a name. */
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

const engineTables = new Map<number, number[][]>();

/** The cycles the engine sent for a table, a row for each frame; undefined until it has. */
export const engineTable = (table: number) => engineTables.get(table);

/** How many frames a table has; the engine's have their own count. */
export const frameCount = (table: number) => engineTables.get(table)?.length ?? BUILTIN_FRAMES;

/** Keeps a table's cycles, `values` of `frames` cycles back to back. */
export function keepEngineTable(table: number, frames: number, values: number[]) {
  const length = values.length / frames;
  engineTables.set(
    table,
    Array.from({ length: frames }, (_, f) => values.slice(f * length, (f + 1) * length)),
  );
}

/** Frame `frame` of a table at phase `t`: a table of the engine's is read between its values, and flat until it's here. */
function tableSample(table: number, frame: number, t: number) {
  if (!fromEngine(table)) return builtinSample(table, frame, t);
  const cycle = engineTables.get(table)?.[frame];
  return cycle ? valueAt(cycle, t) : 0;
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

/** The shapes of a table that have names; most tables have none. */
const namedShapes = (table: number): readonly { name: string; position: number }[] =>
  table === TABLES.basic ? BASIC_SHAPES : table === TABLES.analogWaves ? ANALOG_WAVES : [];

/** The table's named shape at a Position, if it stands on one. */
export const namedShapeAt = (table: number, position: number) =>
  namedShapes(table).find((s) => Math.abs(s.position - position) < 0.01);

/** A Position dragged near one of the table's named shapes lands on it. */
export const snapPosition = (table: number, position: number) =>
  namedShapes(table).find((s) => Math.abs(s.position - position) < SNAP)?.position ?? position;

/** Phase distortion towards a saw (0..100 %): the first half of the cycle read in the part of it up to the knee. */
export function distortPhase(t: number, amount: number) {
  const knee = 0.5 - 0.48 * Math.min(1, Math.max(0, amount / 100));
  if (knee >= 0.5) return t;
  return t < knee ? (0.5 * t) / knee : 0.5 + (0.5 * (t - knee)) / (1 - knee);
}

/** What Phase distortion does (docs/design/synthesis-review.md, SR10), in the order of the engine's Phase shape. */
export const PHASE_SHAPES = { saw: 0, pulse: 1, resonant: 2, fixedFormant: 3, softResonant: 4 } as const;

/** Fixed formant's peak in Hz at an amount of Phase distortion (0..100 %), as in the engine. */
const fixedPeak = (amount: number) => 100 * Math.pow(2, (7 * Math.min(100, Math.max(0, amount))) / 100);

/** And both resonant shapes', as a harmonic. */
const harmonicPeak = (amount: number) => Math.pow(2, (5 * Math.min(100, Math.max(0, amount))) / 100);

/** The note the pictures show Fixed formant at, whose wave is another at every pitch, as its peak stays at its
    frequency: C4. */
const PICTURE_FREQUENCY = 261.63;

/** Where the peak of a phase shape that has one stands: "harmonic 8.0" or "1.20 kHz, drawn at C4". */
export function peakText(shape: Pick<WaveShape, 'phaseShape' | 'phaseDistortion'>) {
  const atHarmonic = shape.phaseShape === PHASE_SHAPES.resonant || shape.phaseShape === PHASE_SHAPES.softResonant;
  if (atHarmonic && shape.phaseDistortion > 0) return `harmonic ${harmonicPeak(shape.phaseDistortion).toFixed(1)}`;
  if (shape.phaseShape !== PHASE_SHAPES.fixedFormant) return undefined;
  const hz = fixedPeak(shape.phaseDistortion);
  return `${hz >= 1000 ? `${(hz / 1000).toFixed(hz >= 10000 ? 1 : 2)} kHz` : `${Math.round(hz)} Hz`}, drawn at C4`;
}

/** A cycle at phase `t` (0..1) through a phase shape at `amount` %, as the engine reads it; `read` gives the cycle's
    value at a phase. */
export function throughPhaseShape(read: (t: number) => number, phaseShape: number, amount: number, t: number) {
  const a = Math.min(1, Math.max(0, amount / 100));
  if (phaseShape === PHASE_SHAPES.pulse) {
    const length = 1 - 0.96 * a;
    return (t < length ? read(t / length) : read(0)) - (1 - length) * read(0);
  }
  const softWindow = Math.pow(4 * t * (1 - t), 2);
  if (phaseShape === PHASE_SHAPES.fixedFormant) {
    const ratio = Math.max(1, fixedPeak(amount) / PICTURE_FREQUENCY);
    return softWindow * read(frac((t - 0.5) * ratio));
  }
  if (phaseShape !== PHASE_SHAPES.resonant && phaseShape !== PHASE_SHAPES.softResonant) return read(distortPhase(t, amount));
  const wet = Math.min(1, 8 * a);
  if (wet <= 0) return read(t);
  if (phaseShape === PHASE_SHAPES.softResonant) {
    const peaked = softWindow * read(frac((t - 0.5) * harmonicPeak(amount) + 0.5));
    return read(t) + (peaked - read(t)) * wet;
  }
  const base = read(0.75);
  const resonant = ((1 - t) * (read(frac(t * harmonicPeak(amount) + 0.75)) - base) + base / 2) * (2 / 3);
  return wet >= 1 ? resonant : read(t) + (resonant - read(t)) * wet;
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
  phaseShape: number;
  /** In percent, lowered by the Level where it follows that. */
  feedback: number;
};

export function waveShapeOf(params: Record<string, number | undefined>): WaveShape {
  const follows = (params.feedbackLevel ?? 0) >= 0.5 ? Math.pow(10, (params.level ?? DEFAULT_LEVEL) / 20) : 1;
  return {
    table: Math.round(params.table ?? TABLES.basic),
    position: params.position ?? BASIC_SHAPES[2].position,
    fold: params.fold ?? 0,
    phaseDistortion: params.phaseDistortion ?? 0,
    phaseShape: Math.round(params.phaseShape ?? PHASE_SHAPES.saw),
    feedback: (params.feedback ?? 0) * follows,
  };
}

const DEFAULT_LEVEL = -12;

/** How far Feedback at 100 % moves the phase, in cycles per unit of the output, as in the engine. */
const FEEDBACK_CYCLES = 0.5;
/** The samples in a cycle of the pictures' note at twice 48 kHz, where the engine runs Feedback, which reads the two before. */
const FEEDBACK_STEPS = 2 * Math.round(48000 / PICTURE_FREQUENCY);
/** Much Feedback alternates from sample to sample, which the engine's way back to 48 kHz filters out: so do these, on a value and
    those either side of it. */
const SMOOTHING = [0.25, 0.75, 1, 0.75, 0.25].map((w) => w / 3);
/** The part of a cycle that Feedback gets to settle in before the cycle that is drawn: it remembers two samples only. */
const SETTLING = 0.5;
/** The points of the unshaped cycle that Feedback reads between, as some tables take long to work out a value. */
const FEEDBACK_POINTS = 512;

/** `count` values of one cycle as the engine shapes it: Feedback, then the phase distortion, then the fold. `read` gives the
    unshaped cycle's value at a phase. */
export function shapedCycle(read: (t: number) => number, shape: Omit<WaveShape, 'table' | 'position'>, count: number): number[] {
  const through = (from: (t: number) => number, t: number) => fold(throughPhaseShape(from, shape.phaseShape, shape.phaseDistortion, t), shape.fold);
  if (shape.feedback <= 0) return Array.from({ length: count }, (_, i) => through(read, i / count));
  const plain = Array.from({ length: FEEDBACK_POINTS }, (_, i) => read(i / FEEDBACK_POINTS));
  const reread = (t: number) => valueAt(plain, t);
  const depth = (FEEDBACK_CYCLES * Math.min(100, shape.feedback)) / 100;
  const cycle: number[] = [];
  let [last, before] = [0, 0];
  for (let i = -SETTLING * FEEDBACK_STEPS; i < FEEDBACK_STEPS; i++) {
    const value = through(reread, frac(i / FEEDBACK_STEPS + (depth * (last + before)) / 2));
    [last, before] = [value, last];
    if (i >= 0) cycle.push(value);
  }
  const middle = (SMOOTHING.length - 1) / 2;
  const smooth = cycle.map((_, i) => SMOOTHING.reduce((sum, w, j) => sum + w * cycle[(i + j - middle + FEEDBACK_STEPS) % FEEDBACK_STEPS], 0));
  return Array.from({ length: count }, (_, i) => valueAt(smooth, i / count));
}

/** A cycle's value at phase `t`, read between its points. */
export function valueAt(cycle: number[], t: number) {
  const x = frac(t) * cycle.length;
  const i = Math.floor(x);
  return cycle[i] + (x - i) * (cycle[(i + 1) % cycle.length] - cycle[i]);
}

const plainFrames = new Map<string, number[]>();

/** A frame's value at a phase from as many points as Feedback reads, kept, as the landscape draws every frame anew with each step of a
    drag and Harmonics' are sums of many sines. The engine's tables are points already. */
function keptSample(table: number, frame: number, t: number) {
  const key = `${table}/${frame}`;
  let points = plainFrames.get(key);
  if (!points) {
    points = Array.from({ length: FEEDBACK_POINTS }, (_, i) => tableSample(table, frame, i / FEEDBACK_POINTS));
    plainFrames.set(key, points);
  }
  return valueAt(points, t);
}

/**
 * `count` values of one cycle of a built-in table, -1..1, shaped as the engine does (shapedCycle):
 * of `frame`, or else what its Position plays, the two frames either side crossfaded as the engine does. The drawn
 * cycle isn't drawn here: its curve editor is its picture.
 */
export function waveCycle(shape: WaveShape, count: number, frame?: number): number[] {
  const x = frame ?? (Math.min(100, Math.max(0, shape.position)) / 100) * (frameCount(shape.table) - 1);
  const from = Math.min(Math.floor(x), frameCount(shape.table) - 2);
  const mix = x - from;
  const scale = tableScale(shape.table);
  const sample = shape.feedback > 0 && !fromEngine(shape.table) ? keptSample : tableSample;
  const read = (t: number) => scale * ((1 - mix) * sample(shape.table, from, t) + (mix > 0 ? mix * sample(shape.table, from + 1, t) : 0));
  return shapedCycle(read, shape, count);
}
