import { NODE_TYPES, TICKS_PER_BEAT, type Command, type ComponentGraph, type CurvePoint, type TrackGraph } from '../bridge/protocol';

// Factory patches built around the Feedback node (docs/design/feedback-routing.md, section 2) and the split nodes
// (docs/design/split-nodes.md, SP8): several nodes that only make sense together, which arrive as one component to cable
// in (docs/design/component-nodes.md, N9), with its main controls on it.

type AddNodes = Extract<Command, { command: 'addNodes' }>['args'];
type NodeSpec = AddNodes['nodes'][number];

export interface Patch {
  key: string;
  name: string;
  /** Where to cable it, for the picker. */
  hint: string;
  nodes: NodeSpec[];
  connections: NonNullable<AddNodes['connections']>;
  /** For a patch that's a component: where its input goes, which node is its output, and the controls on it. */
  box?: {
    input: Array<{ to: number; toPort: number }>;
    output: number;
    controls: Array<{ node: number; param: string; name: string }>;
  };
}

const SPACING = 220;

const row = (specs: Array<Omit<NodeSpec, 'x' | 'y'> & { at: [number, number] }>): NodeSpec[] =>
  specs.map(({ at, ...spec }) => ({ ...spec, x: at[0] * SPACING, y: at[1] * 130 }));

const cable = (from: number, to: number, toPort = 0, fromPort = 0) => ({ from, fromPort, to, toPort });

/** A note's length in the Feedback node's Sync choices. */
const DOTTED_EIGHTH = 12;

const dubDelay: Patch = {
  key: 'dub-delay',
  name: 'Dub Delay',
  hint: 'Echoes that darken and break up as they repeat',
  nodes: row([
    { type: NODE_TYPES.mix, at: [0, 1] },
    { type: NODE_TYPES.feedback, params: { mode: 1, note: DOTTED_EIGHTH, amount: 65 }, at: [1, 1] },
    { type: NODE_TYPES.filter, params: { mode: 0, cutoff: 2200, resonance: 15 }, at: [2, 1] },
    { type: NODE_TYPES.saturator, params: { drive: 6, oversampling: 0 }, at: [3, 1] },
    { type: NODE_TYPES.mix, params: { gain2: -6 }, at: [4, 0] },
  ]),
  connections: [cable(0, 1), cable(1, 2), cable(2, 3), cable(3, 0, 1), cable(3, 4, 1)],
  box: {
    input: [
      { to: 0, toPort: 0 },
      { to: 4, toPort: 0 },
    ],
    output: 4,
    controls: [
      { node: 1, param: 'note', name: 'Time' },
      { node: 1, param: 'amount', name: 'Repeats' },
      { node: 2, param: 'cutoff', name: 'Tone' },
    ],
  },
};

const resonator: Patch = {
  key: 'resonator',
  name: 'Resonator',
  hint: 'Tunes what it hears to a fifth on C',
  nodes: row([
    { type: NODE_TYPES.gain, params: { gainDb: -24 }, at: [0, 1] },
    { type: NODE_TYPES.mix, at: [1, 1] },
    { type: NODE_TYPES.feedback, params: { mode: 2, pitch: -12, amount: 97 }, at: [2, 1] },
    { type: NODE_TYPES.mix, at: [1, 2] },
    { type: NODE_TYPES.feedback, params: { mode: 2, pitch: -5, amount: 97 }, at: [2, 2] },
    { type: NODE_TYPES.mix, at: [3, 0] },
  ]),
  connections: [cable(0, 1), cable(1, 2), cable(2, 1, 1), cable(0, 3), cable(3, 4), cable(4, 3, 1), cable(2, 5, 1), cable(4, 5, 2)],
  box: {
    input: [
      { to: 0, toPort: 0 },
      { to: 5, toPort: 0 },
    ],
    output: 5,
    controls: [
      { node: 2, param: 'pitch', name: 'Root' },
      { node: 4, param: 'pitch', name: 'Fifth' },
      { node: 2, param: 'amount', name: 'Ring' },
    ],
  },
};

