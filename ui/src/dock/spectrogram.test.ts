import { describe, expect, it } from 'vitest';
import {
  asFrame,
  byteToDb,
  colourAt,
  colourTable,
  dawgPalette,
  GREY,
  MAGMA,
  paletteFor,
  VIRIDIS,
  ColumnRing,
  decodeBase64,
  frequencyMarks,
  hzToRow,
  lineAt,
  marksThatFit,
  loudest,
  noteOf,
  pixelRows,
  readout,
  rowToHz,
} from './spectrogram';

// The Spectrogram panel's logic (docs/design/spectrogram.md, S7 and S8).

describe('the spectrogram panel', () => {
  it('decodes the engine columns', () => {
    expect([...decodeBase64(btoa(String.fromCharCode(0, 1, 200, 255)))]).toEqual([0, 1, 200, 255]);
  });

  it('tells the two views apart and ignores anything else', () => {
    expect(asFrame({ view: 'spectrogram', columns: '', samples: '', count: 0 })?.view).toBe('spectrogram');
    expect(asFrame({ view: 'waveform', samples: '' })?.view).toBe('waveform');
    expect(asFrame({ reduction: -3 })).toBeNull();
    expect(asFrame(null)).toBeNull();
  });

  it('keeps the newest columns in a ring', () => {
    const ring = new ColumnRing(4, 2, (n) => new Uint8Array(n));
    ring.push([1, 1, 2, 2, 3, 3], 3);
    expect(ring.size).toBe(3);
    expect(ring.data[ring.offset(0)]).toBe(3);
    expect(ring.data[ring.offset(2)]).toBe(1);
    expect(ring.offset(3)).toBe(-1);
    ring.push([4, 4, 5, 5], 2);
    expect(ring.size).toBe(4);
    expect(ring.total).toBe(5);
    expect([0, 1, 2, 3].map((ago) => ring.data[ring.offset(ago)])).toEqual([5, 4, 3, 2]);
    // A frame longer than the ring keeps its newest columns and still counts all of them as time.
    ring.push([6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11], 6);
    expect(ring.total).toBe(11);
    expect([0, 1, 2, 3].map((ago) => ring.data[ring.offset(ago)])).toEqual([11, 10, 9, 8]);
    ring.clear();
    expect(ring.size).toBe(0);
  });

  it('maps rows to frequencies on the engine log grid', () => {
    expect(rowToHz(0, 512, 20, 20000)).toBeCloseTo(20);
    expect(rowToHz(511, 512, 20, 20000)).toBeCloseTo(20000);
    expect(rowToHz(hzToRow(52.5, 512, 20, 20000), 512, 20, 20000)).toBeCloseTo(52.5);
    // About 4.5 rows a semitone over the full range: 50 Hz and 55 Hz are seven rows apart.
    expect(hzToRow(55, 512, 20, 20000) - hzToRow(50, 512, 20, 20000)).toBeCloseTo(7.06, 1);
  });

  it('pools every row into some pixel, the loudest winning', () => {
    for (const [height, rows] of [
      [200, 512],
      [512, 512],
      [700, 512],
    ]) {
      const spans = pixelRows(height, rows);
      const covered = new Set<number>();
      for (let y = 0; y < height; y++) for (let r = spans[2 * y]; r <= spans[2 * y + 1]; r++) covered.add(r);
      expect(covered.size).toBe(rows);
      // Low rows at the bottom.
      expect(spans[2 * (height - 1)]).toBe(0);
      expect(spans[1]).toBe(rows - 1);
    }
    // A line one row thin shows at full level although the pixels are fewer than the rows.
    const column = new Uint8Array(512);
    column[300] = 240;
    const spans = pixelRows(200, 512);
    const levels = Array.from({ length: 200 }, (_, y) => loudest(column, 0, spans[2 * y], spans[2 * y + 1]));
    expect(Math.max(...levels)).toBe(240);
  });

  it('colours by a map from Floor to Ceiling', () => {
    expect(colourAt(MAGMA, 0)).toEqual([0, 0, 4]);
    expect(colourAt(MAGMA, 1)).toEqual([252, 253, 191]);
    // Bytes at or below the floor are the map's darkest, at or above the ceiling its lightest.
    const step = 162.5 / 255;
    const table = colourTable(MAGMA, -100, 0, -150, step);
    const byteAt = (db: number) => Math.round((db + 150) / step);
    expect(table[byteAt(-120)] & 0xffffff).toBe(0x040000);
    expect(table[byteAt(6)] & 0xffffff).toBe((191 << 16) | (253 << 8) | 252);
    expect(table[0] >>> 24).toBe(255);
    expect(byteToDb(byteAt(-60), -150, step)).toBeCloseTo(-60, 0);
  });

  it('offers maps that all grow lighter with level, the app\'s own first', () => {
    const tokens = { lcd: '#10171f', accent: '#74aee2' };
    const dawg = dawgPalette(tokens);
    // From the well's dark to the accent's blue, which the ceiling reaches: no white.
    expect(colourAt(dawg, 0)).toEqual([16, 23, 31]);
    expect(colourAt(dawg, 1)).toEqual([116, 174, 226]);
    expect(paletteFor(0, tokens)).toEqual(dawg);
    expect(paletteFor(1, tokens)).toBe(MAGMA);
    expect(paletteFor(2, tokens)).toBe(VIRIDIS);
    expect(paletteFor(3, tokens)).toBe(GREY);
    const light = (palette: typeof MAGMA, t: number) => {
      const [r, g, b] = colourAt(palette, t);
      return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    };
    for (const palette of [dawg, MAGMA, VIRIDIS, GREY])
      for (let t = 0; t < 1; t += 0.05) expect(light(palette, t + 0.05)).toBeGreaterThan(light(palette, t));
  });

  it('reads out frequency, note and level', () => {
    expect(noteOf(440)).toEqual({ name: 'A4', cents: 0 });
    expect(noteOf(55)).toEqual({ name: 'A1', cents: 0 });
    expect(noteOf(50).name).toBe('G1');
    expect(noteOf(50).cents).toBe(35);
    const text = readout(52.5, -12.34, 1.5);
    expect(text.frequency).toBe('52.50 Hz');
    expect(text.note).toBe('G♯1 +19 ct');
    expect(text.level).toBe('−12.3 dB');
    expect(text.time).toBe('−1.500 s');
    expect(readout(1234.5, null, 0).frequency).toBe('1.234 kHz');
    expect(readout(1000, -150, 0).level).toBe('−∞ dB');
  });

  it('names frequencies at 1-2-5 steps within the range', () => {
    expect(frequencyMarks(20, 20000)).toEqual([20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]);
    expect(frequencyMarks(30, 120)).toEqual([50, 100]);
  });

  it('reads a line split between two rows at its full level and true place', () => {
    // A point a quarter of the way from row 10 to row 11 at -20 dB lands as 0.75 and 0.25 of its power.
    const db = (share: number) => -20 + 10 * Math.log10(share);
    const line = lineAt(-140, db(0.75), db(0.25), true);
    expect(line.db).toBeCloseTo(-20, 6);
    expect(line.offset).toBeCloseTo(0.25, 6);
    const below = lineAt(db(0.4), db(0.6), -140, true);
    expect(below.db).toBeCloseTo(-20, 6);
    expect(below.offset).toBeCloseTo(-0.4, 6);
    // An STFT row is the spectrum itself: a parabola places the line and the peak's level stands.
    const stft = lineAt(-26, -20, -26, false);
    expect(stft.offset).toBeCloseTo(0, 9);
    expect(stft.db).toBe(-20);
    expect(lineAt(-30, -20, -24, false).offset).toBeGreaterThan(0);
  });

  it('names only the frequency marks that fit, decades first', () => {
    const marks = frequencyMarks(20, 20000);
    const y = (f: number) => 400 - (Math.log(f / 20) / Math.log(1000)) * 400;
    expect(marksThatFit(marks, y, 14)).toEqual(marks); // tall: every mark
    const short = (f: number) => 100 - (Math.log(f / 20) / Math.log(1000)) * 100;
    const kept = marksThatFit(marks, short, 14);
    for (const decade of [100, 1000, 10000]) expect(kept).toContain(decade);
    for (let i = 1; i < kept.length; i++) expect(short(kept[i - 1]) - short(kept[i])).toBeGreaterThanOrEqual(14);
  });
});
