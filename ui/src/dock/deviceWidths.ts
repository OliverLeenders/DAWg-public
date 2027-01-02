import { NODE_TYPES, type GraphNode } from '../bridge/protocol';

// How wide a device's card is in the device strip, by node type (docs/design/device-strip.md, D5 and section 4). The minimum
// is a floor, where its panel can still be used; the card also never gets narrower than its panel needs at the dock's
// current height, measured live (panelMinWidth.ts). The default is where it reads well.

export interface DeviceWidth {
  initial: number;
  min: number;
}

const WIDTHS: Record<string, DeviceWidth> = {
  [NODE_TYPES.eq]: { initial: 420, min: 240 },
  [NODE_TYPES.filter]: { initial: 400, min: 330 },
  [NODE_TYPES.compressor]: { initial: 460, min: 440 },
  [NODE_TYPES.gate]: { initial: 520, min: 450 },
  [NODE_TYPES.expander]: { initial: 520, min: 450 },
  [NODE_TYPES.saturator]: { initial: 300, min: 230 },
  [NODE_TYPES.clipper]: { initial: 340, min: 260 },
  [NODE_TYPES.waveshaper]: { initial: 390, min: 320 },
  [NODE_TYPES.bitcrusher]: { initial: 600, min: 480 },
  [NODE_TYPES.delay]: { initial: 590, min: 460 },
  [NODE_TYPES.limiter]: { initial: 260, min: 200 },
  [NODE_TYPES.utility]: { initial: 310, min: 240 },
  [NODE_TYPES.spectrogram]: { initial: 880, min: 560 },
  [NODE_TYPES.oscilloscope]: { initial: 880, min: 560 },
  [NODE_TYPES.feedback]: { initial: 340, min: 320 },
  [NODE_TYPES.adsr]: { initial: 320, min: 200 },
  [NODE_TYPES.stages]: { initial: 820, min: 780 },
  [NODE_TYPES.steps]: { initial: 620, min: 540 },
  [NODE_TYPES.lfo]: { initial: 420, min: 320 },
  [NODE_TYPES.loopReverb]: { initial: 640, min: 560 },
  [NODE_TYPES.convolutionReverb]: { initial: 610, min: 470 },
  [NODE_TYPES.chorus]: { initial: 420, min: 380 },
  [NODE_TYPES.flanger]: { initial: 580, min: 480 },
  [NODE_TYPES.phaser]: { initial: 580, min: 480 },
  [NODE_TYPES.rotary]: { initial: 440, min: 390 },
  [NODE_TYPES.ott]: { initial: 600, min: 400 },
  [NODE_TYPES.frequencyShifter]: { initial: 400, min: 300 },
  [NODE_TYPES.pitchShifter]: { initial: 460, min: 370 },
  [NODE_TYPES.lowPassGate]: { initial: 440, min: 350 },
  [NODE_TYPES.stepSequencer]: { initial: 920, min: 700 },
  [NODE_TYPES.arpeggiator]: { initial: 720, min: 560 },
  [NODE_TYPES.oscillator]: { initial: 560, min: 420 },
  [NODE_TYPES.grains]: { initial: 830, min: 670 },
  [NODE_TYPES.partials]: { initial: 860, min: 700 },
  [NODE_TYPES.noise]: { initial: 340, min: 300 },
  [NODE_TYPES.ringMod]: { initial: 160, min: 140 },
  [NODE_TYPES.comb]: { initial: 380, min: 280 },
  [NODE_TYPES.resonators]: { initial: 640, min: 560 },
  [NODE_TYPES.string]: { initial: 570, min: 500 },
  [NODE_TYPES.pipe]: { initial: 500, min: 420 },
  [NODE_TYPES.reed]: { initial: 500, min: 420 },
  [NODE_TYPES.lips]: { initial: 500, min: 420 },
  [NODE_TYPES.formant]: { initial: 320, min: 240 },
  [NODE_TYPES.sampler]: { initial: 880, min: 784 },
  [NODE_TYPES.sampleVoice]: { initial: 880, min: 824 },
  [NODE_TYPES.drumSynth]: { initial: 860, min: 700 },
  [NODE_TYPES.component]: { initial: 320, min: 200 },
  [NODE_TYPES.voiceInstrument]: { initial: 640, min: 570 },
  [NODE_TYPES.controller]: { initial: 260, min: 200 },
  [NODE_TYPES.random]: { initial: 420, min: 240 },
  [NODE_TYPES.math]: { initial: 300, min: 220 },
  [NODE_TYPES.modCurve]: { initial: 300, min: 220 },
  [NODE_TYPES.quantise]: { initial: 300, min: 220 },
  [NODE_TYPES.slew]: { initial: 220, min: 200 },
  [NODE_TYPES.voiceInfo]: { initial: 300, min: 220 },
  [NODE_TYPES.envelopeFollower]: { initial: 280, min: 220 },
  [NODE_TYPES.bandSplit]: { initial: 320, min: 230 },
  [NODE_TYPES.stereoSplit]: { initial: 160, min: 150 },
  [NODE_TYPES.stereoMerge]: { initial: 160, min: 150 },
};

/** The dock's modulation column (docs/design/macros-and-modulation-column.md, MC12): four macro knobs to a row, and the
    LFO's and ADSR's panels laid out for this width rather than the strip's (their minimums above are the strip's). */
export const MOD_COLUMN_WIDTH = 248;

/** A plugin's card, and any other that only names a device and opens it. */
const NAMED: DeviceWidth = { initial: 150, min: 150 };

const KNOB_WIDTH = 74;
const KNOB_ROWS = 2;
const PADDING = 24;

/** A panel of plain knobs, as many columns as its two rows need. */
function knobsWidth(params: number): DeviceWidth {
  const columns = Math.max(1, Math.ceil(params / KNOB_ROWS));
  const width = PADDING + columns * KNOB_WIDTH;
  return { initial: width, min: width };
}

/** What a component's header needs: its name field and the Open and Save buttons. */
const COMPONENT_HEAD = 340;

/**
 * The key a card's width is remembered under. Built-in devices share one width per type; a component, a Faust script
 * and a plugin each have their own, since one of them says nothing about another's size (a three-knob Resonator
 * shouldn't open as wide as a big component widened earlier).
 */
export function widthKey(node: GraphNode): string {
  if (node.plugin) return `plugin:${node.plugin.identifier}`;
  if (node.type === NODE_TYPES.component) return `${node.type}:${node.component?.name ?? ''}`;
  if (node.type === NODE_TYPES.faust) return `${node.type}:${node.code?.match(/declare\s+name\s+"([^"]+)"/)?.[1] ?? ''}`;
  return node.type;
}

/** A device's widths. `params` is how many knobs it shows, for a panel that's only knobs (or a component's pinned
    controls). */
export function deviceWidth(type: string, params: number): DeviceWidth {
  if (type === NODE_TYPES.pluginInstrument || type === NODE_TYPES.pluginEffect) return NAMED;
  if (type === NODE_TYPES.component) {
    const knobs = knobsWidth(params);
    return { initial: Math.max(COMPONENT_HEAD, knobs.initial), min: 200 };
  }
  return WIDTHS[type] ?? knobsWidth(params);
}

/** A remembered width, kept to what the device can use. */
export function clampDeviceWidth(width: number, device: DeviceWidth): number {
  return Math.max(device.min, Math.round(width));
}
