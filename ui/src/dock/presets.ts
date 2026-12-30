import { NODE_TYPES, type Command, type CurvePoint, type DrumPad, type GraphNode, type NodeTypeInfo, type Track, type TrackGraph } from '../bridge/protocol';
import * as bridge from '../bridge/bridge';
import { MAX_STEPS } from '../graph/stepShape';
import { dispatch, useDawg } from '../store/store';
import { DRUM_KITS, kitCommands } from './drumKits';
import { ASYMMETRIC_PRESETS } from './waveshaper';

// Presets for DAWg built-in nodes (reverb, convolution reverb, delay, limiter, eq, filter, compressor, gate, expander, saturator,
// clipper, waveshaper, bit crusher,
// chorus, flanger, phaser, rotary, ott, frequencyShifter, pitchShifter, lowPassGate, utility, lfo, adsr, stages, steps).
// Provides factory presets, user-defined custom preset persistence, and application dispatching.

export interface NodePreset {
  id: string;
  name: string;
  type: string;
  category?: string;
  params: Record<string, number>;
  /** LFO presets: the one-cycle shape; Waveshaper presets: the drawn curve. Loading the preset replaces it too. */
  shape?: CurvePoint[];
  /** Drum Synth kits: the sixteen pads (docs/design/drum-synth.md, DR13). Loading the kit sets their names, models,
      choke groups and Mono; outputs and locks stay. */
  drumPads?: DrumPad[];
  /** Drum Synth kits: the graphs of the pads that have one, by the pads' `voice` (DR17). */
  padVoices?: TrackGraph;
  /** What the preset sounds like, for its tooltip. */
  description?: string;
  isUser?: boolean;
}

const STORAGE_KEY = 'dawg_user_presets';

// Note lengths by their index in lfoCycleChoices, and a pitch as a Steps value whose whole way up is an octave.
const STEP_SIXTEENTH = 7;
const STEP_QUARTER = 13;
const semitones = (count: number) => (100 * count) / 12;

/** A Steps preset from its steps' values, lengths (1 unless given) and glides (none unless given); it sets all sixteen. */
function stepsPreset(id: string, name: string, steps: [number, number?, number?][], rest: Record<string, number>): NodePreset {
  const each = Array.from({ length: MAX_STEPS }, (_, i) => {
    const [value, length = 1, glide = 0] = steps[i] ?? [0];
    return { [`value${i + 1}`]: value, [`length${i + 1}`]: length, [`glide${i + 1}`]: glide };
  });
  return {
    id,
    name,
    type: NODE_TYPES.steps,
    params: Object.assign({ steps: steps.length, sync: 1, retrigger: 1, mode: 0 }, ...each, rest),
  };
}

