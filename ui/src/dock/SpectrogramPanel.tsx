import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { alpha, font, LIGHT, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { Toggle } from '../ui/controls';
import { useAnalysis } from './analysis';
import { ChoiceSlot, Knob, SlotToggle } from './Knob';
import { decodeSamples, drawSamples, drawTimeMarks, rangeOf, SampleRing, timeName, wheelZoom } from './samples';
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
import { useParam } from './useParam';
import { useWheel, useWheelEdit } from './useWheel';

// The Spectrogram's panel (docs/design/spectrogram.md, S7 and S8): the engine's reassigned spectrogram as a scrolling
// heatmap, newest on the right, frequency up on a log scale from Low to High, coloured by a perceptual map from Floor
// to Ceiling; or the waveform scrolling at the same speed, drawn from its samples. Hovering reads frequency, note and
// level where the pointer is. The wheel zooms in time (S11): it sets Speed while the picture runs; frozen, it zooms what
// is held about the pointer, down to single samples, and dragging moves along it.

/** Columns kept: wider than any dock, and what a frozen picture can be dragged over. */
const HISTORY = 4096;
/** Seconds of samples kept. */
const HISTORY_SECONDS = 20;
/** The furthest a frozen picture zooms in, pixels per second: several pixels a sample. */
const MAX_ZOOM = 500000;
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
  const speed = useParam(track, node, param('speed'));
  const speedTo = useWheelEdit(speed);
  const key = `${track.id}:${node.id}`;

  /** A frozen picture's place: pixels per second, and how long before the freeze its right edge is, seconds. */
  const [held, setHeld] = useState<{ zoom: number; back: number } | null>(null);
  const frozen = held !== null;
  const pan = useRef<{ x: number; back: number } | null>(null);
  const [hover, setHover] = useState<{ x: number; y: number } | null>(null);
  const [status, setStatus] = useState<Status>({ latency: 0, crossover: 0, ms: 0 });

  // What the picture is made of, kept outside React: the columns, and the heatmap painted at the canvas's height in a
  // ring as wide as the history (one pixel per column), redrawn into the canvas each frame.
  const store = useRef({
    bytes: new ColumnRing(HISTORY, ROWS, (n) => new Uint8Array(n)),
    samples: null as SampleRing | null,
    sampleRate: 48000,
    /** Columns per second, and how far they lag the samples, as the columns held were analysed. */
    rate: 80,
    latency: 0,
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
  const zoom = held?.zoom ?? speed.value;
  /** How long before the newest sample the right edge is: a running spectrogram shows its newest column there. */
  const back = held?.back ?? (waveformView ? 0 : store.current.latency);

  const draw = useRef(() => {});

  // Every frame of the analysis, not only the ones a render sees.
  useEffect(() => {
    const consume = (frame: AnalyserFrame) => {
      const s = store.current;
      if (frame.restart && !s.frozen) {
        s.bytes.clear();
        s.paintedTotal = 0;
      }
      if (!s.frozen) {
        if (!s.samples || s.sampleRate !== frame.sampleRate) {
          s.samples = new SampleRing(Math.ceil(frame.sampleRate * HISTORY_SECONDS));
          s.sampleRate = frame.sampleRate;
        } else if (frame.stale) s.samples.clear();
        s.samples.push(decodeSamples(frame.samples));
      }
      if (frame.view === 'spectrogram') {
        setStatus((old) =>
          Math.abs(old.ms - frame.ms) > 0.05 || old.latency !== frame.latency || old.crossover !== frame.crossover
            ? { latency: frame.latency, crossover: frame.crossover, ms: frame.ms }
            : old,
        );
        if (!s.frozen && frame.count > 0 && frame.rows === ROWS) {
          s.rate = frame.rate;
          s.latency = frame.latency;
          s.byteFloor = frame.byteFloor;
          s.byteStep = frame.byteStep;
          s.bytes.push(decodeBase64(frame.columns), frame.count);
        }
      } else {
        setStatus((old) => (Math.abs(old.ms - frame.ms) > 0.05 ? { latency: 0, crossover: 0, ms: frame.ms } : old));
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

        // The columns in view, each as wide as the zoom makes it: a CSS pixel, unless zoomed past the finest columns or
        // while frozen. The newest is `back` less the analysis' lag before the right edge.
        const columnWidth = zoom / s.rate;
        const newestRight = width + (back - s.latency) * zoom;
        const plain = Math.abs(columnWidth - 1) < 1e-6;
        ctx.save();
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.imageSmoothingEnabled = !plain;
        let end = s.bytes.total - Math.max(0, Math.floor((newestRight - width) / columnWidth));
        const oldest = s.bytes.total - s.bytes.size;
        while (end > oldest) {
          const right = newestRight - (s.bytes.total - end) * columnWidth;
          if (right <= 0) break;
          const endSlot = ((end - 1) % HISTORY) + 1;
          const piece = Math.min(end - oldest, endSlot, Math.ceil(right / columnWidth));
          ctx.drawImage(s.image, endSlot - piece, 0, piece, pixels, (right - piece * columnWidth) * dpr, 0, piece * columnWidth * dpr, pixels);
          end -= piece;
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
      if (s.samples) {
        const perPixel = s.sampleRate / zoom;
        // A running picture moves by whole columns, its newest one complete.
        const end = held ? s.samples.total - back * s.sampleRate : Math.floor(s.samples.total / perPixel) * perPixel;
        drawSamples(ctx, s.samples, { start: end - width * perPixel, perPixel, width, mid, scale, colour: theme.signalAudio });
      }
    }

    // Time back from now along the bottom.
    drawTimeMarks(ctx, theme, {
      left: -(back + width / zoom),
      pixelsPerSecond: zoom,
      width,
      height,
      line: alpha(waveformView ? theme.text : LIGHT, 0.12),
      ink: waveformView ? theme.textDim : alpha(LIGHT, 0.7),
    });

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
    const secondsAgo = back + Math.max(0, width - hover.x) / zoom;
    const when = timeName(-secondsAgo, Math.min(0.001, 1 / zoom));
    if (waveformView) {
      const perPixel = s.sampleRate / zoom;
      const from = s.samples ? s.samples.total - secondsAgo * s.sampleRate : 0;
      const range = s.samples && rangeOf(s.samples, from, from + perPixel);
      if (!range) return { lines: [when] };
      const peak = Math.max(Math.abs(range.low), Math.abs(range.high));
      const db = (v: number) => (v <= 1e-7 ? '−∞' : `${(20 * Math.log10(v)).toFixed(1)}`);
      return { lines: [`peak ${db(peak)} dB`, perPixel >= 2 ? `rms ${db(range.rms)} dB` : `${(range.high * 100).toFixed(1)} %`, when] };
    }
    const ago = Math.floor((secondsAgo - s.latency) * s.rate);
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
    return { lines: [text.frequency, text.note, text.level, when] };
  }

  const freeze = (on: boolean) => {
    if (on) return setHeld({ zoom, back });
    // What arrived meanwhile wasn't kept, so the running picture starts afresh.
    const s = store.current;
    s.bytes.clear();
    s.paintedTotal = 0;
    s.samples?.clear();
    setHeld(null);
  };

  /** Keeps a frozen picture on what is held: half of it at most may be empty. */
  const placed = (next: { zoom: number; back: number }) => {
    const s = store.current;
    const span = canvas.size.width / next.zoom;
    const seconds = (s.samples?.total ?? 0) / s.sampleRate;
    return { zoom: next.zoom, back: Math.max(-span / 2, Math.min(Math.min(HISTORY_SECONDS, seconds) - span / 2, next.back)) };
  };

  useWheel(canvas.ref, (event) => {
    const p = param('speed');
    const factor = wheelZoom(event.deltaY);
    if (!held) return speedTo(Math.min(p.max, Math.max(p.min, speed.value * factor)));
    // About the pointer: the moment under it stays there.
    const next = Math.min(MAX_ZOOM, Math.max(p.min, held.zoom * factor));
    const fromRight = canvas.size.width - event.offsetX;
    setHeld(placed({ zoom: next, back: held.back + fromRight / held.zoom - fromRight / next }));
  });

  const methodName = param('method').choices[Math.round(value('method'))];
  const sizeName = param('fftSize').choices[Math.round(value('fftSize'))];

  return (
    <div className="device-panel spectrogram-panel">
      <div className="panel-main spectrogram-main">
        <div className="spectrogram-header">
          <span className="spectrogram-status">
            {waveformView
              ? `Waveform · ${timeName(canvas.size.width / zoom, canvas.size.width / zoom >= 1 ? 0.1 : 0.0001)} across`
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
          <Toggle className="spectrogram-freeze" on={frozen} title="Freeze: hold the picture to read it; then the wheel zooms in and dragging moves along it" onChange={freeze}>
            Freeze
          </Toggle>
        </div>
        <div className="spectrogram-plot">
          <canvas
            ref={canvas.ref}
            className={`panel-canvas ${frozen ? 'pannable' : ''}`}
            data-takes-wheel
            title={hover ? undefined : 'Wheel: zoom in time'}
            onPointerDown={(e) => {
              if (!held) return;
              e.currentTarget.setPointerCapture(e.pointerId);
              pan.current = { x: e.clientX, back: held.back };
            }}
            onPointerUp={() => (pan.current = null)}
            onPointerCancel={() => (pan.current = null)}
            onPointerMove={(e) => {
              const r = e.currentTarget.getBoundingClientRect();
              if (pan.current && held) setHeld(placed({ zoom: held.zoom, back: pan.current.back + (e.clientX - pan.current.x) / held.zoom }));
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
          <ChoiceSlot track={track} node={node} param={param('view')} />
          {!waveformView && <ChoiceSlot track={track} node={node} param={param('colours')} />}
          <Knob track={track} node={node} param={param('speed')} />
        </Section>
        {!waveformView && (
          <Section label="Analysis">
            <ChoiceSlot track={track} node={node} param={param('method')} />
            <ChoiceSlot track={track} node={node} param={param('fftSize')} />
            <SlotToggle
              track={track}
              node={node}
              param={param('multiRes')}
              label="Multi-res"
              hint="above the dashed mark, a window a quarter as long: sharper in time"
            />
            <ChoiceSlot track={track} node={node} param={param('cleanup')} />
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
