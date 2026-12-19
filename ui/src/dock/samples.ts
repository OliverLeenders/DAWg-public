import { alpha, type Theme } from '../canvas/theme';
import { decodeBase64 } from './spectrogram';

// Samples from the engine's analysers, drawn at any zoom: the Spectrogram's waveform (docs/design/spectrogram.md, S11)
// and the Oscilloscope (docs/design/oscilloscope.md). Positions are sample numbers counted from when the ring was
// cleared, so a column always covers the same samples and a scrolling picture doesn't shimmer.

/** 32-bit floats as the engine packs them (samplesToBase64() in VarUtils.h). */
export function decodeSamples(text: string): Float32Array {
  const bytes = decodeBase64(text);
  return new Float32Array(bytes.buffer, 0, Math.floor(bytes.length / 4));
}

/** The newest samples of a signal, in a ring. */
export class SampleRing {
  readonly data: Float32Array;
  /** Samples ever pushed since the last clear: the newest is number total - 1. */
  total = 0;

  constructor(readonly capacity: number) {
    this.data = new Float32Array(capacity);
  }

  clear() {
    this.total = 0;
  }

  /** The number of the oldest sample held. */
  get oldest() {
    return Math.max(0, this.total - this.capacity);
  }

  push(values: Float32Array) {
    // Samples that wouldn't fit are skipped, but still count as time gone by.
    for (let i = Math.max(0, values.length - this.capacity); i < values.length; i++) this.data[(this.total + i) % this.capacity] = values[i];
    this.total += values.length;
  }

  /** Sample number n, or 0 when the ring doesn't hold it. */
  at(n: number) {
    return n >= this.oldest && n < this.total ? this.data[n % this.capacity] : 0;
  }
}

/** The lowest, highest and RMS value of samples from (included) to (not included), or null when none of them is held. */
export function rangeOf(ring: SampleRing, from: number, to: number): { low: number; high: number; rms: number } | null {
  const first = Math.max(ring.oldest, Math.floor(from));
  const last = Math.min(ring.total, Math.max(Math.floor(to), Math.floor(from) + 1));
  if (last <= first) return null;
  let low = Infinity;
  let high = -Infinity;
  let squares = 0;
  for (let n = first; n < last; n++) {
    const v = ring.data[n % ring.capacity];
    if (v < low) low = v;
    if (v > high) high = v;
    squares += v * v;
  }
  return { low, high, rms: Math.sqrt(squares / (last - first)) };
}

/** Below this many samples a pixel, the waveform is a line through its samples rather than a range per column. */
export const LINE_BELOW = 2;

/** From this many pixels a sample, each sample is marked with a dot. */
const DOTS_FROM = 6;

/**
 * Draws the samples from number `start` (fractional) at the left edge, `perPixel` samples to a pixel, full scale
 * `scale` pixels high about y = `mid`. Zoomed out, each column shows its range, with its RMS bright inside it; zoomed in,
 * the curve runs through every sample.
 */
export function drawSamples(
  ctx: CanvasRenderingContext2D,
  ring: SampleRing,
  { start, perPixel, width, mid, scale, colour, rms = true }: { start: number; perPixel: number; width: number; mid: number; scale: number; colour: string; rms?: boolean },
) {
  if (perPixel >= LINE_BELOW) {
    // Columns on whole multiples of the zoom, so the same samples share a column as the picture scrolls.
    const firstColumn = Math.floor(start / perPixel);
    const ranges = Array.from({ length: Math.ceil(width) + 1 }, (_, i) => rangeOf(ring, (firstColumn + i) * perPixel, (firstColumn + i + 1) * perPixel));
    ctx.fillStyle = rms ? alpha(colour, 0.45) : colour;
    ranges.forEach((range, x) => {
      if (!range) return;
      // Down to the next column's range, so a steep edge has no gaps.
      const next = ranges[x + 1];
      const high = next ? Math.max(range.high, next.low) : range.high;
      const low = next ? Math.min(range.low, next.high) : range.low;
      const top = mid - high * scale;
      ctx.fillRect(x, top, 1, Math.max(1, (high - low) * scale));
    });
    if (!rms) return;
    ctx.fillStyle = colour;
    ranges.forEach((range, x) => {
      if (range) ctx.fillRect(x, mid - range.rms * scale, 1, Math.max(1, 2 * range.rms * scale));
    });
    return;
  }

  const first = Math.max(ring.oldest, Math.floor(start) - 1);
  const last = Math.min(ring.total - 1, Math.ceil(start + width * perPixel) + 1);
  if (last < first) return;
  ctx.strokeStyle = colour;
  ctx.lineWidth = 1.5;
  ctx.lineJoin = 'round';
  ctx.beginPath();
  for (let n = first; n <= last; n++) ctx.lineTo((n - start) / perPixel, mid - ring.at(n) * scale);
  ctx.stroke();
  ctx.lineWidth = 1;
  if (1 / perPixel < DOTS_FROM) return;
  ctx.fillStyle = colour;
  for (let n = first; n <= last; n++) {
    ctx.beginPath();
    ctx.arc((n - start) / perPixel, mid - ring.at(n) * scale, 2, 0, 2 * Math.PI);
    ctx.fill();
  }
}

/** The step between time marks, seconds: 1, 2 or 5 times a power of ten, at least `gap` pixels apart. */
export function timeStep(pixelsPerSecond: number, gap = 70): number {
  const least = gap / pixelsPerSecond;
  const decade = Math.pow(10, Math.floor(Math.log10(least)));
  for (const m of [1, 2, 5]) if (m * decade >= least * (1 - 1e-9)) return m * decade;
  return 10 * decade;
}

/** A time as a mark on an axis of that step names it: "−2 s", "15 ms", "0.25 ms". */
export function timeName(seconds: number, step: number): string {
  const inSeconds = step >= 0.1;
  const unit = inSeconds ? 1 : 0.001;
  const digits = Math.max(0, -Math.floor(Math.log10(step / unit) + 1e-9));
  const value = Math.abs(seconds / unit).toFixed(digits);
  return `${seconds < 0 && Number(value) !== 0 ? '−' : ''}${value} ${inSeconds ? 's' : 'ms'}`;
}

/** Marks the zoomed time axis over a picture: a faint line and a name at each step. `left` is the time at x = 0. */
export function drawTimeMarks(
  ctx: CanvasRenderingContext2D,
  theme: Theme,
  { left, pixelsPerSecond, width, height, line, ink }: { left: number; pixelsPerSecond: number; width: number; height: number; line: string; ink: string },
) {
  const step = timeStep(pixelsPerSecond);
  ctx.font = `${theme.textXs}px ${theme.mono}`;
  ctx.textBaseline = 'bottom';
  for (let k = Math.ceil(left / step - 1e-9); ; k++) {
    const x = (k * step - left) * pixelsPerSecond;
    if (x > width) break;
    ctx.strokeStyle = line;
    ctx.beginPath();
    ctx.moveTo(Math.round(x) + 0.5, 0);
    ctx.lineTo(Math.round(x) + 0.5, height);
    ctx.stroke();
    const name = timeName(k * step, step);
    if (x + 4 + ctx.measureText(name).width > width || x < 24) continue;
    ctx.fillStyle = ink;
    ctx.fillText(name, Math.round(x) + 3, height - 2);
  }
}

/** A wheel turn's zoom: above 1 to zoom in (wheel up). One notch is a quarter. */
export const wheelZoom = (deltaY: number) => Math.pow(1.25, -Math.max(-3, Math.min(3, deltaY / 100)));
