import { NODE_TYPES, type GraphNode } from '../bridge/protocol';
import { drumParamApplies } from '../dock/drumSynth';
import { stepParam } from './stepShape';

// The parameters that apply right now. The LFO's (docs/design/modulation.md, M4): a free-running LFO has a rate in
// ms, a tempo-synced one a cycle as a note length. The oscillator's depend on its table, unison and phase mode.
// The inspector and the dock show the same ones.

/** Whether an LFO, a Random or a Steps is tempo-synced (a new Steps is, the others aren't). */
export const lfoSynced = (node: GraphNode) => (node.params.sync ?? (node.type === NODE_TYPES.steps ? 1 : 0)) >= 0.5;

/** Whether an LFO plays its shape once from each note (voice-instrument-roadmap.md, B6). */
export const lfoEnvelope = (node: GraphNode) => node.type === NODE_TYPES.lfo && Math.round(node.params.mode ?? 0) === 1;

/** Whether a node's parameter applies in its current mode (always, for anything but an LFO, a Random or a Steps, whose rate
    or synced cycle shows, an oscillator or a Drum Synth, whose pads show their own model's). */
export function paramApplies(node: GraphNode, paramId: string) {
  if (node.type === NODE_TYPES.oscillator) return oscillatorParamApplies(node, paramId);
  if (node.type === NODE_TYPES.drumSynth) return drumParamApplies(node, paramId);
  if (node.type !== NODE_TYPES.lfo && node.type !== NODE_TYPES.random && node.type !== NODE_TYPES.steps) return true;
  if (paramId === 'rateMs') return !lfoSynced(node);
  if (paramId === 'cycle') return lfoSynced(node);
  return true;
}

/** Resonators' model that is a whole keyboard of strings (modelChoices in engine/src/Resonators.cpp). */
const SEMITONES = 6;

/** Whether an amount that is 0 by default is turned up or moved by a modulation. */
const turnedUp = (node: GraphNode, paramId: string) =>
  (node.params[paramId] ?? 0) > 0 || Object.values(node.modulations ?? {}).some((slot) => slot.param === paramId);

/** Whether an oscillator's notes start at random places in its cycle: it runs free, or has some Random phase. */
const startsAtRandom = (node: GraphNode) => (node.params.free ?? 0) >= 0.5 || turnedUp(node, 'randomPhase');

/**
 * Whether a parameter that is shown does anything now (docs/ui-review-2026-11-10.md, 1.8): controls that don't are
 * dimmed rather than hidden, because the mode beside them brings them back. A fixed velocity is used only when
 * velocity is "Fixed", the Chord's strum order only when it strums.
 */
