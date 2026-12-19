import { pitchName } from '../pianoroll/geometry';

// The Spectrogram's panel logic (docs/design/spectrogram.md, S7 and S8): the engine's frames decoded, the columns kept
// in a ring, the rows pooled to the canvas's pixel rows, a perceptual colour map, and the hover read-out.

/** A frame of the spectrogram view, as the engine's panelMeters() gives it. */
export interface SpectrogramFrame {
  view: 'spectrogram';
  /** Columns in this frame. */
  count: number;
  rows: number;
  /** count × rows bytes, base64, column by column, bottom row first. */
  columns: string;
  /** A byte b is byteFloor + b × byteStep dB. */
  byteFloor: number;
  byteStep: number;
  /** How far the picture lags the sound, seconds. */
  latency: number;
  /** Where multi-resolution hands over from the long window to the short one, Hz; 0 without. */
  crossover: number;
  rate: number;
  /** The picture started afresh: drop what is shown. */
  restart: boolean;
  /** Analysis time per panel frame, ms. */
  ms: number;
}

/** A frame of the waveform view, which runs no analysis. */
export interface WaveformFrame {
  view: 'waveform';
  rate: number;
  restart: boolean;
  ms: number;
}

/** What either view's frame carries: every sample of the mid since the last one (S11). */
export interface SampleFrame {
  sampleRate: number;
  /** Base64 of 32-bit floats (dock/samples.ts). */
  samples: string;
  /** The samples don't follow on from the last frame's: drop what is held. */
  stale: boolean;
}

export type AnalyserFrame = (SpectrogramFrame | WaveformFrame) & SampleFrame;

/** The node's meters as one of the frames, or null for anything else (no tap yet). */
export function asFrame(meters: Record<string, unknown> | null | undefined): AnalyserFrame | null {
  if (!meters || typeof meters.samples !== 'string') return null;
  const known = meters.view === 'waveform' || (meters.view === 'spectrogram' && typeof meters.columns === 'string');
  return known ? (meters as unknown as AnalyserFrame) : null;
}

export function decodeBase64(text: string): Uint8Array {
  const binary = atob(text);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
  return bytes;
}

/** The newest columns of `stride` values each, in a ring: at(0) is the newest. */
export class ColumnRing<T extends Uint8Array | Float32Array> {
  readonly data: T;
  /** Columns ever pushed since the last clear (the newest is total - 1). */
  total = 0;

  constructor(
    readonly capacity: number,
    readonly stride: number,
    make: (length: number) => T,
  ) {
    this.data = make(capacity * stride);
  }

  /** Columns held. */
  get size() {
    return Math.min(this.total, this.capacity);
  }

  clear() {
    this.total = 0;
  }

  /** Appends `count` columns from `values` (count × stride, oldest first). */
  push(values: ArrayLike<number>, count: number) {
    // Columns that wouldn't fit are skipped, but still count as time gone by.
    const first = Math.max(0, count - this.capacity);
    for (let c = first; c < count; c++) {
      const slot = (this.total + c) % this.capacity;
      for (let i = 0; i < this.stride; i++) this.data[slot * this.stride + i] = values[c * this.stride + i];
    }
    this.total += count;
  }

  /** The offset into data of the column `ago` columns before the newest, or -1 if the ring doesn't hold it. */
  offset(ago: number) {
    if (ago < 0 || ago >= this.size) return -1;
    return ((this.total - 1 - ago) % this.capacity) * this.stride;
  }
}

/** A frequency's row, fractional, on a grid of `rows` rows log-spaced from low (row 0) to high (the last row). */
export const hzToRow = (hz: number, rows: number, low: number, high: number) =>
  ((rows - 1) * Math.log(hz / low)) / Math.log(high / low);

export const rowToHz = (row: number, rows: number, low: number, high: number) =>
  low * Math.pow(high / low, row / (rows - 1));

/** For each pixel row of a canvas `height` pixels high (0 at the top), the grid rows it covers, [first, last]: a
    pixel shows the loudest of them, so a line one row thin never falls between pixels. */