// A short loop whose length an LFO moves by a couple of milliseconds. Port 1 is the Feedback node's first modulation input.
const flanger: Patch = {
  key: 'flanger',
  name: 'Flanger',
  hint: 'A jet sweep from a short, moving loop',
  nodes: row([
    { type: NODE_TYPES.lfo, params: { rateMs: 4000 }, at: [0, 2] },
    { type: NODE_TYPES.mix, at: [0, 1] },
    {
      type: NODE_TYPES.feedback,
      params: { time: 4, amount: 70 },
      modulations: { 1: { param: 'time', depth: 2.5 / 50, active: true } },
      at: [1, 1],
    },
    { type: NODE_TYPES.mix, at: [2, 0] },
  ]),
  connections: [cable(1, 2), cable(2, 1, 1), cable(0, 2, 1), cable(2, 3, 1)],
  box: {
    input: [
      { to: 1, toPort: 0 },
      { to: 3, toPort: 0 },
    ],
    output: 3,
    controls: [
      { node: 0, param: 'rateMs', name: 'Rate' },
      { node: 2, param: 'time', name: 'Delay' },
      { node: 2, param: 'amount', name: 'Feedback' },
    ],
  },
};

// The voice graph of a plucked string: a short burst of noise goes round a loop as long as the note's period, losing its highs.
const INPUT = 1;
const EXPRESSION = 2;
const NOISE = 3;
const ENVELOPE = 4;
const BURST = 5;
const MIX = 6;
const LOOP = 7;
const DAMPING = 8;
const OUTPUT = 9;

const voiceNode = (id: number, type: string, x: number, y: number, params: Record<string, number> = {}, modulations = {}) => ({
  id,
  type,
  params,
  x: x * SPACING,
  y: y * 130,
  bypassed: false,
  modulations,
  modulationShape: [],
});

const voiceCable = (fromNode: number, toNode: number, toPort = 0, fromPort = 0) => [
  `${fromNode}:${fromPort}>${toNode}:${toPort}`,
  { fromNode, fromPort, toNode, toPort },
];

const pluckedString: Patch = {
  key: 'plucked-string',
  name: 'Plucked String',
  hint: 'An instrument. Cable the Sequencer into it, and it into the chain',
  nodes: row([
    {
      type: NODE_TYPES.voiceInstrument,
      at: [0, 0],
      voice: {
        nodes: Object.fromEntries(
          [
            voiceNode(INPUT, NODE_TYPES.voiceInput, 0, 0),
            voiceNode(EXPRESSION, NODE_TYPES.noteExpression, 1, -1),
            voiceNode(NOISE, NODE_TYPES.noise, 1, 0, { level: 0, stereo: 0 }),
            voiceNode(ENVELOPE, NODE_TYPES.adsr, 1, 1, { attackMs: 0, decayMs: 6, sustain: 0, releaseMs: 0 }),
            voiceNode(BURST, NODE_TYPES.gain, 2, 0, { amplitude: 0 }, { 1: { param: 'amplitude', depth: 0.5, active: true } }),
            voiceNode(MIX, NODE_TYPES.mix, 3, 0),
            voiceNode(LOOP, NODE_TYPES.feedback, 4, 0, { mode: 2, amount: 99, trim: 0.9 }, { 1: { param: 'pitch', depth: 1, active: true } }),
            voiceNode(DAMPING, NODE_TYPES.filter, 5, 0, { mode: 0, cutoff: 7000, resonance: 0 }),
            voiceNode(OUTPUT, NODE_TYPES.voiceOutput, 6, 0),
          ].map((n) => [String(n.id), n]),
        ),
        connections: Object.fromEntries([
          voiceCable(INPUT, EXPRESSION),
          voiceCable(INPUT, ENVELOPE),
          voiceCable(EXPRESSION, LOOP, 1),
          voiceCable(NOISE, BURST),
          voiceCable(ENVELOPE, BURST, 1),
          voiceCable(BURST, MIX),
          voiceCable(MIX, LOOP),
          voiceCable(LOOP, DAMPING),
          voiceCable(DAMPING, MIX, 1),
          voiceCable(DAMPING, OUTPUT),
        ]),
      },
    },
  ] as never),
  connections: [],
};

