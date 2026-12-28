import type { ResponseCurve } from '../bridge/protocol';
import { freqToX } from './panelDraw';

/** The quietest level the picture shows, in dB below its loudest partial. */
const FLOOR_DB = 48;

/** One partial in the picture: where it lies across, how tall it is when struck and what is left a second later, all
    0 to 100. */
export interface PartialStem {
  x: number;
  struck: number;
  later: number;
}

/** The partials the engine gives (nodes.response) as lines, without those too quiet to show or beyond the picture. */
export function partialStems({ x, y, decays = [] }: ResponseCurve): PartialStem[] {
  const loudest = Math.max(...y);
  const height = (db: number) => Math.max(0, Math.min(100, ((db - loudest + FLOOR_DB) / FLOOR_DB) * 95));
  return x
    .map((frequency, i) => ({ x: freqToX(frequency, 100), struck: height(y[i]), later: height(y[i] - 60 / Math.max(0.001, decays[i] ?? 1)) }))
    .filter((stem) => stem.struck > 0 && stem.x >= 0 && stem.x <= 100);
}