export const FACTORY_PRESETS: Record<string, NodePreset[]> = {
  [NODE_TYPES.drumSynth]: DRUM_KITS,
  // Note lengths by their index in the delay's choices: 7 is 1/16, 10 is 1/8, 12 is 1/8., 13 is 1/4.
  [NODE_TYPES.delay]: [
    {
      id: 'delay-slapback',
      name: 'Slapback',
      type: NODE_TYPES.delay,
      category: 'Short',
      params: { sync: 0, link: 1, pingPong: 0, timeL: 110, timeR: 110, feedback: 10, lowCut: 120, highCut: 6000, mix: 25 },
    },
    {
      id: 'delay-dotted-eighth',
      name: 'Dotted eighth',
      type: NODE_TYPES.delay,
      category: 'Rhythmic',
      params: { sync: 1, link: 1, pingPong: 0, noteL: 12, noteR: 12, feedback: 40, lowCut: 150, highCut: 8000, mix: 25 },
    },
    {
      id: 'delay-ping-pong',
      name: 'Ping-pong eighths',
      type: NODE_TYPES.delay,
      category: 'Rhythmic',
      params: { sync: 1, link: 1, pingPong: 1, noteL: 10, noteR: 10, feedback: 50, lowCut: 200, highCut: 9000, mix: 30 },
    },
    {
      id: 'delay-dub',
      name: 'Dub echo',
      type: NODE_TYPES.delay,
      category: 'Creative',
      params: { sync: 1, link: 1, pingPong: 0, noteL: 13, noteR: 13, feedback: 75, lowCut: 300, highCut: 2500, mix: 35 },
    },
  ],

  [NODE_TYPES.limiter]: [
    {
      id: 'limiter-safety',
      name: 'Safety',
      type: NODE_TYPES.limiter,
      category: 'Mix',
      params: { gain: 0, ceiling: -0.3, release: 100 },
    },
    {
      id: 'limiter-loud',
      name: 'Loud master',
      type: NODE_TYPES.limiter,
      category: 'Master',
      params: { gain: 6, ceiling: -1, release: 150 },
    },
    {
      id: 'limiter-punchy',
      name: 'Punchy drums',
      type: NODE_TYPES.limiter,
      category: 'Drums',
      params: { gain: 4, ceiling: -1, release: 30 },
    },
  ],

  [NODE_TYPES.loopReverb]: [
    {
      id: 'reverb-concert-hall',
      name: 'Concert Hall',
      type: NODE_TYPES.loopReverb,
      category: 'Halls',
      params: { feedback: 75, diffusion: 80, size: 85, predelay: 25, earlyTiming: 45, width: 90, damp: 35, thin: 25, modulation: 30, mix: 35, seed: 1 },
    },
    {
      id: 'reverb-vocal-plate',
      name: 'Vocal Plate',
      type: NODE_TYPES.loopReverb,
      category: 'Plates',
      params: { feedback: 55, diffusion: 95, size: 60, predelay: 15, earlyTiming: 30, width: 70, damp: 15, thin: 40, modulation: 45, mix: 25, seed: 42 },
    },
    {
      id: 'reverb-short-ambience',
      name: 'Short Ambience',
      type: NODE_TYPES.loopReverb,
      category: 'Rooms',
      params: { feedback: 25, diffusion: 60, size: 25, predelay: 0, earlyTiming: 20, width: 80, damp: 40, thin: 15, modulation: 10, mix: 20, seed: 100 },
    },
    {
      id: 'reverb-drum-room',
      name: 'Drum Room',
      type: NODE_TYPES.loopReverb,
      category: 'Rooms',
      params: { feedback: 40, diffusion: 70, size: 40, predelay: 8, earlyTiming: 50, width: 65, damp: 50, thin: 35, modulation: 15, mix: 20, seed: 777 },
    },
    {
      id: 'reverb-deep-space',
      name: 'Deep Space',
      type: NODE_TYPES.loopReverb,
      category: 'Creative',
      params: { feedback: 92, diffusion: 85, size: 100, predelay: 45, earlyTiming: 60, width: 100, damp: 20, thin: 10, modulation: 50, mix: 40, seed: 1234 },
    },
    {
      id: 'reverb-spring-bloom',
      name: 'Spring Bloom',
      type: NODE_TYPES.loopReverb,
      category: 'Creative',
      params: { feedback: 65, diffusion: 50, size: 50, predelay: 5, earlyTiming: 80, width: 50, damp: 60, thin: 50, modulation: 60, mix: 30, seed: 999 },
    },
  ],

  [NODE_TYPES.eq]: [
    {
      id: 'eq-vocal-air',
      name: 'Vocal Air & Presence',
      type: NODE_TYPES.eq,
      category: 'Vocal',
      params: {
        hpOn: 1, hpUsed: 1, hpFreq: 85, hpSlope: 1,
        lowOn: 1, lowUsed: 1, lowFreq: 220, lowGain: -2.5, lowQ: 1,
        mid3On: 1, mid3Used: 1, mid3Freq: 3200, mid3Gain: 3.0, mid3Q: 1.2,
        highOn: 1, highUsed: 1, highFreq: 11000, highGain: 4.0, highQ: 1,
      },
    },
    {
      id: 'eq-bass-tightener',
      name: 'Bass Tightener',
      type: NODE_TYPES.eq,
      category: 'Bass',
      params: {
        hpOn: 1, hpUsed: 1, hpFreq: 32, hpSlope: 2,
        lowOn: 1, lowUsed: 1, lowFreq: 70, lowGain: 3.5, lowQ: 1,
        mid1On: 1, mid1Used: 1, mid1Freq: 280, mid1Gain: -4.0, mid1Q: 1.4,
        lpOn: 1, lpUsed: 1, lpFreq: 6000, lpSlope: 1,
      },
    },
    {
      id: 'eq-acoustic-warmth',
      name: 'Acoustic Warmth',
      type: NODE_TYPES.eq,
      category: 'Instruments',
      params: {
        hpOn: 1, hpUsed: 1, hpFreq: 70, hpSlope: 1,
        mid1On: 1, mid1Used: 1, mid1Freq: 380, mid1Gain: -3.0, mid1Q: 1.3,
        mid3On: 1, mid3Used: 1, mid3Freq: 4500, mid3Gain: 2.5, mid3Q: 0.9,
        highOn: 1, highUsed: 1, highFreq: 10000, highGain: 2.0, highQ: 1,
      },
    },
    {
      id: 'eq-mid-scoop',
      name: 'Mid Scoop / Smile',
      type: NODE_TYPES.eq,
      category: 'Mix',
      params: {
        lowOn: 1, lowUsed: 1, lowFreq: 100, lowGain: 4.0, lowQ: 1,
        mid2On: 1, mid2Used: 1, mid2Freq: 800, mid2Gain: -4.5, mid2Q: 1.2,
        highOn: 1, highUsed: 1, highFreq: 9000, highGain: 4.0, highQ: 1,
      },
    },
    {
      id: 'eq-telephone',
      name: 'Telephone / Radio',
      type: NODE_TYPES.eq,
      category: 'Creative',
      params: {
        hpOn: 1, hpUsed: 1, hpFreq: 500, hpSlope: 3,
        mid2On: 1, mid2Used: 1, mid2Freq: 1800, mid2Gain: 6.0, mid2Q: 2.0,
        lpOn: 1, lpUsed: 1, lpFreq: 3000, lpSlope: 3,
      },
    },
    {
      id: 'eq-sub-clean',
      name: 'Sub Clean (80Hz HP)',
      type: NODE_TYPES.eq,
      category: 'Utility',
      params: { hpOn: 1, hpUsed: 1, hpFreq: 80, hpSlope: 2 },
    },
    {
      id: 'eq-reset',
      name: 'Flat / Reset All',
      type: NODE_TYPES.eq,
      category: 'Utility',
      params: { hpUsed: 0, lowUsed: 0, mid1Used: 0, mid2Used: 0, mid3Used: 0, mid4Used: 0, highUsed: 0, lpUsed: 0 },
    },
  ],

  [NODE_TYPES.filter]: [
    {
      id: 'filter-warm-24db',
      name: 'Warm 24dB Lowpass',
      type: NODE_TYPES.filter,
      params: { mode: 0, cutoff: 1200, resonance: 25, drive: 2.0, slope: 1 },
    },
    {
      id: 'filter-acid-squelch',
      name: 'Acid Resonant Squelch',
      type: NODE_TYPES.filter,
      params: { mode: 0, cutoff: 800, resonance: 85, drive: 9.0, slope: 1 },
    },
    {
      id: 'filter-steep-48db',
      name: 'Steep 48dB Lowpass',
      type: NODE_TYPES.filter,
      params: { mode: 0, cutoff: 2500, resonance: 15, drive: 0.0, slope: 3 },
    },
    {
      id: 'filter-dj-highpass',
      name: 'DJ Highpass Sweep',
      type: NODE_TYPES.filter,
      params: { mode: 1, cutoff: 350, resonance: 30, drive: 1.5, slope: 1 },
    },
    {
      id: 'filter-bandpass',
      name: 'Bandpass Vocalizer',
      type: NODE_TYPES.filter,
      params: { mode: 2, cutoff: 1500, resonance: 60, drive: 3.0, slope: 1 },
    },
    {
      id: 'filter-notch',
      name: 'Notch Phasing',
      type: NODE_TYPES.filter,
      params: { mode: 3, cutoff: 1000, resonance: 75, drive: 4.0, slope: 1 },
    },
    {
      id: 'filter-gentle-12db',
      name: 'Gentle 12dB Rolloff',
      type: NODE_TYPES.filter,
      params: { mode: 0, cutoff: 5000, resonance: 5, drive: 0.0, slope: 0 },
    },
    {
      id: 'filter-diode-ladder',
      name: 'Diode Ladder',
      type: NODE_TYPES.filter,
      params: { mode: 5, cutoff: 700, resonance: 85, drive: 4.0 },
    },
    {
      id: 'filter-screaming-sallen-key',
      name: 'Screaming Sallen-Key',
      type: NODE_TYPES.filter,
      params: { mode: 6, cutoff: 900, resonance: 100, drive: 0 },
    },
    {
      id: 'filter-notch-row',
      name: 'Notch Row',
      type: NODE_TYPES.filter,
      params: { mode: 7, cutoff: 900, resonance: 30, drive: 0, count: 8 },
    },
    {
      id: 'filter-laser-smear',
      name: 'Laser Smear',
      type: NODE_TYPES.filter,
      params: { mode: 8, cutoff: 150, resonance: 20, drive: 0, count: 12 },
    },
  ],

  [NODE_TYPES.compressor]: [
    {
      id: 'init',
      name: 'Init',
      type: NODE_TYPES.compressor,
      category: 'Drums',
      params: {
        threshold: 0,
        ratio: 2.0,
        attack: 25,
        release: 100,
        makeup: 0.0,
        mix: 100,
        detector: 0,
        keyHp: 0,
        keyHpFreq: 100,
        keyLp: 0,
        keyLpFreq: 8000,
      },
    },
    {
      id: 'comp-drum-bus',
      name: 'Drum Bus Glue',
      type: NODE_TYPES.compressor,
      category: 'Drums',
      params: { threshold: -16, ratio: 3.0, attack: 30, release: 100, makeup: 3.0, mix: 100, detector: 0, keyHp: 1, keyHpFreq: 90 },
    },
    {
      id: 'comp-vocal-leveller',
      name: 'Vocal Leveller',
      type: NODE_TYPES.compressor,
      category: 'Vocal',
      params: { threshold: -20, ratio: 4.0, attack: 15, release: 250, makeup: 4.5, mix: 100, detector: 0, keyHp: 0 },
    },
    {
      id: 'comp-punchy-snare',
      name: 'Punchy Snare',
      type: NODE_TYPES.compressor,
      category: 'Drums',
      params: { threshold: -14, ratio: 6.0, attack: 45, release: 60, makeup: 2.0, mix: 100, detector: 0, keyHp: 0 },
    },
    {
      id: 'comp-parallel-smash',
      name: 'Parallel Smash',
      type: NODE_TYPES.compressor,
      category: 'Creative',
      params: { threshold: -28, ratio: 12.0, attack: 0.5, release: 40, makeup: 8.0, mix: 50, detector: 0, keyHp: 0 },
    },
    {
      id: 'comp-gentle-master',
      name: 'Gentle Master Bus',
      type: NODE_TYPES.compressor,
      category: 'Mix',
      params: { threshold: -10, ratio: 1.8, attack: 50, release: 150, makeup: 1.0, mix: 100, detector: 0, keyHp: 1, keyHpFreq: 120 },
    },
  ],

  // Gate and Expander (docs/design/gate-expander.md, N14). Lookahead by index: 0 off, 1 is 0.5 ms, 2 is 1 ms, 3 is 2 ms.
  [NODE_TYPES.gate]: [
    {
      id: 'gate-default',
      name: 'Default',
      type: NODE_TYPES.gate,
      category: 'General',
      params: { threshold: -40, hysteresis: 6, range: -80, attack: 0.5, hold: 20, release: 100, lookahead: 0, detection: 0, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
    {
      id: 'gate-kick',
      name: 'Kick',
      type: NODE_TYPES.gate,
      category: 'Drums',
      params: { threshold: -30, hysteresis: 6, range: -80, attack: 0.05, hold: 30, release: 80, lookahead: 2, detection: 0, keyHp: 0, keyHpFreq: 100, keyLp: 1, keyLpFreq: 150 },
    },
    {
      id: 'gate-snare',
      name: 'Snare',
      type: NODE_TYPES.gate,
      category: 'Drums',
      params: { threshold: -28, hysteresis: 6, range: -80, attack: 0.1, hold: 40, release: 120, lookahead: 2, detection: 0, keyHp: 1, keyHpFreq: 200, keyLp: 0, keyLpFreq: 8000 },
    },
    {
      id: 'gate-toms',
      name: 'Toms',
      type: NODE_TYPES.gate,
      category: 'Drums',
      params: { threshold: -35, hysteresis: 8, range: -80, attack: 0.5, hold: 80, release: 300, lookahead: 2, detection: 0, keyHp: 0, keyHpFreq: 100, keyLp: 1, keyLpFreq: 300 },
    },
    {
      id: 'gate-gentle',
      name: 'Gentle',
      type: NODE_TYPES.gate,
      category: 'General',
      params: { threshold: -45, hysteresis: 4, range: -12, attack: 1, hold: 20, release: 250, lookahead: 0, detection: 0, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
  ],

  [NODE_TYPES.expander]: [
    {
      id: 'expander-default',
      name: 'Default',
      type: NODE_TYPES.expander,
      category: 'General',
      params: { threshold: -40, ratio: 2, range: -40, attack: 1, hold: 10, release: 150, lookahead: 0, detection: 1, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
    {
      id: 'expander-noise',
      name: 'Noise',
      type: NODE_TYPES.expander,
      category: 'Cleanup',
      params: { threshold: -50, ratio: 2, range: -20, attack: 1, hold: 10, release: 200, lookahead: 0, detection: 1, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
    {
      id: 'expander-vocal',
      name: 'Vocal',
      type: NODE_TYPES.expander,
      category: 'Vocal',
      params: { threshold: -45, ratio: 1.5, range: -12, attack: 2, hold: 20, release: 200, lookahead: 0, detection: 1, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
    {
      id: 'expander-tight',
      name: 'Tight',
      type: NODE_TYPES.expander,
      category: 'Drums',
      params: { threshold: -35, ratio: 4, range: -40, attack: 0.5, hold: 10, release: 80, lookahead: 1, detection: 0, keyHp: 0, keyHpFreq: 100, keyLp: 0, keyLpFreq: 8000 },
    },
  ],

  [NODE_TYPES.saturator]: [
    {
      id: 'sat-tape-warmth',
      name: 'Tape Warmth',
      type: NODE_TYPES.saturator,
      params: { drive: 8.0, bias: 5, output: -1.0, mix: 100, oversampling: 1 },
    },
    {
      id: 'sat-tube-drive',
      name: 'Tube Drive & Grit',
      type: NODE_TYPES.saturator,
      params: { drive: 18.0, bias: 20, output: -3.5, mix: 100, oversampling: 1 },
    },
    {
      id: 'sat-crisp-exciter',
      name: 'Crisp Air Exciter',
      type: NODE_TYPES.saturator,
      params: { drive: 12.0, bias: 0, output: -1.5, mix: 40, oversampling: 2 },
    },
    {
      id: 'sat-asymmetric-fuzz',
      name: 'Asymmetric Fuzz',
      type: NODE_TYPES.saturator,
      params: { drive: 28.0, bias: 45, output: -6.0, mix: 100, oversampling: 2 },
    },
    {
      id: 'sat-clean-4x',
      name: 'Clean Saturation 4x',
      type: NODE_TYPES.saturator,
      params: { drive: 6.0, bias: 0, output: 0.0, mix: 100, oversampling: 2 },
    },
  ],

  [NODE_TYPES.clipper]: [
    {
      id: 'clip-transparent-peaks',
      name: 'Transparent Peaks',
      type: NODE_TYPES.clipper,
      params: { drive: 3.0, ceiling: -0.3, knee: 0, output: 0, mix: 100, oversampling: 2 },
    },
    {
      id: 'clip-drum-bus-snap',
      name: 'Drum Bus Snap',
      type: NODE_TYPES.clipper,
      params: { drive: 6.0, ceiling: -1.0, knee: 20, output: 0, mix: 100, oversampling: 1 },
    },
    {
      id: 'clip-soft-warmth',
      name: 'Soft Clip Warmth',
      type: NODE_TYPES.clipper,
      params: { drive: 6.0, ceiling: -3.0, knee: 100, output: 0, mix: 100, oversampling: 1 },
    },
    {
      id: 'clip-master',
      name: 'Master Clipper',
      type: NODE_TYPES.clipper,
      params: { drive: 2.0, ceiling: -0.1, knee: 10, output: 0, mix: 100, oversampling: 2 },
    },
    {
      id: 'clip-per-voice-grit',
      name: 'Per-voice Grit',
      type: NODE_TYPES.clipper,
      params: { drive: 12.0, ceiling: -6.0, knee: 40, output: 0, mix: 100, oversampling: 0 },
    },
  ],

  // Cycles by their index in lfoCycleChoices: 13 is 1/4, 19 is 1/1, 22 is 2/1 (docs/design/modulation-effects.md).
  [NODE_TYPES.chorus]: [
    {
      id: 'chorus-subtle',
      name: 'Subtle',
      type: NODE_TYPES.chorus,
      params: { sync: 0, rate: 0.8, cycle: 19, shape: 0, spread: 90, delay: 15, depth: 15, voices: 2, feedback: 0, mix: 50 },
    },
    {
      id: 'chorus-wide',
      name: 'Wide',
      type: NODE_TYPES.chorus,
      params: { sync: 0, rate: 0.6, cycle: 19, shape: 0, spread: 180, delay: 18, depth: 20, voices: 3, feedback: 0, mix: 50 },
    },
    {
      id: 'chorus-vibrato',
      name: 'Vibrato',
      type: NODE_TYPES.chorus,
      params: { sync: 0, rate: 5, cycle: 19, shape: 0, spread: 0, delay: 6, depth: 40, voices: 1, feedback: 0, mix: 100 },
    },
    {
      id: 'chorus-resonant',
      name: 'Resonant',
      type: NODE_TYPES.chorus,
      params: { sync: 0, rate: 0.5, cycle: 19, shape: 1, spread: 90, delay: 8, depth: 25, voices: 2, feedback: 60, mix: 50 },
    },
  ],

  [NODE_TYPES.flanger]: [
    {
      id: 'flanger-classic',
      name: 'Classic',
      type: NODE_TYPES.flanger,
      params: { sync: 0, rate: 0.2, cycle: 22, shape: 1, spread: 90, delay: 2, depth: 70, feedback: 50, throughZero: 0, mix: 50 },
    },
    {
      id: 'flanger-jet',
      name: 'Jet',
      type: NODE_TYPES.flanger,
      params: { sync: 0, rate: 0.1, cycle: 22, shape: 1, spread: 90, delay: 3, depth: 100, feedback: 85, throughZero: 0, mix: 50 },
    },
    {
      id: 'flanger-hollow',
      name: 'Hollow',
      type: NODE_TYPES.flanger,
      params: { sync: 0, rate: 0.25, cycle: 22, shape: 1, spread: 90, delay: 2, depth: 70, feedback: -70, throughZero: 0, mix: 50 },
    },
    {
      id: 'flanger-tape',
      name: 'Tape',
      type: NODE_TYPES.flanger,
      params: { sync: 0, rate: 0.15, cycle: 22, shape: 0, spread: 90, delay: 3, depth: 100, feedback: 0, throughZero: 1, mix: 50 },
    },
  ],

  [NODE_TYPES.phaser]: [
    {
      id: 'phaser-gentle',
      name: 'Gentle',
      type: NODE_TYPES.phaser,
      params: { sync: 0, rate: 0.4, cycle: 19, shape: 0, spread: 90, stages: 1, centre: 700, depth: 60, feedback: 40, mix: 50 },
    },
    {
      id: 'phaser-deep',
      name: 'Deep',
      type: NODE_TYPES.phaser,
      params: { sync: 0, rate: 0.3, cycle: 19, shape: 0, spread: 90, stages: 3, centre: 600, depth: 70, feedback: 70, mix: 50 },
    },
    {
      id: 'phaser-swirl',
      name: 'Swirl',
      type: NODE_TYPES.phaser,
      params: { sync: 0, rate: 0.15, cycle: 19, shape: 0, spread: 180, stages: 5, centre: 800, depth: 80, feedback: 50, mix: 50 },
    },
    {
      id: 'phaser-synced',
      name: 'Synced',
      type: NODE_TYPES.phaser,
      params: { sync: 1, rate: 0.4, cycle: 13, shape: 1, spread: 90, stages: 1, centre: 1000, depth: 60, feedback: 40, mix: 50 },
    },
  ],

  [NODE_TYPES.ott]: [
    {
      id: 'ott-full',
      name: 'Over the Top',
      type: NODE_TYPES.ott,
      params: { depth: 100, time: 100, up: 100, down: 100, low: 0, mid: 0, high: 0, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
    {
      id: 'ott-growl',
      name: 'Growl',
      type: NODE_TYPES.ott,
      params: { depth: 100, time: 60, up: 100, down: 100, low: -6, mid: 0, high: 2, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
    {
      id: 'ott-presence',
      name: 'Bring Up the Quiet',
      type: NODE_TYPES.ott,
      params: { depth: 60, time: 100, up: 100, down: 0, low: 0, mid: 0, high: 0, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
    {
      id: 'ott-glue',
      name: 'A Touch',
      type: NODE_TYPES.ott,
      params: { depth: 20, time: 100, up: 100, down: 100, low: 0, mid: 0, high: 0, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
    {
      id: 'ott-air',
      name: 'Air',
      type: NODE_TYPES.ott,
      params: { depth: 40, time: 100, up: 100, down: 100, low: -3, mid: 0, high: 4, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
    {
      id: 'ott-pump',
      name: 'Slow Pump',
      type: NODE_TYPES.ott,
      params: { depth: 100, time: 300, up: 100, down: 100, low: 0, mid: 0, high: 0, lowCross: 88.3, highCross: 2500, input: 0, output: 0 },
    },
  ],

  [NODE_TYPES.lowPassGate]: [
    {
      id: 'gate-strike-pluck',
      name: 'West-coast Pluck',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 0, strike: 70, velocity: 50, open: 0, decay: 600, colour: 0, resonance: 60 },
    },
    {
      id: 'gate-strike-bongo',
      name: 'Bongo',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 0, strike: 55, velocity: 60, open: 0, decay: 220, colour: -20, resonance: 60 },
    },
    {
      id: 'gate-strike-marimba',
      name: 'Soft Mallet',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 0, strike: 45, velocity: 70, open: 0, decay: 900, colour: -10, resonance: 60 },
    },
    {
      id: 'gate-strike-ping',
      name: 'Resonant Ping',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 1, strike: 60, velocity: 60, open: 0, decay: 500, colour: 0, resonance: 92 },
    },
    {
      id: 'gate-strike-ring',
      name: 'Long Ring',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 0, strike: 85, velocity: 60, open: 0, decay: 4000, colour: 10, resonance: 60 },
    },
    {
      id: 'gate-strike-level',
      name: 'Level Only',
      type: NODE_TYPES.lowPassGate,
      params: { mode: 2, strike: 80, velocity: 50, open: 0, decay: 500, colour: 0, resonance: 60 },
    },
  ],
  [NODE_TYPES.frequencyShifter]: [
    {
      id: 'shifter-rolling',
      name: 'Rolling Up',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: 0, fine: 0.3, spread: 0, feedback: 40, mix: 50 },
    },
    {
      id: 'shifter-apart',
      name: 'Rolling Apart',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: 0, fine: 0, spread: 0.25, feedback: 40, mix: 50 },
    },
    {
      id: 'shifter-width',
      name: 'Slow Width',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: 0, fine: 0, spread: 1.2, feedback: 0, mix: 100 },
    },
    {
      id: 'shifter-metal',
      name: 'Metal',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: 137, fine: 0, spread: 0, feedback: 0, mix: 100 },
    },
    {
      id: 'shifter-hollow',
      name: 'Hollow',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: -55, fine: 0, spread: 0, feedback: 0, mix: 50 },
    },
    {
      id: 'shifter-spiral',
      name: 'Rising Spiral',
      type: NODE_TYPES.frequencyShifter,
      params: { shift: 35, fine: 0, spread: 2, feedback: 75, mix: 60 },
    },
  ],
  [NODE_TYPES.pitchShifter]: [
    {
      id: 'pitchshifter-octave-up',
      name: 'Octave Above',
      type: NODE_TYPES.pitchShifter,
      params: { shift: 12, bend: 0, fine: 0, spread: 0, sizeMs: 80, delayMs: 0, feedback: 0, mix: 40 },
    },
    {
      id: 'pitchshifter-octave-down',
      name: 'Octave Below',
      type: NODE_TYPES.pitchShifter,
      params: { shift: -12, bend: 0, fine: 0, spread: 0, sizeMs: 80, delayMs: 0, feedback: 0, mix: 45 },
    },
    {
      id: 'pitchshifter-fifth',
      name: 'A Fifth Above',
      type: NODE_TYPES.pitchShifter,
      params: { shift: 7, bend: 0, fine: 0, spread: 0, sizeMs: 80, delayMs: 0, feedback: 0, mix: 40 },
    },
    {
      id: 'pitchshifter-double',
      name: 'Double',
      type: NODE_TYPES.pitchShifter,
      params: { shift: 0, bend: 0, fine: 0, spread: 9, sizeMs: 60, delayMs: 18, feedback: 0, mix: 50 },
    },
    {
      id: 'pitchshifter-shimmer',
      name: 'Shimmer',
      type: NODE_TYPES.pitchShifter,
      params: { shift: 12, bend: 0, fine: 0, spread: 6, sizeMs: 200, delayMs: 180, feedback: 60, mix: 35 },
    },
    {
      id: 'pitchshifter-stairs',
      name: 'Rising Stairs',
      type: NODE_TYPES.pitchShifter,
      params: { shift: 5, bend: 0, fine: 0, spread: 0, sizeMs: 60, delayMs: 250, feedback: 70, mix: 50 },
    },
    {
      id: 'pitchshifter-falling',
      name: 'Falling Echoes',
      type: NODE_TYPES.pitchShifter,
      params: { shift: -2, bend: 0, fine: 0, spread: 0, sizeMs: 60, delayMs: 320, feedback: 75, mix: 45 },
    },
  ],
  [NODE_TYPES.rotary]: [
    {
      id: 'rotary-chorale',
      name: 'Chorale',
      type: NODE_TYPES.rotary,
      params: { speed: 0, brake: 0, horn: 100, drum: 100, runUp: 1, distance: 80, width: 100, drive: 0, mix: 100 },
    },
    {
      id: 'rotary-tremolo',
      name: 'Tremolo',
      type: NODE_TYPES.rotary,
      params: { speed: 100, brake: 0, horn: 100, drum: 100, runUp: 1, distance: 80, width: 100, drive: 0, mix: 100 },
    },
    {
      id: 'rotary-close',
      name: 'Close Microphones',
      type: NODE_TYPES.rotary,
      params: { speed: 100, brake: 0, horn: 100, drum: 100, runUp: 1, distance: 40, width: 130, drive: 0, mix: 100 },
    },
    {
      id: 'rotary-driven',
      name: 'Overdriven Cabinet',
      type: NODE_TYPES.rotary,
      params: { speed: 100, brake: 0, horn: 100, drum: 100, runUp: 1, distance: 80, width: 100, drive: 14, mix: 100 },
    },
    {
      id: 'rotary-lazy',
      name: 'Lazy Motor',
      type: NODE_TYPES.rotary,
      params: { speed: 0, brake: 0, horn: 70, drum: 60, runUp: 4, distance: 60, width: 100, drive: 0, mix: 100 },
    },
    {
      id: 'rotary-guitar',
      name: 'Guitar Swirl',
      type: NODE_TYPES.rotary,
      params: { speed: 55, brake: 0, horn: 100, drum: 80, runUp: 1, distance: 120, width: 140, drive: 0, mix: 60 },
    },
  ],

  // Only parameters: the impulse response stays (docs/design/convolution-reverb.md, the panel).
  [NODE_TYPES.convolutionReverb]: [
    {
      id: 'conv-natural',
      name: 'Natural',
      type: NODE_TYPES.convolutionReverb,
      params: { predelay: 0, start: 0, length: 100, decay: 100, reverse: 0, stretch: 100, normalise: 1, lowCut: 20, highCut: 20000, width: 100, gain: 0, mix: 25 },
    },
    {
      id: 'conv-tight-room',
      name: 'Tight Room',
      type: NODE_TYPES.convolutionReverb,
      params: { predelay: 0, start: 0, length: 40, decay: 60, reverse: 0, stretch: 100, normalise: 1, lowCut: 150, highCut: 20000, width: 100, gain: 0, mix: 25 },
    },
    {
      id: 'conv-dark-hall',
      name: 'Dark Hall',
      type: NODE_TYPES.convolutionReverb,
      params: { predelay: 30, start: 0, length: 100, decay: 100, reverse: 0, stretch: 100, normalise: 1, lowCut: 20, highCut: 5000, width: 100, gain: 0, mix: 30 },
    },
    {
      id: 'conv-reverse-swell',
      name: 'Reverse Swell',
      type: NODE_TYPES.convolutionReverb,
      params: { predelay: 0, start: 0, length: 60, decay: 100, reverse: 1, stretch: 100, normalise: 1, lowCut: 20, highCut: 20000, width: 100, gain: 0, mix: 40 },
    },
    {
      id: 'conv-wide-send',
      name: 'Wide Send',
      type: NODE_TYPES.convolutionReverb,
      params: { predelay: 0, start: 0, length: 100, decay: 100, reverse: 0, stretch: 100, normalise: 1, lowCut: 200, highCut: 20000, width: 150, gain: 0, mix: 100 },
    },
  ],

  [NODE_TYPES.waveshaper]: [
    {
      id: 'ws-gentle-warmth',
      name: 'Gentle Warmth',
      type: NODE_TYPES.waveshaper,
      params: { shape: 0, drive: 6, bias: 0, tone: -2, output: 0, mix: 100, oversampling: 1 },
    },
    {
      id: 'ws-tube-drive',
      name: 'Tube Drive',
      type: NODE_TYPES.waveshaper,
      params: { shape: 1, drive: 12, bias: 0, tone: -3, output: -3, mix: 100, oversampling: 1 },
    },
    {
      id: 'ws-west-coast-fold',
      name: 'West Coast Fold',
      type: NODE_TYPES.waveshaper,
      params: { shape: 2, drive: 18, bias: 0, tone: -4, output: 0, mix: 100, oversampling: 2 },
    },
    {
      id: 'ws-asymmetric-fold',
      name: 'Asymmetric Fold',
      type: NODE_TYPES.waveshaper,
      params: { shape: 2, drive: 15, bias: 40, tone: -3, output: 0, mix: 100, oversampling: 2 },
    },
    {
      id: 'ws-sine-folder',
      name: 'Sine Folder',
      type: NODE_TYPES.waveshaper,
      params: { shape: 3, drive: 18, bias: 0, tone: 0, output: 0, mix: 100, oversampling: 2 },
    },
    {
      id: 'ws-octave-up',
      name: 'Octave Up',
      type: NODE_TYPES.waveshaper,
      params: { shape: 5, drive: 6, bias: 0, tone: -3, output: 0, mix: 100, oversampling: 1 },
    },
    {
      id: 'ws-half-wave-buzz',
      name: 'Half-wave Buzz',
      type: NODE_TYPES.waveshaper,
      params: { shape: 4, drive: 12, bias: 20, tone: 0, output: 0, mix: 100, oversampling: 1 },
    },
    {
      id: 'ws-drawn-steps',
      name: 'Drawn Steps',
      type: NODE_TYPES.waveshaper,
      params: { shape: 6, drive: 0, bias: 0, tone: -3, output: 0, mix: 100, oversampling: 2, symmetric: 1 },
      shape: ASYMMETRIC_PRESETS.Steps,
    },
    {
      id: 'ws-drawn-half-wave',
      name: 'Drawn Half-wave',
      type: NODE_TYPES.waveshaper,
      params: { shape: 6, drive: 3, bias: 0, tone: -2, output: 0, mix: 100, oversampling: 1, symmetric: 0 },
      shape: ASYMMETRIC_PRESETS.Half,
    },
  ],

  [NODE_TYPES.bitcrusher]: [
    {
      id: 'bc-default',
      name: 'Default',
      type: NODE_TYPES.bitcrusher,
      category: 'General',
      params: { bits: 8, quantiser: 0, rateMode: 0, rate: 11000, note: 24, jitter: 0, antiAlias: 0, smooth: 0, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
    {
      id: 'bc-8-bit',
      name: '8-bit',
      type: NODE_TYPES.bitcrusher,
      category: 'General',
      params: { bits: 8, quantiser: 0, rateMode: 0, rate: 22000, note: 24, jitter: 0, antiAlias: 0, smooth: 0, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
    {
      id: 'bc-console',
      name: 'Console',
      type: NODE_TYPES.bitcrusher,
      category: 'Retro',
      params: { bits: 4, quantiser: 1, rateMode: 0, rate: 16000, note: 24, jitter: 0, antiAlias: 0, smooth: 0, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
    {
      id: 'bc-telephone',
      name: 'Telephone',
      type: NODE_TYPES.bitcrusher,
      category: 'Retro',
      params: { bits: 12, quantiser: 0, rateMode: 0, rate: 8000, note: 24, jitter: 0, antiAlias: 1, smooth: 1, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
    {
      id: 'bc-old-sampler',
      name: 'Old Sampler',
      type: NODE_TYPES.bitcrusher,
      category: 'Retro',
      params: { bits: 12, quantiser: 0, rateMode: 0, rate: 26000, note: 24, jitter: 0, antiAlias: 0, smooth: 1, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
    {
      id: 'bc-1-bit-fuzz',
      name: '1-bit Fuzz',
      type: NODE_TYPES.bitcrusher,
      category: 'Destroy',
      params: { bits: 1, quantiser: 1, rateMode: 0, rate: 192000, note: 24, jitter: 0, antiAlias: 0, smooth: 0, dither: 0, drive: 12, clip: 1, bias: 0, mix: 100, output: -6 },
    },
    {
      id: 'bc-broken',
      name: 'Broken',
      type: NODE_TYPES.bitcrusher,
      category: 'Destroy',
      params: { bits: 5, quantiser: 0, rateMode: 0, rate: 6000, note: 24, jitter: 60, antiAlias: 0, smooth: 0, dither: 0, drive: 0, clip: 0, bias: 50, mix: 100, output: 0 },
    },
    {
      id: 'bc-tuned',
      name: 'Tuned',
      type: NODE_TYPES.bitcrusher,
      category: 'Voice',
      params: { bits: 6, quantiser: 0, rateMode: 1, rate: 11000, note: 24, jitter: 0, antiAlias: 0, smooth: 0, dither: 0, drive: 0, clip: 0, bias: 0, mix: 100, output: 0 },
    },
  ],

  [NODE_TYPES.utility]: [
    {
      id: 'util-stereo-widener',
      name: 'Stereo Widener (150%)',
      type: NODE_TYPES.utility,
      params: { gain: 0, pan: 0, width: 150, invertLeft: 0, invertRight: 0, mono: 0 },
    },
    {
      id: 'util-mono-sum',
      name: 'Mono Sum / Bass Mono',
      type: NODE_TYPES.utility,
      params: { gain: 0, pan: 0, width: 0, invertLeft: 0, invertRight: 0, mono: 1 },
    },
    {
      id: 'util-side-only',
      name: 'Side Only (Ambience)',
      type: NODE_TYPES.utility,
      params: { gain: 0, pan: 0, width: 200, invertLeft: 0, invertRight: 0, mono: 0 },
    },
    {
      id: 'util-phase-invert',
      name: 'Phase Invert Right',
      type: NODE_TYPES.utility,
      params: { gain: 0, pan: 0, width: 100, invertLeft: 0, invertRight: 1, mono: 0 },
    },
    {
      id: 'util-boost-3db',
      name: '+3 dB Clean Boost',
      type: NODE_TYPES.utility,
      params: { gain: 3.0, pan: 0, width: 100, invertLeft: 0, invertRight: 0, mono: 0 },
    },
  ],

  [NODE_TYPES.lfo]: [
    {
      id: 'lfo-1-4-sync',
      name: '1/4 Note Sync',
      type: NODE_TYPES.lfo,
      params: { sync: 1, cycle: 1, rateMs: 500, retrigger: 1, phase: 0, zero: 1 },
    },
    {
      id: 'lfo-1-8-wobble',
      name: '1/8 Note Wobble',
      type: NODE_TYPES.lfo,
      params: { sync: 1, cycle: 2, rateMs: 250, retrigger: 1, phase: 0, zero: 1 },
    },
    {
      id: 'lfo-slow-evolution',
      name: 'Slow 4-Bar Evolution',
      type: NODE_TYPES.lfo,
      params: { sync: 1, cycle: 7, rateMs: 8000, retrigger: 0, phase: 0, zero: 1 },
    },
    {
      id: 'lfo-fast-vibrato',
      name: 'Free Fast Vibrato (6 Hz)',
      type: NODE_TYPES.lfo,
      params: { sync: 0, rateMs: 166, cycle: 1, retrigger: 0, phase: 0, zero: 1 },
    },
    {
      id: 'lfo-unipolar-half',
      name: 'Unipolar 1/2 Note',
      type: NODE_TYPES.lfo,
      params: { sync: 1, cycle: 0, rateMs: 1000, retrigger: 1, phase: 0, zero: 0 },
    },
  ],

  // Random (docs/design/voice-instrument-roadmap.md, B1, B2): Analog drift is a slow smooth wander, meant for an
  // oscillator's fine tuning at a small depth (0.04 of its 200-cent range is +-8 cents). Cycles by their index in
  // lfoCycleChoices: 7 is 1/16, 13 is 1/4.
  [NODE_TYPES.random]: [
    {
      id: 'random-analog-drift',
      name: 'Analog drift',
      type: NODE_TYPES.random,
      params: { mode: 2, sync: 0, rateMs: 3000, steps: 0, smoothMs: 0, zero: 1 },
      description: 'A slow, smooth wander for pitch drift, different in every voice',
    },
    {
      id: 'random-sample-hold-16',
      name: 'Sample & Hold 1/16',
      type: NODE_TYPES.random,
      params: { mode: 1, sync: 1, cycle: 7, steps: 0, smoothMs: 0, zero: 1 },
    },
    {
      id: 'random-per-note',
      name: 'New Value per Note',
      type: NODE_TYPES.random,
      params: { mode: 0, steps: 0, smoothMs: 0, zero: 2 },
    },
    {
      id: 'random-smooth-wander',
      name: 'Smooth Wander 1/4',
      type: NODE_TYPES.random,
      params: { mode: 2, sync: 1, cycle: 13, steps: 0, smoothMs: 0, zero: 1 },
    },
  ],

  [NODE_TYPES.resonators]: [
    {
      id: 'resonators-strings',
      name: 'Sympathetic Strings',
      type: NODE_TYPES.resonators,
      params: { model: 0, partials: 32, pitch: 0, fine: 0, stretch: 0, decayMs: 6000, damping: 60, position: 12, tone: 0, width: 70, level: -12, mix: 30 },
    },
    {
      id: 'resonators-marimba',
      name: 'Wooden Bar',
      type: NODE_TYPES.resonators,
      params: { model: 1, partials: 8, pitch: 0, fine: 0, stretch: 0, decayMs: 450, damping: 85, position: 35, tone: -20, width: 20, level: 0, mix: 100 },
    },
    {
      id: 'resonators-glass',
      name: 'Glass',
      type: NODE_TYPES.resonators,
      params: { model: 1, partials: 12, pitch: 0, fine: 0, stretch: 0, decayMs: 3500, damping: 30, position: 4, tone: 15, width: 50, level: 0, mix: 100 },
    },
    {
      id: 'resonators-pipe',
      name: 'Blown Pipe',
      type: NODE_TYPES.resonators,
      params: { model: 2, partials: 16, pitch: 0, fine: 0, stretch: 0, decayMs: 900, damping: 40, position: 0, tone: -25, width: 15, level: 6, mix: 100 },
    },
    {
      id: 'resonators-bell',
      name: 'Church Bell',
      type: NODE_TYPES.resonators,
      params: { model: 3, partials: 44, pitch: 0, fine: 0, stretch: 0, decayMs: 9500, damping: 40, position: 4, tone: 5, width: 45, level: 0, mix: 100 },
    },
    {
      id: 'resonators-drum',
      name: 'Timpani',
      type: NODE_TYPES.resonators,
      params: { model: 4, partials: 20, pitch: -19, fine: 0, stretch: 0, decayMs: 1400, damping: 55, position: 14, tone: -15, width: 25, level: 0, mix: 100 },
    },
    {
      id: 'resonators-gong',
      name: 'Gong',
      type: NODE_TYPES.resonators,
      params: { model: 5, partials: 48, pitch: -24, fine: 0, stretch: 0, decayMs: 9000, damping: 30, position: 21, tone: 0, width: 70, level: 0, mix: 100 },
    },
    {
      id: 'resonators-pedal',
      name: 'Held Pedal',
      type: NODE_TYPES.resonators,
      params: { model: 6, partials: 60, pitch: -36, fine: 0, stretch: 0, decayMs: 5000, damping: 25, position: 20, tone: 0, width: 80, level: -9, mix: 35 },
    },
  ],

  // Without Level, Pitch and the seed, which belong to the note.
  [NODE_TYPES.partials]: [
    {
      id: 'partials-harmonics',
      name: 'Plain Harmonics',
      type: NODE_TYPES.partials,
      params: { partials: 32, tilt: -6, oddEven: 0, stretch: 0, comb: 0, combSpacing: 8, combShift: 0, riseMs: 0, fall: 0, levelDrift: 0, pitchDrift: 0, driftRate: 0.5, width: 30 },
    },
    {
      id: 'partials-hollow',
      name: 'Hollow',
      type: NODE_TYPES.partials,
      params: { partials: 32, tilt: -7, oddEven: -100, stretch: 0, comb: 0, combSpacing: 8, combShift: 0, riseMs: 0, fall: 0, levelDrift: 0, pitchDrift: 0, driftRate: 0.5, width: 30 },
    },
    {
      id: 'partials-swarm',
      name: 'Swarm',
      type: NODE_TYPES.partials,
      params: { partials: 48, tilt: -5, oddEven: 0, stretch: 0, comb: 0, combSpacing: 8, combShift: 0, riseMs: 0, fall: 0, levelDrift: 70, pitchDrift: 14, driftRate: 0.8, width: 90 },
    },
    {
      id: 'partials-glass',
      name: 'Glass',
      type: NODE_TYPES.partials,
      params: { partials: 14, tilt: -3, oddEven: -60, stretch: 7, comb: 0, combSpacing: 8, combShift: 0, riseMs: 0, fall: 8, levelDrift: 35, pitchDrift: 0, driftRate: 0.6, width: 80 },
    },
    {
      id: 'partials-comb',
      name: 'Combed',
      type: NODE_TYPES.partials,
      params: { partials: 64, tilt: -3, oddEven: 0, stretch: 0, comb: 100, combSpacing: 9, combShift: 0, riseMs: 0, fall: 0, levelDrift: 0, pitchDrift: 0, driftRate: 0.5, width: 50 },
    },
    {
      id: 'partials-wire',
      name: 'Struck Wire',
      type: NODE_TYPES.partials,
      params: { partials: 40, tilt: -3, oddEven: 0, stretch: 1.5, comb: 0, combSpacing: 8, combShift: 0, riseMs: 0, fall: 14, levelDrift: 0, pitchDrift: 0, driftRate: 0.5, width: 50 },
    },
    {
      id: 'partials-opening',
      name: 'Slow Opening',
      type: NODE_TYPES.partials,
      params: { partials: 64, tilt: -4, oddEven: 0, stretch: 0, comb: 0, combSpacing: 8, combShift: 0, riseMs: 5000, fall: 0, levelDrift: 40, pitchDrift: 0, driftRate: 0.7, width: 80 },
    },
  ],

  // Without Sound, Position, Pitch and Root, which belong to the recording and the note.
  [NODE_TYPES.grains]: [
    {
      id: 'grains-frozen',
      name: 'Frozen',
      type: NODE_TYPES.grains,
      params: { speed: 0, size: 260, density: 7, jitter: 60, spray: 140, pitchSpray: 0.12, pitchSteps: 0, reverse: 0, shape: 0, spread: 90, free: 0 },
    },
    {
      id: 'grains-stretch',
      name: 'Quarter Speed',
      type: NODE_TYPES.grains,
      params: { speed: 25, size: 100, density: 4, jitter: 20, spray: 8, pitchSpray: 0, pitchSteps: 0, reverse: 0, shape: 0, spread: 30, free: 0 },
    },
    {
      id: 'grains-cloud',
      name: 'Octave Cloud',
      type: NODE_TYPES.grains,
      params: { speed: 0, size: 130, density: 7, jitter: 100, spray: 260, pitchSpray: 12, pitchSteps: 3, reverse: 0, shape: 0, spread: 100, free: 0 },
    },
    {
      id: 'grains-shatter',
      name: 'Shatter',
      type: NODE_TYPES.grains,
      params: { speed: 0, size: 70, density: 1.6, jitter: 100, spray: 3500, pitchSpray: 12, pitchSteps: 2, reverse: 25, shape: 2, spread: 100, free: 0 },
    },
    {
      id: 'grains-stutter',
      name: 'Stutter',
      type: NODE_TYPES.grains,
      params: { speed: 0, size: 60, density: 1, jitter: 0, spray: 0, pitchSpray: 0, pitchSteps: 0, reverse: 0, shape: 1, spread: 0, free: 0 },
    },
    {
      id: 'grains-backwards',
      name: 'Backwards',
      type: NODE_TYPES.grains,
      params: { speed: -60, size: 300, density: 4, jitter: 40, spray: 60, pitchSpray: 0, pitchSteps: 0, reverse: 100, shape: 3, spread: 70, free: 0 },
    },
  ],

  // Without Breath and Pitch, which an envelope and the note usually hold.
  [NODE_TYPES.pipe]: [
    {
      id: 'pipe-flute',
      name: 'Metal Flute',
      type: NODE_TYPES.pipe,
      params: { end: 0, overblow: 0, aim: 30, tone: 42, air: 28 },
    },
    {
      id: 'pipe-recorder',
      name: 'Recorder',
      type: NODE_TYPES.pipe,
      params: { end: 0, overblow: 20, aim: 35, tone: 40, air: 19 },
    },
    {
      id: 'pipe-bamboo',
      name: 'Bamboo Flute',
      type: NODE_TYPES.pipe,
      params: { end: 0, overblow: 0, aim: 85, tone: 72, air: 49 },
    },
    {
      id: 'pipe-pan',
      name: 'Pan Flute',
      type: NODE_TYPES.pipe,
      params: { end: 1, overblow: 0, aim: 30, tone: 46, air: 72 },
    },
    {
      id: 'pipe-bottle',
      name: 'Bottle',
      type: NODE_TYPES.pipe,
      params: { end: 1, overblow: 0, aim: 10, tone: 5, air: 70 },
    },
    {
      id: 'pipe-organ',
      name: 'Organ Flue',
      type: NODE_TYPES.pipe,
      params: { end: 0, overblow: 0, aim: 70, tone: 85, air: 16 },
    },
    {
      id: 'pipe-stopped',
      name: 'Stopped Organ',
      type: NODE_TYPES.pipe,
      params: { end: 1, overblow: 0, aim: 20, tone: 55, air: 16 },
    },
    {
      id: 'pipe-whistle',
      name: 'Tin Whistle',
      type: NODE_TYPES.pipe,
      params: { end: 0, overblow: 65, aim: 40, tone: 50, air: 33 },
    },
  ],

  // Without Breath and Pitch, as Pipe's.
  [NODE_TYPES.reed]: [
    {
      id: 'reed-clarinet',
      name: 'Clarinet',
      type: NODE_TYPES.reed,
      params: { bore: 0, bite: 50, tone: 50, twang: 50, air: 30 },
    },
    {
      id: 'reed-clarinet-dark',
      name: 'Dark Clarinet',
      type: NODE_TYPES.reed,
      params: { bore: 0, bite: 75, tone: 38, twang: 0, air: 25 },
    },
    {
      id: 'reed-alto',
      name: 'Alto Saxophone',
      type: NODE_TYPES.reed,
      params: { bore: 1, bite: 50, tone: 50, twang: 50, air: 30 },
    },
    {
      id: 'reed-smoky',
      name: 'Smoky Saxophone',
      type: NODE_TYPES.reed,
      params: { bore: 1, bite: 35, tone: 36, twang: 25, air: 62 },
    },
    {
      id: 'reed-bright',
      name: 'Bright Saxophone',
      type: NODE_TYPES.reed,
      params: { bore: 1, bite: 20, tone: 66, twang: 85, air: 35 },
    },
  ],

  // Without Breath and Pitch, as Pipe's.
  [NODE_TYPES.lips]: [
    {
      id: 'lips-trumpet',
      name: 'Trumpet',
      type: NODE_TYPES.lips,
      params: { horn: 0, press: 50, tone: 50, blare: 50, air: 30 },
    },
    {
      id: 'lips-flugelhorn',
      name: 'Flugelhorn',
      type: NODE_TYPES.lips,
      params: { horn: 0, press: 35, tone: 28, blare: 0, air: 40 },
    },
    {
      id: 'lips-lead-trumpet',
      name: 'Lead Trumpet',
      type: NODE_TYPES.lips,
      params: { horn: 0, press: 62, tone: 62, blare: 80, air: 25 },
    },
    {
      id: 'lips-trombone',
      name: 'Trombone',
      type: NODE_TYPES.lips,
      params: { horn: 1, press: 50, tone: 50, blare: 50, air: 30 },
    },
    {
      id: 'lips-soft-trombone',
      name: 'Soft Trombone',
      type: NODE_TYPES.lips,
      params: { horn: 1, press: 40, tone: 36, blare: 15, air: 38 },
    },
    {
      id: 'lips-blaring',
      name: 'Blaring Trombone',
      type: NODE_TYPES.lips,
      params: { horn: 1, press: 55, tone: 64, blare: 90, air: 28 },
    },
  ],

  [NODE_TYPES.string]: [
    {
      id: 'string-steel',
      name: 'Steel Guitar',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 7000, damping: 29, stiffness: 34, position: 13, strings: 1, detune: 1, coupling: 0 },
    },
    {
      id: 'string-nylon',
      name: 'Nylon Guitar',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 3000, damping: 44, stiffness: 8, position: 20, strings: 1, detune: 1, coupling: 0 },
    },
    {
      id: 'string-harp',
      name: 'Harp',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 9000, damping: 36, stiffness: 16, position: 42, strings: 1, detune: 1, coupling: 0 },
    },
    {
      id: 'string-bass',
      name: 'Bass Guitar',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 6000, damping: 42, stiffness: 38, position: 20, strings: 1, detune: 1, coupling: 0 },
    },
    {
      id: 'string-piano',
      name: 'Piano Wire',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 12000, damping: 30, stiffness: 50, position: 12, strings: 3, detune: 0.8, coupling: 35 },
    },
    {
      id: 'string-honky',
      name: 'Honky-tonk',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 8000, damping: 24, stiffness: 55, position: 12, strings: 3, detune: 9, coupling: 15 },
    },
    {
      id: 'string-mute',
      name: 'Palm Mute',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 350, damping: 62, stiffness: 25, position: 8, strings: 1, detune: 1, coupling: 0 },
    },
    {
      id: 'string-rod',
      name: 'Bent Rod',
      type: NODE_TYPES.string,
      params: { pitch: 0, fine: 0, decayMs: 5000, damping: 20, stiffness: 100, position: 9, strings: 1, detune: 1, coupling: 0 },
    },
  ],

  [NODE_TYPES.stages]: [
    {
      id: 'stages-fm-brass',
      name: 'FM Brass Swell',
      type: NODE_TYPES.stages,
      params: { level1: 100, level2: 88, level3: 94, level4: 0, time1Ms: 60, time2Ms: 180, time3Ms: 700, time4Ms: 120, speed: 0, curve: 1, constantRate: 0, loop: 0 },
    },
    {
      id: 'stages-fm-key',
      name: 'FM Key, Knock then Ring',
      type: NODE_TYPES.stages,
      params: { level1: 100, level2: 80, level3: 0, level4: 0, time1Ms: 1, time2Ms: 120, time3Ms: 6000, time4Ms: 250, speed: 0, curve: 1, constantRate: 0, loop: 0 },
    },
    {
      id: 'stages-double-pluck',
      name: 'Knock, Dip, Bloom',
      type: NODE_TYPES.stages,
      params: { level1: 100, level2: 25, level3: 60, level4: 0, time1Ms: 2, time2Ms: 90, time3Ms: 900, time4Ms: 400, speed: 0, curve: 0, constantRate: 0, loop: 0 },
    },
    {
      id: 'stages-pulse',
      name: 'Pulsing While Held',
      type: NODE_TYPES.stages,
      params: { level1: 100, level2: 40, level3: 20, level4: 0, time1Ms: 20, time2Ms: 120, time3Ms: 120, time4Ms: 300, speed: 0, curve: 0, constantRate: 0, loop: 1 },
    },
  ],

  [NODE_TYPES.steps]: [
    stepsPreset('steps-wave-rhythm', 'Wave Sequence', [[0], [70], [30], [100], [15], [85], [45], [60]], { cycle: STEP_SIXTEENTH }),
    stepsPreset('steps-wave-walk', 'Waves, Crossfading', [[0, 1, 100], [35, 1, 100], [80, 1, 100], [55, 1, 100]], { cycle: STEP_QUARTER }),
    stepsPreset('steps-major', 'Major Arpeggio, on Pitch at an Octave', [[0], [semitones(4)], [semitones(7)], [100]], { cycle: STEP_SIXTEENTH }),
    stepsPreset('steps-minor', 'Minor Arpeggio, on Pitch at an Octave', [[0], [semitones(3)], [semitones(7)], [100], [semitones(7)], [semitones(3)]], { cycle: STEP_SIXTEENTH }),
    stepsPreset('steps-tresillo', 'Three, Three, Two', [[100, 1], [0, 2], [100, 1], [0, 2], [100, 1], [0, 1]], { cycle: STEP_SIXTEENTH }),
    stepsPreset('steps-chip', 'Chip Chord, Fast', [[0], [semitones(4)], [semitones(7)]], { sync: 0, rateMs: 20 }),
    stepsPreset('steps-knock', 'Three Steps Down, Once', [[100], [40, 1, 30], [0, 2, 60]], { sync: 0, rateMs: 45, mode: 1 }),
  ],

  [NODE_TYPES.adsr]: [
    {
      id: 'adsr-pluck',
      name: 'Pluck / Staccato',
      type: NODE_TYPES.adsr,
      params: { attackMs: 2, decayMs: 180, sustain: 0, releaseMs: 120, attackHandleTime: 50, attackHandleLevel: 50, decayHandleTime: 35, decayHandleLevel: 65, releaseHandleTime: 50, releaseHandleLevel: 50 },
    },
    {
      id: 'adsr-ambient-pad',
      name: 'Slow Ambient Pad',
      type: NODE_TYPES.adsr,
      params: { attackMs: 1200, decayMs: 800, sustain: 85, releaseMs: 1800, attackHandleTime: 65, attackHandleLevel: 35, decayHandleTime: 50, decayHandleLevel: 50, releaseHandleTime: 70, releaseHandleLevel: 30 },
    },
    {
      id: 'adsr-punchy-bass',
      name: 'Punchy Bass',
      type: NODE_TYPES.adsr,
      params: { attackMs: 1, decayMs: 350, sustain: 40, releaseMs: 200, attackHandleTime: 50, attackHandleLevel: 50, decayHandleTime: 40, decayHandleLevel: 60, releaseHandleTime: 50, releaseHandleLevel: 50 },
    },
    {
      id: 'adsr-gate-organ',
      name: 'Gate Organ',
      type: NODE_TYPES.adsr,
      params: { attackMs: 1, decayMs: 50, sustain: 100, releaseMs: 10, attackHandleTime: 50, attackHandleLevel: 50, decayHandleTime: 50, decayHandleLevel: 50, releaseHandleTime: 50, releaseHandleLevel: 50 },
    },
  ],
};

// The user's presets, kept here and saved in the app's settings (the web view's storage belongs to one profile).
let saved: string | null = null;
let loading: Promise<void> | null = null;

function savePresets(value: string) {
  saved = value;
  if (typeof window !== 'undefined' && bridge.isConnected()) bridge.call('settings.set', { key: STORAGE_KEY, value }).catch(() => {});
}

/** Loads the saved presets once and tells the selectors. Presets from before they moved to the settings come along. */
export function loadUserPresets(): Promise<void> {
  loading ??= bridge
    .call('settings.get', { key: STORAGE_KEY })
    .then((value) => {
      const older = window.localStorage.getItem(STORAGE_KEY);
      if (value === null && older !== null) savePresets(older);
      else saved = value;
      window.dispatchEvent(new CustomEvent('dawg_presets_changed'));
    })
    .catch(() => {});
  return loading;
}

export function clearUserPresetsForTesting(): void {
  saved = null;
  loading = null;
}

/** Checks whether presets are supported for a node type. */
export function hasPresetsFor(type: string): boolean {
  return type in FACTORY_PRESETS;
}

/** Reads the user's presets. */
export function getUserPresets(type?: string): NodePreset[] {
  try {
    const raw = saved;
    if (!raw) return [];
    const parsed = JSON.parse(raw) as NodePreset[];
    if (!Array.isArray(parsed)) return [];
    return type ? parsed.filter((p) => p.type === type) : parsed;
  } catch {
    return [];
  }
}

/** Saves a new custom preset created from the current node's settings. */
export function saveUserPreset(
  type: string,
  name: string,
  params: Record<string, number>,
  shape?: CurvePoint[],
  drumPads?: DrumPad[],
  padVoices?: TrackGraph,
): NodePreset {
  const trimmed = name.trim();
  if (!trimmed) throw new Error('Preset name cannot be empty');

  const newPreset: NodePreset = {
    id: `user-${Date.now()}-${Math.random().toString(36).slice(2, 7)}`,
    name: trimmed,
    type,
    params: { ...params },
    ...(shape === undefined ? {} : { shape: shape.map((point) => [...point] as CurvePoint) }),
    ...(drumPads === undefined ? {} : { drumPads: drumPads.map((pad) => ({ ...pad })) }),
    ...(padVoices === undefined ? {} : { padVoices }),
    isUser: true,
  };

  const existing = getUserPresets();
  const updated = [newPreset, ...existing];
  savePresets(JSON.stringify(updated));

  try {
    if (typeof window !== 'undefined') {
      window.dispatchEvent(new CustomEvent('dawg_presets_changed', { detail: { type } }));
    }
  } catch {
    // ignore
  }

  return newPreset;
}

/** Deletes a custom user preset by id. */
export function deleteUserPreset(type: string, id: string): boolean {
  const existing = getUserPresets();
  const filtered = existing.filter((p) => p.id !== id);
  if (filtered.length === existing.length) return false;

  savePresets(JSON.stringify(filtered));

  try {
    if (typeof window !== 'undefined') {
      window.dispatchEvent(new CustomEvent('dawg_presets_changed', { detail: { type } }));
    }
  } catch {
    // ignore
  }

  return true;
}

/** Gets all presets for a node type: custom user presets first, then factory presets. */
export function getPresetsForNode(type: string): { user: NodePreset[]; factory: NodePreset[] } {
  const user = getUserPresets(type);
  const factory = FACTORY_PRESETS[type] ?? [];
  return { user, factory };
}

/** Whether a node type's drawn curve is its modulationShape, which its presets carry: an LFO's cycle, a Waveshaper's
    curve, an Oscillator's drawn cycle and a Curve utility's remapping. */
export const hasShape = (type: string) =>
  type === NODE_TYPES.lfo || type === NODE_TYPES.waveshaper || type === NODE_TYPES.oscillator || type === NODE_TYPES.modCurve;

/** Applies a preset to a graph node by batch-dispatching setNodeParam commands. */
export function applyPreset(track: Track, node: GraphNode, preset: NodePreset) {
  // A Drum Synth kit is the whole node: what it doesn't set goes back to its default, and its pads come along (DR13).
  const commands: Command[] =
    node.type === NODE_TYPES.drumSynth
      ? kitCommands({ trackId: track.id, nodeId: node.id }, node, useDawg.getState().nodeTypes[node.type]?.params ?? [], preset)
      : Object.entries(preset.params).map(([param, value]) => ({
          command: 'setNodeParam',
          args: { trackId: track.id, nodeId: node.id, param, value },
        }));

  // A saved LFO preset carries its shape, and a Waveshaper preset its drawn curve; loading it replaces the node's
  // current one in the same undo step.
  if (Array.isArray(preset.shape) && hasShape(node.type)) {
    commands.push({
      command: 'setModulationShape',
      args: {
        trackId: track.id,
        nodeId: node.id,
        points: preset.shape.map((point) => [...point] as CurvePoint),
      },
    });
  }

  if (commands.length === 0) return;

  dispatch({
    command: 'batch',
    args: {
      label: `Preset: ${preset.name}`,
      commands,
    },
  });
}

/** Checks if the node's current parameters exactly or closely match a preset. */
export function detectMatchingPreset(
  type: string,
  nodeParams: Record<string, number>,
  info?: NodeTypeInfo,
): { preset: NodePreset; isExact: boolean } | null {
  const { user, factory } = getPresetsForNode(type);
  const all = [...user, ...factory];

  for (const preset of all) {
    const entries = Object.entries(preset.params);
    if (entries.length === 0) continue;

    let isExact = true;
    for (const [key, target] of entries) {
      const current = nodeParams[key] ?? info?.params.find((p) => p.id === key)?.default ?? 0;
      if (Math.abs(current - target) > 0.05) {
        isExact = false;
        break;
      }
    }

    if (isExact) {
      return { preset, isExact: true };
    }
  }

  return null;
}