// Three bands, a Compressor on each, summed by a Mix; the Dry port, through the same all-passes as the bands, blends in
// after them, so a parallel blend doesn't comb (split-nodes.md, SP3, SP8). Dry starts silent.
const multibandCompressor: Patch = {
  key: 'multiband-compressor',
  name: 'Multiband Compressor',
  hint: 'Compresses lows, mids and highs apart',
  nodes: row([
    { type: NODE_TYPES.bandSplit, at: [0, 1] },
    { type: NODE_TYPES.compressor, params: { threshold: -24, ratio: 3 }, at: [1, 0] },
    { type: NODE_TYPES.compressor, params: { threshold: -20, ratio: 3 }, at: [1, 1] },
    { type: NODE_TYPES.compressor, params: { threshold: -18, ratio: 3 }, at: [1, 2] },
    { type: NODE_TYPES.mix, at: [2, 1] },
    { type: NODE_TYPES.mix, params: { gain1: -96 }, at: [3, 1] },
  ]),
  connections: [
    cable(0, 1, 0, 0),
    cable(0, 2, 0, 1),
    cable(0, 3, 0, 2),
    cable(1, 4, 0),
    cable(2, 4, 1),
    cable(3, 4, 2),
    cable(0, 5, 0, 4),
    cable(4, 5, 1),
  ],
  box: {
    input: [{ to: 0, toPort: 0 }],
    output: 5,
    controls: [
      { node: 0, param: 'crossover1', name: 'Low / mid' },
      { node: 0, param: 'crossover2', name: 'Mid / high' },
      ...[1, 2, 3].flatMap((node, i) => {
        const band = ['Low', 'Mid', 'High'][i];
        return [
          { node, param: 'threshold', name: `${band} threshold` },
          { node, param: 'ratio', name: `${band} ratio` },
          { node, param: 'makeup', name: `${band} makeup` },
        ];
      }),
      { node: 5, param: 'gain1', name: 'Dry' },
    ],
  },
};

// Mid and side apart, each on its own cable to drop effects onto, joined again with a gain each (split-nodes.md, SP8).
const midSide: Patch = {
  key: 'mid-side',
  name: 'Mid/Side',
  hint: 'The mid and the side on cables of their own',
  nodes: row([
    { type: NODE_TYPES.stereoSplit, at: [0, 1] },
    { type: NODE_TYPES.stereoMerge, at: [2, 1] },
  ]),
  connections: [cable(0, 1, 0, 0), cable(0, 1, 1, 1)],
  box: {
    input: [{ to: 0, toPort: 0 }],
    output: 1,
    controls: [
      { node: 1, param: 'gain1', name: 'Mid' },
      { node: 1, param: 'gain2', name: 'Side' },
    ],
  },
};

// Two operators (docs/design/voice-instrument-roadmap.md, C2): a sine modulator into a sine carrier's FM input, both at
// the note's pitch, with an envelope on the FM amount so the tone brightens at the attack and mellows as it decays. The
// oscillator's first two inputs are FM and Sync, so its modulation slots start at port 2.
const FM_INPUT = 1;
const FM_EXPRESSION = 2;
const MODULATOR = 3;
const CARRIER = 4;
const INDEX_ENVELOPE = 5;
const AMP_ENVELOPE = 6;
const AMP = 7;
const FM_OUTPUT = 8;
const PITCH_SLOT = 2;
const AMOUNT_SLOT = 3;

const twoOperatorFm: Patch = {
  key: 'two-operator-fm',
  name: 'Two-operator FM',
  hint: 'An instrument. Cable the Sequencer into it, and it into the chain',
  nodes: row([
    {
      type: NODE_TYPES.voiceInstrument,
      at: [0, 0],
      voice: {
        nodes: Object.fromEntries(
          [
            voiceNode(FM_INPUT, NODE_TYPES.voiceInput, 0, 0),
            voiceNode(FM_EXPRESSION, NODE_TYPES.noteExpression, 1, -1),
            voiceNode(MODULATOR, NODE_TYPES.oscillator, 2, -1, { position: 0, level: 0 }, { [PITCH_SLOT]: { param: 'pitch', depth: 1, active: true } }),
            voiceNode(INDEX_ENVELOPE, NODE_TYPES.adsr, 2, 1, { attackMs: 2, decayMs: 600, sustain: 20, releaseMs: 300 }),
            voiceNode(AMP_ENVELOPE, NODE_TYPES.adsr, 3, 1, { attackMs: 2, decayMs: 1200, sustain: 40, releaseMs: 400 }),
            voiceNode(CARRIER, NODE_TYPES.oscillator, 3, 0, { position: 0, level: 0, fmAmount: 0 }, {
              [PITCH_SLOT]: { param: 'pitch', depth: 1, active: true },
              [AMOUNT_SLOT]: { param: 'fmAmount', depth: 0.3, active: true },
            }),
            voiceNode(AMP, NODE_TYPES.gain, 4, 0, { amplitude: 0 }, { 1: { param: 'amplitude', depth: 0.5, active: true } }),
            voiceNode(FM_OUTPUT, NODE_TYPES.voiceOutput, 5, 0),
          ].map((n) => [String(n.id), n]),
        ),
        connections: Object.fromEntries([
          voiceCable(FM_INPUT, FM_EXPRESSION),
          voiceCable(FM_INPUT, INDEX_ENVELOPE),
          voiceCable(FM_INPUT, AMP_ENVELOPE),
          voiceCable(FM_EXPRESSION, MODULATOR, PITCH_SLOT),
          voiceCable(FM_EXPRESSION, CARRIER, PITCH_SLOT),
          voiceCable(MODULATOR, CARRIER, 0),
          voiceCable(INDEX_ENVELOPE, CARRIER, AMOUNT_SLOT),
          voiceCable(CARRIER, AMP),
          voiceCable(AMP_ENVELOPE, AMP, 1),
          voiceCable(AMP, FM_OUTPUT),
        ]),
      },
    },
  ] as never),
  connections: [],
};

