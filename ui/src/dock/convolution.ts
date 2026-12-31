// What the Convolution Reverb's panel draws (docs/design/convolution-reverb.md, I8 and I12): which part of the IR is
// kept, how Decay and the fades bend its envelope, and the readouts. The engine's shaping (engine/src/Convolver.cpp,
// shapeImpulse) is the reference; these follow the same formulas.

/** The node's panel meters. */
export interface ConvolutionMeters {
  /** The whole file's envelope in dB, at most 256 points over its length. */
  envelope?: number[];
  /** The file's length in seconds. */
  seconds?: number;
  /** Its estimated decay time to −60 dB, or 0. */
  decay?: number;
  pending?: boolean;
  missing?: boolean;
  truncated?: boolean;
}

/** The shaping controls, as the panel reads them. */
export interface ShapeValues {
  startMs: number;
  lengthPercent: number;
  decayPercent: number;
  reverse: boolean;
}

/** The kept part of the file, in seconds: from Start, Length per cent of what follows. */
export function keptRange(seconds: number, startMs: number, lengthPercent: number): { from: number; to: number } {
  const from = Math.min(Math.max(0, startMs / 1000), seconds);
  const to = from + (seconds - from) * (Math.min(100, Math.max(1, lengthPercent)) / 100);
  return { from, to };
}

/** What Decay adds to the IR's own slope, in dB per second (negative), for a file that decays in `decaySeconds`. */
export function decaySlopeDb(decaySeconds: number, decayPercent: number): number {
  const decay = Math.min(100, Math.max(10, decayPercent)) / 100;
  if (decaySeconds <= 0 || decay >= 1) return 0;
  return (-60 / decaySeconds) * (1 / decay - 1);
}

/** The gain in dB of a raised-cosine fade, `fraction` of the way in from its silent end. */
export function fadeDb(fraction: number): number {
  const g = 0.5 - 0.5 * Math.cos(Math.PI * Math.min(1, Math.max(0, fraction)));
  return 20 * Math.log10(Math.max(g, 1e-6));
}

/**
 * The envelope after shaping, over the kept part, in the file's time (seconds) and dB: each envelope point inside the
 * kept range gets Decay's slope (for a file that decays in `decaySeconds`) and the end fade, measured from the kept
 * part's start; Reverse mirrors the result within the kept range.
 */
export function shapedEnvelope(
  envelope: number[],
  seconds: number,
  decaySeconds: number,
  shape: ShapeValues,
): Array<{ t: number; db: number }> {
  if (envelope.length === 0 || seconds <= 0) return [];
  const { from, to } = keptRange(seconds, shape.startMs, shape.lengthPercent);
  const kept = to - from;
  if (kept <= 0) return [];
  const span = seconds / envelope.length;
  const slope = decaySlopeDb(decaySeconds, shape.decayPercent);
  const fade = shape.lengthPercent < 100 ? Math.min(kept, Math.max(0.005, kept / 10)) : 0;
  const points: Array<{ t: number; db: number }> = [];

  envelope.forEach((db, i) => {
    const t = (i + 0.5) * span;
    if (t < from || t > to) return;
    const age = t - from;
    let level = db + slope * age;
    if (fade > 0 && age > kept - fade) level += fadeDb((kept - age) / fade);
    points.push({ t: shape.reverse ? to - age : t, db: level });
  });

  return shape.reverse ? points.reverse() : points;
}

/** The reverb time the controls give: the file's decay time, shortened by Decay and scaled by Stretch. */
export function reverbTime(decaySeconds: number, decayPercent: number, stretchPercent: number): number {
  if (decaySeconds <= 0) return 0;
  return decaySeconds * (Math.min(100, Math.max(10, decayPercent)) / 100) * (stretchPercent / 100);
}

/** The reverb time's readout, e.g. "RT 2.4 s", or a dash when it isn't known. */
export function reverbTimeReadout(seconds: number): string {
  if (!(seconds > 0)) return 'RT —';
  return seconds < 1 ? `RT ${Math.round(seconds * 1000)} ms` : `RT ${seconds.toFixed(1)} s`;
}

/** What the header names: the file, the generated default, or a missing file. */
export function impulseName(fileId: number | undefined, fileName: string | undefined, missing: boolean): string {
  if (!fileId) return 'Default room';
  if (missing || fileName === undefined) return 'Missing file';
  return fileName;
}

/** The labelled times on the panel's time line, at least `apart` pixels from each other and from both ends: later ones first, as
    the axis (timeToShare) leaves them the least room. */
export function timeTicks(span: number, width: number, apart = 42): number[] {
  const shown: number[] = [];
  let last = width;
  for (const t of [20, 10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01]) {
    const x = timeToShare(t, span) * width;
    if (t >= span || last - x < apart || x < apart) continue;
    shown.unshift(t);
    last = x;
  }
  return shown;
}

/** How far along the time line a time is, 0 to 1, and back. The axis goes by the square root, so that the pre-delay and the first
    reflections have room beside a tail of seconds. */
export const timeToShare = (t: number, span: number) => Math.sqrt(Math.max(0, t) / span);
export const shareToTime = (share: number, span: number) => share * share * span;

/** Where the impulse stands on the picture's time line, in seconds after the dry sound: it begins after the pre-delay, and Stretch
    makes its time longer. */
export function impulseTimes(seconds: number, predelayMs: number, startMs: number, lengthPercent: number, stretchPercent: number) {
  const stretch = stretchPercent / 100;
  const onset = Math.max(0, predelayMs) / 1000;
  const { from, to } = keptRange(seconds, startMs, lengthPercent);
  return { onset, start: onset + from * stretch, end: onset + to * stretch, tail: onset + seconds * stretch };
}

/** How long the time line is: the first step with a little room after what it has to show. */
export function impulseSpan(shown: number): number {
  const wanted = Math.max(shown, 0.001) * 1.08;
  const ten = 10 ** Math.floor(Math.log10(wanted));
  return ten * ([1, 1.5, 2, 3, 4, 5, 7.5, 10].find((step) => step * ten >= wanted * (1 - 1e-9)) ?? 10);
}

/** How long after the kept part's start Decay is taken hold of: an eighth of the decay time, so that all of its way is in the
    picture, but not on top of the kept part's ends. */
export const decayPointAge = (decaySeconds: number, seconds: number, kept: number) =>
  Math.min(Math.max(decaySeconds / 8, seconds * 0.02), kept * 0.45);

/** Decay as a share of its way, from 10 % to 100 %, evenly in what it takes off the envelope, and back. */
export const decayToShare = (percent: number) => 1 - (100 / percent - 1) / 9;
export const shareToDecay = (share: number) => 100 / (1 + (1 - share) * 9);

/** What the low and the high cut leave of a frequency, in dB: two poles each (Butterworth), and out of the path at the ends of
    their ranges. */
export function reverbCutDb(hz: number, lowCut: number, highCut: number): number {
  const low = lowCut <= 20 ? 0 : (lowCut / hz) ** 4;
  const high = highCut >= 20000 ? 0 : (hz / highCut) ** 4;
  return -10 * Math.log10((1 + low) * (1 + high));
}
