import { frequencyToPosition } from '../graph/splits';

// Where things are in OTT's picture (docs/design/modern-bass.md, section 3): three bands side by side, as wide as they are on a
// log frequency axis. Positions and heights are shares of the picture, 0 to 1, from the left and from the top.

export const OTT_BANDS = [
  { id: 'low', change: 'lowChange', name: 'Low' },
  { id: 'mid', change: 'midChange', name: 'Mid' },
  { id: 'high', change: 'highChange', name: 'High' },
] as const;

/** The most the picture shows, in dB up or down from its middle. */
export const OTT_RANGE = 36;

/** The bands' edges: the left side, the crossovers and the right side. */
export const bandEdges = (lowHz: number, highHz: number) => [0, frequencyToPosition(lowHz), frequencyToPosition(highHz), 1];

/** How far down the picture a gain in dB is. */
export const gainToTop = (db: number) => 0.5 - Math.min(1, Math.max(-1, db / OTT_RANGE)) / 2;

/** The bar for a change in dB: up from the middle for what is turned up, down for what is turned down. */
export function changeBar(db: number): { top: number; height: number } {
  const at = gainToTop(db);
  return { top: Math.min(0.5, at), height: Math.abs(at - 0.5) };
}

/** What the engine turns the input up by before it measures the bands (engine/src/Ott.cpp, intoBandsDb). */
const INTO_BANDS_DB = 5.2;

/** The level going in, after Input: the three bands' levels together. */
export function inputLevel(meters: Record<string, number> | null | undefined): number {
  if (!meters) return -120;
  const power = OTT_BANDS.reduce((sum, { id }) => sum + 10 ** ((meters[id] ?? -120) / 10), 0);
  return 10 * Math.log10(power) - INTO_BANDS_DB;
}

const METER_FLOOR = -60;

/** How full a level meter from -60 to 0 dB is. */
export const meterFill = (db: number) => Math.min(1, Math.max(0, 1 - db / METER_FLOOR));

// The Time picture: what happens to a loud note, 150 ms long, and to the 550 ms after it, by the middle band's times.
const ATTACK_MS = 22.4;
const RELEASE_MS = 282;
const BEFORE_MS = 50;
const LOUD_MS = 150;
const SHOWN_MS = 750;

/** How far down the gain is (0 to 1) at a moment of the Time picture, for Time in percent. */
export function dipAt(ms: number, time: number): number {
  const loud = ms - BEFORE_MS;
  if (loud <= 0) return 0;
  const dip = (t: number) => 1 - Math.exp((-t * 100) / (ATTACK_MS * time));
  return loud <= LOUD_MS ? dip(loud) : dip(LOUD_MS) * Math.exp((-(loud - LOUD_MS) * 100) / (RELEASE_MS * time));
}

/** The Time picture's line, in a box of 100 by 100. */
export function dipPath(time: number): string {
  const points = Array.from({ length: 76 }, (_, i) => {
    const ms = (i / 75) * SHOWN_MS;
    return `${((i / 75) * 100).toFixed(1)} ${(14 + 72 * dipAt(ms, time)).toFixed(1)}`;
  });
  return `M ${points.join(' L ')}`;
}