export function pixelRows(height: number, rows: number): Int32Array {
  const spans = new Int32Array(Math.max(0, height) * 2);
  for (let y = 0; y < height; y++) {
    // Pixel y covers rows from (height - 1 - y) to (height - y) of height, scaled to the rows.
    const top = ((height - y) / height) * rows;
    const bottom = ((height - 1 - y) / height) * rows;
    const first = Math.min(rows - 1, Math.max(0, Math.floor(bottom)));
    const last = Math.min(rows - 1, Math.max(first, Math.ceil(top) - 1));
    spans[2 * y] = first;
    spans[2 * y + 1] = last;
  }
  return spans;
}

/** A colour map: its colours at even steps from dark (the floor) to light (the ceiling), as [r, g, b]. */
export type Palette = Array<[number, number, number]>;

const rgb = (hex: string) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16)) as [number, number, number];

/** Magma (van der Walt and Smith's perceptually uniform map for matplotlib), at its ninths, dark to light. */
export const MAGMA: Palette = ['#000004', '#1c1044', '#4f127b', '#812581', '#b5367a', '#e55064', '#fb8761', '#fec287', '#fcfdbf'].map(rgb);

/** Viridis (the same authors' blue-green-yellow map, readable with any colour vision), at its ninths. */
export const VIRIDIS: Palette = ['#440154', '#472d7b', '#3b528b', '#2c728e', '#21918c', '#28ae80', '#5ec962', '#addc30', '#fde725'].map(rgb);

/** Black to white. */
export const GREY: Palette = [[0, 0, 0], [255, 255, 255]];

/**
 * The app's own map, from its tokens (docs/design/design-system.md): the display well's dark rising to the accent's
 * blue, which the loudest parts reach and never pass, so nothing goes white. It grows lighter all the way, so it
 * reads as level the way a perceptual map does, and the picture sits in the app's palette rather than beside it.
 */
export function dawgPalette(tokens: { lcd: string; accent: string }): Palette {
  return [rgb(tokens.lcd), rgb(tokens.accent)];
}

/** The Colours choices, in the node's order; the first is the app's map. */
export const PALETTE_NAMES = ['DAWg', 'Magma', 'Viridis', 'Grey'] as const;

/** The map for a Colours choice. */
export function paletteFor(choice: number, tokens: Parameters<typeof dawgPalette>[0]): Palette {
  return [dawgPalette(tokens), MAGMA, VIRIDIS, GREY][Math.min(3, Math.max(0, Math.round(choice)))];
}

/** A map's colour at t (0 to 1) as [r, g, b]. */
export function colourAt(palette: Palette, t: number): [number, number, number] {
  const x = Math.min(1, Math.max(0, t)) * (palette.length - 1);
  const i = Math.min(palette.length - 2, Math.floor(x));
  const f = x - i;
  const a = palette[i];
  const b = palette[i + 1];
  return [0, 1, 2].map((k) => Math.round(a[k] + (b[k] - a[k]) * f)) as [number, number, number];
}

/** The map's colour at t as CSS. */
export const colourCss = (palette: Palette, t: number) => `rgb(${colourAt(palette, t).join(', ')})`;

/** The colour of each byte for a range of floor to ceiling dB, as little-endian RGBA words for an ImageData's
    Uint32Array: the floor and below are the map's darkest, the ceiling and above its lightest. */
export function colourTable(palette: Palette, floorDb: number, ceilingDb: number, byteFloor: number, byteStep: number): Uint32Array {
  const table = new Uint32Array(256);
  const span = Math.max(1, ceilingDb - floorDb);
  for (let b = 0; b < 256; b++) {
    const [r, g, bl] = colourAt(palette, (byteFloor + b * byteStep - floorDb) / span);
    table[b] = (255 << 24) | (bl << 16) | (g << 8) | r;
  }
  return table;
}