export function paramActive(node: GraphNode, paramId: string) {
  // A seed picks the random values unless they're new on every play; the Sampler's only for random takes (A3), the
  // oscillator's only for a start that isn't fixed.
  if (
    node.type === NODE_TYPES.oscillator ||
    node.type === NODE_TYPES.noise ||
    node.type === NODE_TYPES.grains ||
    node.type === NODE_TYPES.partials ||
    node.type === NODE_TYPES.random ||
    node.type === NODE_TYPES.sampler ||
    node.type === NODE_TYPES.sampleVoice
  ) {
    const takes = node.type === NODE_TYPES.sampler || node.type === NODE_TYPES.sampleVoice;
    const random = node.type === NODE_TYPES.oscillator ? startsAtRandom(node) : !takes || (node.params.takes ?? 0) >= 0.5;
    if (paramId === 'seed') return random && (node.params.newPerPlay ?? 0) < 0.5;
    if (paramId === 'newPerPlay') return random;
  }
  // Partials' comb and drift are placed and timed only once there is any.
  if (node.type === NODE_TYPES.partials) {
    if (paramId === 'combSpacing' || paramId === 'combShift') return turnedUp(node, 'comb');
    if (paramId === 'driftRate') return turnedUp(node, 'levelDrift') || turnedUp(node, 'pitchDrift');
  }
  // Resonators' Semitones are as loud wherever they are struck.
  if (node.type === NODE_TYPES.resonators && paramId === 'position') return Math.round(node.params.model ?? 1) !== SEMITONES;
  // Grains' pitch steps only once its pitch scatters, and its built-in sound only without a file.
  if (node.type === NODE_TYPES.grains) {
    if (paramId === 'pitchSteps') return (node.params.pitchSpray ?? 0) > 0;
    if (paramId === 'sound') return !node.fileId;
  }
  // A Controller's CC number only for a CC; the Voice Instrument's steal policy only in Poly, the glide mode only with a
  // glide, and the unison detune and spread only with more than one voice (voice-instrument-roadmap.md, A4, A6).
  if (node.type === NODE_TYPES.controller && paramId === 'cc') return Math.round(node.params.kind ?? 0) === 0;
  if (node.type === NODE_TYPES.voiceInstrument) {
    if (paramId === 'steal') return Math.round(node.params.mode ?? 0) === 0;
    if (paramId === 'glideMode') return (node.params.glideMs ?? 0) > 0;
    if (paramId === 'unisonDetune' || paramId === 'unisonSpread') return Math.round(node.params.unison ?? 1) > 1;
  }
  if ((node.type === NODE_TYPES.arpeggiator || node.type === NODE_TYPES.noteRepeat) && paramId === 'fixedVelocity') {
    return Math.round(node.params.velocity ?? 0) === 1;
  }
  if (node.type === NODE_TYPES.chord && paramId === 'strumOrder') return (node.params.strum ?? 0) > 0;
  // An LFO's sustain point is its Envelope mode's; retriggering and the start phase are the looping mode's (B6).
  if (node.type === NODE_TYPES.lfo) {
    if (paramId === 'sustain') return lfoEnvelope(node);
    if (paramId === 'retrigger' || paramId === 'phase') return !lfoEnvelope(node);
  }
  // A Steps' mode is for a sequence that a note starts, and the steps past its count don't play (sound-nodes.md, ND17).
  if (node.type === NODE_TYPES.steps) {
    if (paramId === 'mode') return (node.params.retrigger ?? 1) >= 0.5;
    const step = /^(?:value|length|glide)(\d+)$/.exec(paramId);
    if (step) return Number(step[1]) <= Math.round(stepParam(node.params, 'steps'));
  }
  // Random's timing is the stepped modes', its smoothing the stepped ones' (On trigger and Stepped); Quantise's steps
  // apply to Steps, its scale and root to Scale (voice-instrument-roadmap.md, B1, B3).
  if (node.type === NODE_TYPES.random) {
    const mode = Math.round(node.params.mode ?? 1);
    if (paramId === 'sync' || paramId === 'rateMs' || paramId === 'cycle') return mode !== 0;
    if (paramId === 'smoothMs') return mode !== 2;
  }
  if (node.type === NODE_TYPES.quantise) {
    const scale = Math.round(node.params.mode ?? 0) === 1;
    if (paramId === 'steps') return !scale;
    if (paramId === 'scale' || paramId === 'root') return scale;
  }
  // The Filter's Ladder and Diode modes are always 24 dB/oct and its Sallen-Key 12, and its combs and Peak have no slope
  // (modern-bass.md, MB9, MB10); Comb's Damping is in its feedback
  // loop (voice-instrument-roadmap.md, E1, E2; sound-nodes.md, ND8).
  // Its Count is for the Notches and the Disperser, which have no slope (modern-bass.md, MB5).
  if (node.type === NODE_TYPES.filter && paramId === 'slope') return [0, 1, 2, 3, BAND_REJECT_MODE].includes(Math.round(node.params.mode ?? 0));
  if (node.type === NODE_TYPES.filter && paramId === 'count') return [NOTCHES_MODE, DISPERSER_MODE].includes(Math.round(node.params.mode ?? 0));
  // How far apart the Band-reject's edges are (MB10 there).
  if (node.type === NODE_TYPES.filter && paramId === 'width') return Math.round(node.params.mode ?? 0) === BAND_REJECT_MODE;
  // Neither those two nor Comb + and Comb - (MB9 there) read the FM input (sound-nodes.md, ND13).
  if (node.type === NODE_TYPES.filter && paramId === 'fmAmount') return ![NOTCHES_MODE, DISPERSER_MODE, COMB_PLUS_MODE, COMB_MINUS_MODE].includes(Math.round(node.params.mode ?? 0));
  // The Low-pass Gate's resonance is its Low-pass mode's (sound-nodes.md, ND14).
  if (node.type === NODE_TYPES.lowPassGate && paramId === 'resonance') return Math.round(node.params.mode ?? 0) === GATE_LOW_PASS;
  if (node.type === NODE_TYPES.comb && paramId === 'damping') return Math.round(node.params.mode ?? 1) === COMB_FEEDBACK;
  return paramApplies(node, paramId);
}

// Some of the Filter's modes. From 0 to 3 are the low-, high- and band-pass and the notch.
const NOTCHES_MODE = 7;
const DISPERSER_MODE = 8;
const COMB_PLUS_MODE = 9;
const COMB_MINUS_MODE = 10;
const BAND_REJECT_MODE = 12;
const COMB_FEEDBACK = 1;
const GATE_LOW_PASS = 1;

// The oscillator's Position applies to a table of several frames (not the one drawn cycle), its Table without a file
// and its Frame size with one (docs/design/voice-instrument-roadmap.md, A7); detune and spread to unison, the phase and
// random phase unless it runs free (docs/design/phase12-voice-scope.md, V14).
const DRAWN_TABLE = 4;

function oscillatorParamApplies(node: GraphNode, paramId: string) {
  const drawn = !node.fileId && Math.round(node.params.table ?? 0) === DRAWN_TABLE;
  if (paramId === 'position') return !drawn;
  if (paramId === 'table') return !node.fileId;
  if (paramId === 'frameSize') return !!node.fileId;
  if (paramId === 'detune' || paramId === 'spread') return Math.round(node.params.unison ?? 1) > 1;
  if (paramId === 'phase' || paramId === 'randomPhase') return (node.params.free ?? 0) < 0.5;
  return true;
}