// The electric piano of 1980s FM synths (docs/design/voice-instrument-roadmap.md, C9): six sine operators in three pairs,
// each a modulator into a carrier, as the DX7's "E.PIANO 1" has them. Operator 2, fourteen times the note's pitch, makes
// the tine; 4 and 6, at the pitch, the body, with 5 and 6 a little out of tune so it beats.
//
// An operator's level falls in dB, so an ADSR falls to 0 and a Curve turns it into the Level's depth, 60 dB in all, with
// the bend where the first, quicker decay ends. The operators' Level slots add up: envelope, velocity and, on
// operator 6, less modulation up the keyboard. Its Feedback follows that Level.
const EP = {
  input: 1,
  expression: 2,
  output: 3,
  amp: 4,
  gate: 5,
  velocity: 6,
  damping: 7,
  spread: 8,
  /** The envelopes: operator 1's, 2's, 3 and 5's, and 4 and 6's. */
  envelopes: { carrier1: 9, tine: 10, carriers: 11, modulators: 12 },
} as const;
const operatorId = (n: number) => 20 + n;
const curveOf = (envelope: number) => envelope + 4;

/** The part of the pitch's whole range on a Decay or Release that makes it 2.8 times as fast four octaves up. */
const KEY_RATE = -0.677;
/** The velocity curve's depth on a Level for each step of an operator's velocity sensitivity. */
const VELOCITY_STEP = 0.1254;

/** A Curve node's shape, from its input (-1 to 1) to its output, in straight lines. */
const curve = (points: Array<[number, number]>): CurvePoint[] => points.map(([x, y]) => [Math.round(((x + 1) / 2) * TICKS_PER_BEAT), y, 0, 0]);

const slots = (modulations: Array<[param: string, depth: number]>, first: number) =>
  Object.fromEntries(modulations.map(([param, depth], i) => [first + i, { param, depth, active: true }]));

interface Operator {
  n: number;
  at: [number, number];
  params?: Record<string, number>;
  envelope: number;
  /** 0 to 7: how much softer notes turn it down. */
  velocity?: number;
  /** Its share of the detuning, in cents at the curve's top. */
  detune?: number;
  damped?: boolean;
  into?: number;
}

const EP_OPERATORS: Operator[] = [
  { n: 6, at: [4, 0], params: { level: -15.05, feedback: 100, feedbackLevel: 1 }, envelope: EP.envelopes.modulators, velocity: 6, detune: 20, damped: true, into: 5 },
  { n: 4, at: [4, 2], params: { level: -7.53 }, envelope: EP.envelopes.modulators, velocity: 6, into: 3 },
  // Fourteen times the pitch: 45.69 semitones up.
  { n: 2, at: [4, 4], params: { level: -30.86, coarse: 46, fine: -31.17 }, envelope: EP.envelopes.tine, velocity: 7, into: 1 },
  { n: 5, at: [5, 0], params: { level: -6, fmAmount: 100 }, envelope: EP.envelopes.carriers, detune: -20 },
  { n: 3, at: [5, 2], params: { level: -6, fmAmount: 100 }, envelope: EP.envelopes.carriers, velocity: 2 },
  { n: 1, at: [5, 4], params: { level: -6, fmAmount: 100 }, envelope: EP.envelopes.carrier1, velocity: 2, detune: 8.57 },
];

