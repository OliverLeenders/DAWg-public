import type { Travel } from './Grip';

// What the Feedback panel (FeedbackPanel.tsx) draws and drags over. The trips round the loop and its resonances are the engine's
// (feedbackResponse() in engine/src/EffectNodes.cpp); here they are only placed in the picture, above its axis as they went in and below it
// upside down.

/** The axis with the times or the frequencies, through the picture's middle, in pixels. */
export const BAND = 16;
/** Room for a point at the picture's top and foot, in pixels. */
const EDGE = 9;

/** How many dB louder than what goes in a resonance is at the picture's top, and how much of the height is left for more than 100 %. */
export const PEAK_RANGE = 60;
const OVER = 0.16;
const MOST_ABOVE = 150;

/** The heights of the picture's parts, in pixels: the axis' middle, and how far up and down from its edges things go. */
export function layout(height: number) {
  const middle = Math.round(height / 2);
  return { middle, top: middle - BAND / 2, foot: middle + BAND / 2, reach: Math.max(1, middle - BAND / 2 - EDGE) };
}
export type Layout = ReturnType<typeof layout>;

const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));

/** Where something is down the picture that is `share` of the way up, or down for one that is upside down. */
export const yOf = ({ top, foot, reach }: Layout, share: number, upsideDown: boolean) => (upsideDown ? foot + share * reach : top - share * reach);

/** How far up a trip is that leaves `level` of a sound: all the way for all of it, and half of it where the loop may grow, as the limit
    lets twice that through. */
export const tripShare = (level: number, above: boolean) => clamp(Math.abs(level) / (above ? 2 : 1), 0, 1);

/** How far up 100 % is for the resonances. */
export const fullShare = (above: boolean) => (above ? 1 - OVER : 1);

/** How far up a resonance is that is so many dB louder than what goes in. */
export const peakShare = (db: number, above: boolean) => clamp(db / PEAK_RANGE, 0, 1) * fullShare(above);

/** How far up the Amount's point is, in percent of either sign: as a trip, or as the resonances that so much leaves of every frequency. */
export function amountShare(amount: number, resonant: boolean, above: boolean): number {
  const size = Math.abs(amount);
  if (!resonant) return tripShare(size / 100, above);
  if (size > 100) return fullShare(above) + (OVER * (Math.min(size, MOST_ABOVE) - 100)) / (MOST_ABOVE - 100);
  return peakShare(-20 * Math.log10(Math.max(1e-9, 1 - size / 100)), above);
}

/** The amount, without its sign, whose point is that far up. */
export function amountAt(share: number, resonant: boolean, above: boolean): number {
  if (!resonant) return 100 * share * (above ? 2 : 1);
  const full = fullShare(above);
  if (share > full) return 100 + ((share - full) / OVER) * (MOST_ABOVE - 100);
  return share >= full ? 100 : 100 * (1 - 10 ** ((-share * PEAK_RANGE) / full / 20));
}

/** Near 100 % a little more is a far longer ring, so there it goes in finer steps. */
export function snapAmount(amount: number, fine: boolean): number {
  const size = Math.abs(amount);
  const steps = size >= 99 && size < 100 ? 100 : (size >= 90 && size < 100) || fine ? 10 : 1;
  return Math.round(amount * steps) / steps;
}

/** The Amount's travel: from its lowest at the picture's foot over the axis, which is all 0 %, to its highest at the top. */
export function amountTravel(places: Layout, resonant: boolean, above: boolean): Travel {
  const half = places.reach + BAND / 2;
  return {
    axis: 'y',
    pixels: () => 2 * half,
    toShare: (amount) => {
      const way = BAND / 2 + amountShare(amount, resonant, above) * places.reach;
      return (half + (amount < 0 ? -way : way)) / (2 * half);
    },
    fromShare: (share) => {
      const way = share * 2 * half - half;
      const size = amountAt(clamp((Math.abs(way) - BAND / 2) / places.reach, 0, 1), resonant, above);
      return way < 0 ? -size : size;
    },
    snap: (value, fine) => snapAmount(value, fine) + 0,
  };
}

/** A time in seconds with no more digits than matter: "4.2 ms", "375 ms", "3.3 s". */
export function timeText(seconds: number): string {
  if (seconds < 0.00995) return `${(seconds * 1000).toFixed(1)} ms`;
  if (seconds < 0.9995) return `${Math.round(seconds * 1000)} ms`;
  return `${seconds.toFixed(seconds < 10 ? 1 : 0)} s`;
}

/** The Amount with the digits it is set in, and how long a loop of that length rings (to 60 dB down) after so many trips. */
export function amountText(amount: number, trips: number | null | undefined, seconds: number): string {
  const own = `${Number(amount.toFixed(2))} %`;
  if (trips === undefined || trips === 0) return own;
  return `${own} · ${trips === null ? 'rings on' : `rings ${timeText(trips * seconds)}`}`;
}
