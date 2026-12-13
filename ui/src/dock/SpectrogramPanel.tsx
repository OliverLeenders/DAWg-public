import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { alpha, font, LIGHT, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { Toggle } from '../ui/controls';
import { useAnalysis } from './analysis';
import { ChoiceSlot, Knob, SlotToggle } from './Knob';
import { Section } from './Section';
import type { PanelProps } from './panels';
import {
  asFrame,
  byteToDb,
  colourCss,
  colourTable,
  ColumnRing,
  decodeBase64,
  frequencyMarks,
  hzToRow,
  lineAt,
  loudest,
  markName,
  marksThatFit,
  paletteFor,
  pixelRows,
  readout,
  rowToHz,
  type AnalyserFrame,
} from './spectrogram';

// The Spectrogram's panel (docs/design/spectrogram.md, S7 and S8): the engine's reassigned spectrogram as a scrolling
// heatmap, newest on the right, frequency up on a log scale from Low to High, coloured by a perceptual map from Floor
// to Ceiling; or the waveform's peaks and RMS scrolling at the same speed. One column per CSS pixel. Hovering reads
// frequency, note and level where the pointer is; Freeze holds the picture to read it.

/** Columns kept: wider than any dock. */
const HISTORY = 2048;
const ROWS = 512;

interface Status {
  latency: number;
  crossover: number;
  ms: number;
}

export function SpectrogramPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => node.params[id] ?? param(id).default;
  const waveformView = value('view') >= 0.5;
  const low = value('low');
  const high = Math.max(value('high'), low * 1.5);
  const floorDb = value('floor');
  const ceilingDb = Math.max(value('ceiling'), floorDb + 6);
  const colours = Math.round(value('colours'));
  const palette = paletteFor(colours, readTheme());
  const rate = value('speed');
  const key = `${track.id}:${node.id}`;

  const [frozen, setFrozen] = useState(false);
  const [hover, setHover] = useState<{ x: number; y: number } | null>(null);
  const [status, setStatus] = useState<Status>({ latency: 0, crossover: 0, ms: 0 });

  // What the picture is made of, kept outside React: the columns, and the heatmap painted at the canvas's height in a
  // ring as wide as the history (one pixel per column), redrawn into the canvas each frame.
  const store = useRef({
    bytes: new ColumnRing(HISTORY, ROWS, (n) => new Uint8Array(n)),
    wave: new ColumnRing(HISTORY, 3, (n) => new Float32Array(n)),
    image: null as HTMLCanvasElement | null,
    /** What the painted image was painted for; a change repaints it. */
    painted: '',
    paintedTotal: 0,
    frozen: false,
    /** The engine's byte scale (SpectrogramFrame). */
    byteFloor: -150,
    byteStep: 162.5 / 255,
  });
  store.current.frozen = frozen;

  const draw = useRef(() => {});

  // Every frame of the analysis, not only the ones a render sees.
  useEffect(() => {
    const consume = (frame: AnalyserFrame) => {
      const s = store.current;
      if (frame.restart && !s.frozen) {
        s.bytes.clear();
        s.wave.clear();
        s.paintedTotal = 0;
      }
      if (frame.view === 'spectrogram') {
        setStatus((old) =>
          Math.abs(old.ms - frame.ms) > 0.05 || old.latency !== frame.latency || old.crossover !== frame.crossover
            ? { latency: frame.latency, crossover: frame.crossover, ms: frame.ms }
            : old,
        );
        if (!s.frozen && frame.count > 0 && frame.rows === ROWS) {
          s.byteFloor = frame.byteFloor;
          s.byteStep = frame.byteStep;
          s.bytes.push(decodeBase64(frame.columns), frame.count);
        }
      } else {
        setStatus((old) => (Math.abs(old.ms - frame.ms) > 0.05 ? { latency: 0, crossover: 0, ms: frame.ms } : old));
        if (!s.frozen && frame.count > 0) s.wave.push(frame.wave, frame.count);
      }
      draw.current();
    };
    return useAnalysis.subscribe((state, previous) => {
      const analysis = state.byKey[key];
      if (!analysis || analysis === previous.byKey[key]) return;
      const frame = asFrame(analysis.meters as Record<string, unknown> | null);
      if (frame) consume(frame);
    });
  }, [key]);

  draw.current = () => {
    const ctx = canvas.context();
    const element = canvas.ref.current;
    const { width, height } = canvas.size;
    if (!ctx || !element || width < 8 || height < 8) return;
    const theme = readTheme();
    const s = store.current;
    const dpr = element.width / width;
    const columns = Math.min(HISTORY, Math.floor(width));

    ctx.fillStyle = waveformView ? theme.bg : colourCss(palette, 0);
    ctx.fillRect(0, 0, width, height);

    if (!waveformView) {
      // The heatmap ring: repainted whole when the height or the colours change, else only its new columns.
      const pixels = element.height;
      const painting = `${pixels}:${colours}:${floorDb}:${ceilingDb}:${s.byteFloor}:${s.byteStep}`;
      if (!s.image || s.painted !== painting) {
        s.image = s.image ?? document.createElement('canvas');
        s.image.width = HISTORY;
        s.image.height = pixels;
        s.painted = painting;
        s.paintedTotal = Math.max(0, s.bytes.total - s.bytes.size);
      }
      const image = s.image.getContext('2d');
      if (image) {
        const table = colourTable(palette, floorDb, ceilingDb, s.byteFloor, s.byteStep);
        const spans = pixelRows(pixels, ROWS);
        const first = Math.max(s.paintedTotal, s.bytes.total - s.bytes.size);
        const column = image.createImageData(1, pixels);
        const words = new Uint32Array(column.data.buffer);
        for (let total = first; total < s.bytes.total; total++) {
          const offset = s.bytes.offset(s.bytes.total - 1 - total);
          for (let y = 0; y < pixels; y++) words[y] = table[loudest(s.bytes.data, offset, spans[2 * y], spans[2 * y + 1])];
          image.putImageData(column, total % HISTORY, 0);
        }
        s.paintedTotal = s.bytes.total;

        // The newest `columns` columns, the newest at the right edge, one CSS pixel each.
        const shown = Math.min(columns, s.bytes.size);
        const newest = s.bytes.total;
        ctx.imageSmoothingEnabled = false;
        ctx.save();
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        let remaining = shown;
        let right = width;
        let end = newest;
        while (remaining > 0) {
          const endSlot = ((end - 1) % HISTORY) + 1;
          const piece = Math.min(remaining, endSlot);
          ctx.drawImage(s.image, endSlot - piece, 0, piece, pixels, (right - piece) * dpr, 0, piece * dpr, pixels);
          right -= piece;
          end -= piece;
          remaining -= piece;
        }
        ctx.restore();
      }

      // Frequency marks along the left, faint lines across.
      ctx.font = font(theme, 'xs');
      ctx.textBaseline = 'middle';
      const markY = (f: number) => Math.round(height - ((hzToRow(f, ROWS, low, high) + 0.5) / ROWS) * height) + 0.5;
      for (const f of marksThatFit(frequencyMarks(low, high), markY, 14)) {
        const y = markY(f);
        ctx.strokeStyle = alpha(LIGHT, 0.12);
        ctx.beginPath();
        ctx.moveTo(28, y);
        ctx.lineTo(width, y);
        ctx.stroke();
        ctx.fillStyle = alpha(LIGHT, 0.7);
        ctx.fillText(markName(f), 3, Math.min(height - 6, Math.max(6, y)));
      }
      if (status.crossover > 0 && status.crossover > low && status.crossover < high) {
        const y = Math.round(height - ((hzToRow(status.crossover, ROWS, low, high) + 0.5) / ROWS) * height) + 0.5;
        ctx.setLineDash([2, 4]);
        ctx.strokeStyle = alpha(LIGHT, 0.25);
        ctx.beginPath();
        ctx.moveTo(width - 24, y);
        ctx.lineTo(width, y);
        ctx.stroke();
        ctx.setLineDash([]);
      }
    } else {
      // The waveform: each column's range dim, its RMS bright, about a centre line.
      const mid = height / 2;
      const scale = mid - 3;
      ctx.strokeStyle = theme.border;
      ctx.beginPath();
      ctx.moveTo(0, Math.round(mid) + 0.5);
      ctx.lineTo(width, Math.round(mid) + 0.5);
      ctx.stroke();
      const shown = Math.min(columns, s.wave.size);
      ctx.fillStyle = alpha(theme.signalAudio, 0.45);
      for (let i = 0; i < shown; i++) {
        const o = s.wave.offset(i);
        const x = width - 1 - i;
        const top = mid - Math.min(1, s.wave.data[o + 1]) * scale;
        const bottom = mid - Math.max(-1, s.wave.data[o]) * scale;
        ctx.fillRect(x, top, 1, Math.max(1, bottom - top));
      }
      ctx.fillStyle = theme.signalAudio;
      for (let i = 0; i < shown; i++) {
        const o = s.wave.offset(i);
        const r = Math.min(1, s.wave.data[o + 2]) * scale;
        ctx.fillRect(width - 1 - i, mid - r, 1, Math.max(1, 2 * r));
      }
    }

    // Seconds back from now along the bottom.
    ctx.font = font(theme, 'xs');
    ctx.textBaseline = 'bottom';
    const step = rate * (width / rate > 12 ? 2 : 1);
    for (let x = width - step, n = 1; x > 30; x -= step, n++) {
      ctx.strokeStyle = alpha(waveformView ? theme.text : LIGHT, 0.12);
      ctx.beginPath();
      ctx.moveTo(Math.round(x) + 0.5, 0);
      ctx.lineTo(Math.round(x) + 0.5, height);
      ctx.stroke();
      ctx.fillStyle = waveformView ? theme.textDim : alpha(LIGHT, 0.7);
      ctx.fillText(`−${(n * step) / rate}s`, Math.round(x) + 3, height - 2);
    }

    // The crosshair under the pointer.
    if (hover) {
      ctx.strokeStyle = alpha(waveformView ? theme.text : LIGHT, 0.5);
      ctx.beginPath();
      ctx.moveTo(Math.round(hover.x) + 0.5, 0);
      ctx.lineTo(Math.round(hover.x) + 0.5, height);
      if (!waveformView) {
        ctx.moveTo(0, Math.round(hover.y) + 0.5);
        ctx.lineTo(width, Math.round(hover.y) + 0.5);
      }
      ctx.stroke();
    }
  };

  useLayoutEffect(() => draw.current());

  const legend = hoverReadout();

  function hoverReadout() {
    if (!hover) return null;
    const s = store.current;
    const { width, height } = canvas.size;
    const ago = Math.floor(width) - 1 - Math.floor(hover.x);
    const secondsAgo = ago / rate + (waveformView ? 0 : status.latency);
    if (waveformView) {
      const o = s.wave.offset(ago);
      if (o < 0) return { lines: [`${readout(1000, null, secondsAgo).time}`] };
      const peak = Math.max(Math.abs(s.wave.data[o]), Math.abs(s.wave.data[o + 1]));
      const rms = s.wave.data[o + 2];
      const db = (v: number) => (v <= 1e-7 ? '−∞' : `${(20 * Math.log10(v)).toFixed(1)}`);
      return { lines: [`peak ${db(peak)} dB`, `rms ${db(rms)} dB`, readout(1000, null, secondsAgo).time] };
    }
    // The grid rows under this pixel; the loudest of them, refined between rows from its neighbours' levels
    // (lineAt), gives the frequency and level: the read-out snaps onto a line rather than the pixel's centre.
    const pixels = Math.max(1, Math.round(height));
    const y = Math.min(pixels - 1, Math.max(0, Math.floor(hover.y)));
    const spans = pixelRows(pixels, ROWS);
    const offset = s.bytes.offset(ago);
    let row = (spans[2 * y] + spans[2 * y + 1]) / 2;
    let db: number | null = null;
    if (offset >= 0) {
      let best = spans[2 * y];
      for (let r = spans[2 * y]; r <= spans[2 * y + 1]; r++) if (s.bytes.data[offset + r] > s.bytes.data[offset + best]) best = r;
      const level = (r: number) => byteToDb(s.bytes.data[offset + Math.min(ROWS - 1, Math.max(0, r))], s.byteFloor, s.byteStep);
      const line = lineAt(level(best - 1), level(best), level(best + 1), Math.round(value('method')) !== 0);
      row = best + line.offset;
      db = line.db;
    }
    const text = readout(rowToHz(row, ROWS, low, high), db, secondsAgo);
    return { lines: [text.frequency, text.note, text.level, text.time] };
  }

  const methodName = param('method').choices[Math.round(value('method'))];
  const sizeName = param('fftSize').choices[Math.round(value('fftSize'))];

  return (
    <div className="device-panel spectrogram-panel">
      <div className="panel-main spectrogram-main">
        <div className="spectrogram-header">
          <span className="spectrogram-status">
            {waveformView
              ? `Waveform · ${rate.toFixed(0)} columns/s`
              : `${methodName} · ${sizeName}${value('multiRes') >= 0.5 ? ' + ¼' : ''} · ${(status.latency * 1000).toFixed(0)} ms behind`}
            {status.ms > 0 ? ` · ${status.ms.toFixed(1)} ms/frame` : ''}
          </span>
          {!waveformView && (
            <span className="spectrogram-legend" title={`Colours from ${floorDb.toFixed(0)} dB to ${ceilingDb.toFixed(0)} dB`}>
              <span>{floorDb.toFixed(0)}</span>
              <span
                className="spectrogram-legend-bar"
                style={{ background: `linear-gradient(to right, ${[0, 0.2, 0.4, 0.6, 0.8, 1].map((t) => colourCss(palette, t)).join(', ')})` }}
              />
              <span>{ceilingDb.toFixed(0)} dB</span>
            </span>
          )}
          <Toggle className="spectrogram-freeze" on={frozen} title="Freeze: hold the picture to read it" onChange={setFrozen}>
            Freeze
          </Toggle>
        </div>
        <div className="spectrogram-plot">
          <canvas
            ref={canvas.ref}
            className="panel-canvas"
            onPointerMove={(e) => {
              const r = e.currentTarget.getBoundingClientRect();
              setHover({ x: e.clientX - r.left, y: e.clientY - r.top });
            }}
            onPointerLeave={() => setHover(null)}
          />
          {legend && hover && (
            <div
              className="spectrogram-tooltip"
              style={{
                left: hover.x > canvas.size.width - 130 ? undefined : hover.x + 12,
                right: hover.x > canvas.size.width - 130 ? canvas.size.width - hover.x + 12 : undefined,
                top: Math.min(Math.max(0, hover.y - 20), Math.max(0, canvas.size.height - 76)),
              }}
            >
              {legend.lines.map((line, i) => (
                <span key={i} className={i === 0 ? 'spectrogram-tooltip-title' : undefined}>
                  {line}
                </span>
              ))}
            </div>
          )}
        </div>
      </div>
      <div className="spectrogram-sections">
        <Section label="View">
          <ChoiceSlot track={track} node={node} param={param('view')} menu />
          {!waveformView && <ChoiceSlot track={track} node={node} param={param('colours')} menu />}
          <Knob track={track} node={node} param={param('speed')} />
        </Section>
        {!waveformView && (
          <Section label="Analysis">
            <ChoiceSlot track={track} node={node} param={param('method')} menu />
            <ChoiceSlot track={track} node={node} param={param('fftSize')} menu />
            <SlotToggle
              track={track}
              node={node}
              param={param('multiRes')}
              label="Multi-res"
              hint="above the dashed mark, a window a quarter as long: sharper in time"
            />
            <ChoiceSlot track={track} node={node} param={param('cleanup')} menu />
          </Section>
        )}
        {!waveformView && (
          <Section label="Range">
            <Knob track={track} node={node} param={param('low')} />
            <Knob track={track} node={node} param={param('high')} />
            <Knob track={track} node={node} param={param('floor')} />
            <Knob track={track} node={node} param={param('ceiling')} />
          </Section>
        )}
      </div>
    </div>
  );
}