// Each envelope's time from the top to silence and back from it at C4, and where its first decay ends: at which level of
// the ADSR, and how far down, as a share of 60 dB.
const EP_ENVELOPES: Array<{ id: number; decayMs: number; releaseMs: number; bend: [number, number] }> = [
  { id: EP.envelopes.modulators, decayMs: 12858, releaseMs: 416, bend: [0.9827, -0.0502] },
  { id: EP.envelopes.carriers, decayMs: 13303, releaseMs: 416, bend: [0.9498, -0.0502] },
  { id: EP.envelopes.tine, decayMs: 1675, releaseMs: 21, bend: [0.9253, -0.301] },
  { id: EP.envelopes.carrier1, decayMs: 6651, releaseMs: 69, bend: [0.699, -0.301] },
];

const operatorSlots = (op: Operator) => {
  const all: Array<{ source: number; param: string; depth: number }> = [
    { source: EP.expression, param: 'pitch', depth: 1 },
    { source: curveOf(op.envelope), param: 'level', depth: 1 },
  ];
  if (op.velocity) all.push({ source: EP.velocity, param: 'level', depth: op.velocity * VELOCITY_STEP });
  if (op.damped) all.push({ source: EP.damping, param: 'level', depth: 1 });
  if (op.detune) all.push({ source: EP.spread, param: 'fine', depth: op.detune / 200 });
  return all;
};

const VELOCITY_PORT = 3;

const fmElectricPiano: Patch = {
  key: 'fm-electric-piano',
  name: 'FM Electric Piano',
  hint: 'An instrument. Cable the Sequencer into it, and it into the chain',
  nodes: row([
    {
      type: NODE_TYPES.voiceInstrument,
      at: [0, 0],
      voice: {
        nodes: Object.fromEntries(
          [
            voiceNode(EP.input, NODE_TYPES.voiceInput, 0, 2),
            voiceNode(EP.expression, NODE_TYPES.noteExpression, 1, -2),
            {
              // Velocity in dB, against 0 at about 100 of 127.
              ...voiceNode(EP.velocity, NODE_TYPES.modCurve, 2, -2),
              modulationShape: curve([
                [-1, -1], [0, -1], [0.0315, -0.9563], [0.063, -0.8313], [0.126, -0.6688], [0.189, -0.5438], [0.252, -0.4563],
                [0.378, -0.3125], [0.504, -0.2063], [0.63, -0.0938], [0.7874, 0.0063], [0.8819, 0.0438], [1, 0.0938],
              ]),
            },
            {
              // Operator 6 falls by 19 dB over the four octaves from B3, so high notes stay smooth.
              ...voiceNode(EP.damping, NODE_TYPES.modCurve, 3, -2),
              modulationShape: curve([[-1, 0], [-0.0083, 0], [0.2, -0.319], [1, -0.319]]),
            },
            {
              // The detuning in cents: wider down the keyboard, so the beating stays slow all the way up.
              ...voiceNode(EP.spread, NODE_TYPES.modCurve, 4, -2),
              modulationShape: curve([
                [-1, 0.8604], [-0.15, 0.8604], [-0.1, 0.6941], [-0.05, 0.5446], [0, 0.4186], [0.05, 0.3168], [0.1, 0.2368],
                [0.15, 0.1753], [0.2, 0.1287], [1, 0.1287],
              ]),
            },
            ...EP_ENVELOPES.flatMap(({ id, decayMs, releaseMs, bend }, i) => [
              voiceNode(id, NODE_TYPES.adsr, 2, 2 * i, { attackMs: 1, decayMs, sustain: 0, releaseMs, constantRate: 1 }, slots([['decayMs', KEY_RATE], ['releaseMs', KEY_RATE]], 2)),
              { ...voiceNode(curveOf(id), NODE_TYPES.modCurve, 3, 2 * i), modulationShape: curve([[-1, -1], [0, -1], bend, [1, 0]]) },
            ]),
            ...EP_OPERATORS.map((op) =>
              voiceNode(operatorId(op.n), NODE_TYPES.oscillator, op.at[0], op.at[1], { position: 0, ...op.params }, slots(operatorSlots(op).map((s) => [s.param, s.depth]), PITCH_SLOT)),
            ),
            // Closes the voice once the operators have fallen their 60 dB: it stays up until late in its release.
            voiceNode(EP.gate, NODE_TYPES.adsr, 5, 6, { attackMs: 0, decayMs: 0, sustain: 100, releaseMs: 600, releaseHandleTime: 100, releaseHandleLevel: 0 }, slots([['releaseMs', KEY_RATE]], 2)),
            voiceNode(EP.amp, NODE_TYPES.gain, 6, 2, { gainDb: -12, amplitude: 0 }, slots([['amplitude', 0.5]], 1)),
            voiceNode(EP.output, NODE_TYPES.voiceOutput, 7, 2),
          ].map((n) => [String(n.id), n]),
        ),
        connections: Object.fromEntries([
          voiceCable(EP.input, EP.expression),
          voiceCable(EP.input, EP.gate),
          voiceCable(EP.expression, EP.gate, 2),
          voiceCable(EP.expression, EP.velocity, 0, VELOCITY_PORT),
          voiceCable(EP.expression, EP.damping),
          voiceCable(EP.expression, EP.spread),
          ...EP_ENVELOPES.flatMap(({ id }) => [
            voiceCable(EP.input, id),
            voiceCable(EP.expression, id, 2),
            voiceCable(EP.expression, id, 3),
            voiceCable(id, curveOf(id)),
          ]),
          ...EP_OPERATORS.flatMap((op) => [
            ...operatorSlots(op).map((s, i) => voiceCable(s.source, operatorId(op.n), PITCH_SLOT + i)),
            op.into ? voiceCable(operatorId(op.n), operatorId(op.into)) : voiceCable(operatorId(op.n), EP.amp),
          ]),
          voiceCable(EP.gate, EP.amp, 1),
          voiceCable(EP.amp, EP.output),
        ]),
      },
    },
  ] as never),
  connections: [],
};

