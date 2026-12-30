import { frequencyToPosition } from '../graph/splits';

// Where things are in OTT's picture (docs/design/modern-bass.md, section 3): three bands side by side, as wide as they are on a
// log frequency axis. Positions and heights are shares of the picture, 0 to 1, from the left and from the top.

export const OTT_BANDS = [
  { id: 'low', change: 'lowChange', name: 'Low' },
  { id: 'mid', change: 'midChange', name: 'Mid' },
  { id: 'high', change: 'highChange', name: 'High' },
] as const;

/** The crossovers' parameters, lowest first. */
export const OTT_CROSSOVERS = ['lowCross', 'highCross'] as const;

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

/** What a press at `x` takes hold of, `reach` to each side of a crossover: a crossover, or the band there. */
export function ottHit(x: number, edges: number[], reach: number): { crossover: number } | { band: number } {
  const distances = [Math.abs(x - edges[1]), Math.abs(x - edges[2])];
  const nearest = distances[0] <= distances[1] ? 0 : 1;
  if (distances[nearest] <= reach) return { crossover: nearest };
  return { band: x < edges[1] ? 0 : x < edges[2] ? 1 : 2 };
}
