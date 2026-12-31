// The Low-pass Gate's picture (docs/design/sound-nodes.md, ND14): how loud a low, a middle and a high tone are after a strike.
// Worked out as the engine's gate is (engine/src/LowPassGate.cpp): the light, the resistance it gives, and the circuit's answer.

/** The seconds across the picture, and the level at its foot. */
export const GATE_SECONDS = 3;
export const GATE_FLOOR_DB = -60;

/** The tones in the picture, in Hz. */
export const GATE_TONES = [100, 1000, 5000];

export const GATE_LOW_PASS = 1;
const GATE_ONLY = 2;

const RISE_SECONDS = 0.002;
const FLASH_SECONDS = 0.01;
const SLOWEST_SHARE = 0.08;
const CONSTANTS_PER_DECAY = 13.56;
const LEAST_RESISTANCE = 1136.212;
const MOST_RESONANCE = 0.97;

export type GateParams = { mode: number; strike: number; open: number; decay: number; colour: number; resonance: number };

const share = (percent: number) => Math.min(1, Math.max(0, percent / 100));
const lightFor = (percent: number) => Math.pow(share(percent), 4);
/** What Strike or Open, as a share of 1, would give such a light. */
export const lampFor = (light: number) => Math.pow(Math.min(1, Math.max(0, light)), 1 / 4);
const resistanceFor = (light: number) => 3.464 / Math.pow(Math.max(light, 1e-9) * 0.04, 1.4) + LEAST_RESISTANCE;

/** The level (dB) of a tone through the gate in a light: 0 dB is the gate fully open. */
export function gateLevel(params: GateParams, light: number, hz: number) {
  const mode = Math.round(params.mode);
  const load = mode === GATE_ONLY ? 5e3 : 5e6;
  const size = Math.pow(2, (-2 * params.colour) / 100);
  const c1 = 1e-9 * size;
  const c2 = 0.22e-9 * size;
  const c3 = mode === GATE_LOW_PASS ? 4.7e-9 * size : 0;
  const r = resistanceFor(light);
  const whistles = c3 > 0 ? (2 * c1 + (c2 + c3) * (1 + Math.min(r / load, 4))) / c3 : 0;
  const back = MOST_RESONANCE * share(params.resonance) * whistles;
  const w = 2 * Math.PI * hz;
  const re = 1 + (2 * r) / load - w * w * r * r * c1 * (c2 + c3);
  const im = w * r * (2 * c1 + c2 - c3 * (back - 1) + ((c2 + c3) * r) / load);
  return 20 * Math.log10((1 + (2 * LEAST_RESISTANCE) / load) / Math.hypot(re, im));
}

/** The light at `points` even steps across the picture, after a strike at its left edge. */
export function gateLight(params: GateParams, points: number) {
  const step = 0.0005;
  const lamp = lightFor(params.open);
  const flash = Math.max(lamp, lightFor(params.strike));
  const decay = Math.max(20, params.decay) / 1000;
  const every = GATE_SECONDS / (points - 1);
  const result: number[] = [];
  let light = lamp;
  for (let i = 0; result.length < points; i++) {
    const at = i * step;
    if (at >= result.length * every - step / 2) result.push(light);
    const target = at < FLASH_SECONDS ? flash : lamp;
    const rate = target >= light ? 1 / RISE_SECONDS : ((SLOWEST_SHARE + (1 - SLOWEST_SHARE) * Math.sqrt(light)) * CONSTANTS_PER_DECAY) / decay;
    light += (target - light) * (1 - Math.exp(-rate * step));
  }
  return result;
}

/** The picture's curves, one for each of GATE_TONES: levels (dB) at even steps across it. */
export function gateCurves(params: GateParams, points = 160) {
  const light = gateLight(params, points);
  return GATE_TONES.map((hz) => light.map((l) => gateLevel(params, l, hz)));
}