export const PATCHES: Patch[] = [
  dubDelay,
  resonator,
  flanger,
  multibandCompressor,
  midSide,
  pluckedString,
  twoOperatorFm,
  fmElectricPiano,
];

/** What's in a patch that's a component, in the form the engine reads. Its ids are only its own: the engine gives it new ones. */
export function patchComponent(patch: Patch): ComponentGraph | undefined {
  const box = patch.box;
  if (!box) return undefined;

  const idOf = (index: number) => index + 1;
  const input = patch.nodes.length + 1;
  const output = patch.nodes.length + 2;
  const fixed = (id: number, type: string, x: number) => ({ id, type, params: {}, x, y: 0, bypassed: false, modulations: {} });
  const right = Math.max(...patch.nodes.map((n) => n.x ?? 0)) + SPACING;
  const inner = patch.connections.map((c) => ({ fromNode: idOf(c.from), fromPort: c.fromPort, toNode: idOf(c.to), toPort: c.toPort }));
  const edge = [
    ...box.input.map((i) => ({ fromNode: input, fromPort: 0, toNode: idOf(i.to), toPort: i.toPort })),
    { fromNode: idOf(box.output), fromPort: 0, toNode: output, toPort: 0 },
  ];
  const nodes = [
    ...patch.nodes.map((n, i) => ({ ...n, id: idOf(i), params: n.params ?? {}, bypassed: false, modulations: n.modulations ?? {} })),
    fixed(input, NODE_TYPES.componentInput, -SPACING),
    fixed(output, NODE_TYPES.componentOutput, right),
  ];

  return {
    name: patch.name,
    graph: {
      nodes: Object.fromEntries(nodes.map((n) => [String(n.id), n])),
      connections: Object.fromEntries([...inner, ...edge].map((c) => [`${c.fromNode}:${c.fromPort}>${c.toNode}:${c.toPort}`, c])),
    } as unknown as TrackGraph,
    inputs: [{ type: 'audio', name: 'In' }],
    outputs: [{ type: 'audio', name: 'Out' }],
    exposed: box.controls.map((c) => ({ nodeId: idOf(c.node), param: c.param, name: c.name })),
  };
}

/** The command that adds a patch with its first node at a point. */
export function patchCommand(patch: Patch, trackId: number, scope: { voiceNodeId?: number }, x: number, y: number): Command {
  const component = patchComponent(patch);
  if (component) return { command: 'addNodes', args: { trackId, ...scope, nodes: [{ type: NODE_TYPES.component, component, x, y }] } };

  return {
    command: 'addNodes',
    args: {
      trackId,
      ...scope,
      nodes: patch.nodes.map((n) => ({ ...n, x: (n.x ?? 0) + x, y: (n.y ?? 0) + y })),
      connections: patch.connections,
    },
  };
}
