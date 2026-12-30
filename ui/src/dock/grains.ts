// What the Grains panel works out by itself (docs/design/grains.md, GR9).

/** How long the recordings are, in seconds: a built-in sound, and the most of a file that is used (GrainMaterial.h). */
export const GRAIN_SECONDS = { builtin: 10, file: 60 };

/** How many grains start each second, as a short text: a cloud of `density` grains at once, each `size` ms long. */
export function grainsPerSecond(size: number, density: number): string {
  const rate = (1000 * density) / Math.max(size, 1);
  return rate >= 10 ? String(Math.round(rate)) : rate.toFixed(1);
}

/** How far to either side of the Position the grains reach, as a share of the recording. */
export function sprayShare(spray: number, seconds: number): number {
  return seconds > 0 ? Math.min(1, spray / 1000 / seconds) : 0;
}