/** A byte's level in dB. */
export const byteToDb = (byte: number, byteFloor: number, byteStep: number) => byteFloor + byte * byteStep;

/** The loudest byte of a column over grid rows first to last. */
export function loudest(column: Uint8Array, offset: number, first: number, last: number) {
  let best = 0;
  for (let row = first; row <= last; row++) best = Math.max(best, column[offset + row]);
  return best;
}

/**
 * Where a line crosses a peak row, and its level, from the levels in dB of the rows below, at and above it.
 * The reassigned and synchrosqueezed grids split a point's power between its two nearest rows in proportion to
 * how close it lies (docs/design/spectrogram.md), so the louder neighbour's share of the pair gives the line's
 * place between them and the pair's sum its power: a tone between rows reads its full level, not up to 3 dB less.
 * A plain STFT draws each row from the spectrum itself, so there a parabola through the three levels places
 * the line and the peak row's level stands.
 */
export function lineAt(below: number, at: number, above: number, split: boolean) {
  if (!split) {
    const curvature = below - 2 * at + above;
    const offset = curvature < 0 ? Math.max(-0.5, Math.min(0.5, (0.5 * (below - above)) / curvature)) : 0;
    return { offset, db: at };
  }
  const power = (db: number) => Math.pow(10, db / 10);
  const neighbour = Math.max(below, above);
  const share = power(neighbour) / (power(at) + power(neighbour));
  return { offset: above >= below ? share : -share, db: 10 * Math.log10(power(at) + power(neighbour)) };
}

/** A frequency as the nearest note and how far off it is: "A4 +3 ct". */
export function noteOf(hz: number) {
  const pitch = 69 + 12 * Math.log2(hz / 440);
  const nearest = Math.round(pitch);
  const cents = Math.round((pitch - nearest) * 100);
  return { name: pitchName(nearest), cents };
}

export const formatHz = (hz: number) =>
  hz >= 1000 ? `${(hz / 1000).toFixed(hz >= 10000 ? 2 : 3)} kHz` : `${hz.toFixed(hz >= 100 ? 1 : 2)} Hz`;

/** The hover read-out's lines: frequency, note and level, and how long ago. */
export function readout(hz: number, db: number | null, secondsAgo: number) {
  const note = noteOf(hz);
  const cents = note.cents === 0 ? '±0' : `${note.cents > 0 ? '+' : '−'}${Math.abs(note.cents)}`;
  return {
    frequency: formatHz(hz),
    note: `${note.name} ${cents} ct`,
    level: db === null ? '–' : db <= -149 ? '−∞ dB' : `${db < 0 ? '−' : '+'}${Math.abs(db).toFixed(1)} dB`,
    time: `${secondsAgo < 0.0005 ? '0.000' : `−${secondsAgo.toFixed(3)}`} s`,
  };
}

/** The frequencies the picture names, inside low to high, at 1-2-5 steps. */
export function frequencyMarks(low: number, high: number): number[] {
  const marks: number[] = [];
  for (let decade = 10; decade <= 100000; decade *= 10)
    for (const step of [1, 2, 5]) {
      const f = decade * step;
      if (f >= low && f <= high) marks.push(f);
    }
  return marks;
}

/**
 * The marks that fit: each kept only if no kept mark lies within `gap` pixels of it, decades first, then fives,
 * then twos, so a short picture names 100, 1k and 10k rather than a pile of overlapping labels. In frequency order.
 */
export function marksThatFit(marks: number[], y: (f: number) => number, gap: number): number[] {
  const rank = (f: number) => [1, 5, 2].indexOf(Math.round(f / Math.pow(10, Math.floor(Math.log10(f) + 1e-9))));
  const kept: number[] = [];
  for (const f of [...marks].sort((a, b) => rank(a) - rank(b) || a - b))
    if (kept.every((k) => Math.abs(y(k) - y(f)) >= gap)) kept.push(f);
  return kept.sort((a, b) => a - b);
}

export const markName = (f: number) => (f >= 1000 ? `${f / 1000}k` : String(f));
