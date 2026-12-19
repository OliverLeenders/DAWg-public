import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { alpha, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { Toggle } from '../ui/controls';
import { useAnalysis } from './analysis';
import { ChoiceSlot, Knob } from './Knob';
import { PRE_TRIGGER, SweepFinder, TRIGGER_FREE, TRIGGER_HIT } from './oscilloscope';
import type { PanelProps } from './panels';
import { decodeSamples, drawSamples, drawTimeMarks, rangeOf, SampleRing, timeName, wheelZoom } from './samples';
import { Section } from './Section';
import { useParam } from './useParam';
import { useWheel, useWheelEdit } from './useWheel';

// The Oscilloscope's panel (docs/design/oscilloscope.md): the waveform of what passes through, held still by a trigger. The
// wheel zooms in time. Freeze holds what was caught, to zoom into and drag along.

/** Seconds kept: what a frozen picture can be dragged over. */
const HISTORY_SECONDS = 10;

interface Frame {
  view: 'oscilloscope';
  sampleRate: number;
  stale: boolean;
  left: string;
  right: string;
}

const asScopeFrame = (meters: Record<string, unknown> | null | undefined) =>
  meters?.view === 'oscilloscope' ? (meters as unknown as Frame) : null;

export function OscilloscopePanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => node.params[id] ?? param(id).default;
  const time = useParam(track, node, param('time'));
  const zoomTo = useWheelEdit(time);
  const mode = Math.round(value('trigger'));
  const level = value('level') / 100;
  const gain = Math.pow(10, value('gain') / 20);
  const stereo = value('channels') >= 0.5;
  const key = `${track.id}:${node.id}`;
  const seconds = time.value / 1000;

  const [frozen, setFrozen] = useState(false);
  const [waiting, setWaiting] = useState(false);
  const [hover, setHover] = useState<{ x: number; y: number } | null>(null);
  const pan = useRef<{ x: number; start: number } | null>(null);

  // The signal and what is shown of it, kept outside React.
  const store = useRef({
    left: null as SampleRing | null,
    right: null as SampleRing | null,
    mono: null as SampleRing | null,
    finder: new SweepFinder(),
    sampleRate: 48000,
    /** The sample number at the picture's left edge, and the trigger's (the axis' zero). */
    start: 0,
    trigger: 0,
    caught: false,
    frozen: false,
  });
  store.current.frozen = frozen;
  const draw = useRef(() => {});
  const follow = useRef(() => {});

  follow.current = () => {
    const s = store.current;
    if (!s.left || !s.right || s.frozen) return;
    const window = seconds * s.sampleRate;
    const sweep = s.finder.scan(s.left, s.right, { mode, level, window, sampleRate: s.sampleRate });
    s.caught = sweep !== null;
    setWaiting(sweep === null);
    if (!sweep) return;
    s.trigger = sweep.trigger;
    s.start = sweep.trigger - window * PRE_TRIGGER;
  };

  useEffect(
    () =>
      useAnalysis.subscribe((state, previous) => {
        const analysis = state.byKey[key];
        if (!analysis || analysis === previous.byKey[key]) return;
        const frame = asScopeFrame(analysis.meters as Record<string, unknown> | null);
        const s = store.current;
        if (!frame || s.frozen) return;
        if (!s.left || !s.right || !s.mono || s.sampleRate !== frame.sampleRate) {
          const capacity = Math.ceil(frame.sampleRate * HISTORY_SECONDS);
          s.left = new SampleRing(capacity);
          s.right = new SampleRing(capacity);
          s.mono = new SampleRing(capacity);
          s.sampleRate = frame.sampleRate;
          s.finder.clear();
        } else if (frame.stale) {
          for (const ring of [s.left, s.right, s.mono]) ring.clear();
          s.finder.clear();
        }
        const left = decodeSamples(frame.left);
        const right = decodeSamples(frame.right);
        s.left.push(left);
        s.right.push(right);
        s.mono.push(left.map((v, i) => (v + right[i]) / 2));
        follow.current();
        draw.current();
      }),
    [key],
  );

  // What arrived while the picture was frozen wasn't kept, so a running one starts afresh.
  const freeze = (on: boolean) => {
    const s = store.current;
    if (!on) {
      for (const ring of [s.left, s.right, s.mono]) ring?.clear();
      s.finder.clear();
      s.caught = false;
    }
    setFrozen(on);
  };

  const { width, height } = canvas.size;
  const perPixel = () => (seconds * store.current.sampleRate) / Math.max(1, width);

  draw.current = () => {
    const ctx = canvas.context();
    if (!ctx || width < 8 || height < 8) return;
    const theme = readTheme();
    const s = store.current;
    const mid = height / 2;
    const scale = (mid - 3) * gain;
    ctx.fillStyle = theme.lcd;
    ctx.fillRect(0, 0, width, height);
    const pixelsPerSecond = width / seconds;
    drawTimeMarks(ctx, theme, {
      left: (s.start - s.trigger) / s.sampleRate,
      pixelsPerSecond,
      width,
      height,
      line: alpha(theme.text, 0.1),
      ink: theme.textDim,
    });
    ctx.strokeStyle = alpha(theme.text, 0.2);
    ctx.beginPath();
    ctx.moveTo(0, Math.round(mid) + 0.5);
    ctx.lineTo(width, Math.round(mid) + 0.5);
    if (mode !== TRIGGER_FREE) {
      const x = Math.round((s.trigger - s.start) / perPixel()) + 0.5;
      ctx.moveTo(x, 0);
      ctx.lineTo(x, height);
    }
    ctx.stroke();
    if (mode !== TRIGGER_FREE) {
      // Where the trigger's level lies; a hit counts either way.
      ctx.setLineDash([2, 4]);
      ctx.strokeStyle = alpha(theme.accent, 0.5);
      ctx.beginPath();
      for (const sign of mode === TRIGGER_HIT ? [1, -1] : [1]) {
        const y = Math.round(mid - sign * level * scale) + 0.5;
        ctx.moveTo(0, y);
        ctx.lineTo(width, y);
      }
      ctx.stroke();
      ctx.setLineDash([]);
    }
    if (s.caught && s.left && s.right && s.mono) {
      const shape = { start: s.start, perPixel: perPixel(), width, mid, scale, rms: false };
      if (stereo) {
        drawSamples(ctx, s.left, { ...shape, colour: theme.toneLeft });
        drawSamples(ctx, s.right, { ...shape, colour: theme.toneRight });
      } else drawSamples(ctx, s.mono, { ...shape, colour: theme.signalAudio });
    }
    if (hover) {
      ctx.strokeStyle = alpha(theme.text, 0.5);
      ctx.beginPath();
      ctx.moveTo(Math.round(hover.x) + 0.5, 0);
      ctx.lineTo(Math.round(hover.x) + 0.5, height);
      ctx.stroke();
    }
  };

  useLayoutEffect(() => {
    follow.current();
    draw.current();
  });

  // A frozen picture zooms about the pointer, a running one about its trigger.
  useWheel(canvas.ref, (event) => {
    const p = param('time');
    const next = Math.min(p.max, Math.max(p.min, time.value / wheelZoom(event.deltaY)));
    const s = store.current;
    if (frozen && width > 0) s.start += (event.offsetX / width) * ((time.value - next) / 1000) * s.sampleRate;
    zoomTo(next);
  });

  const reading = () => {
    const s = store.current;
    if (!hover || !s.caught || !s.mono) return null;
    const per = perPixel();
    const n = s.start + hover.x * per;
    const range = rangeOf(s.mono, n, n + per);
    const lines = [timeName((n - s.trigger) / s.sampleRate, Math.min(0.01, seconds / width))];
    if (range) {
      const peak = Math.abs(range.high) >= Math.abs(range.low) ? range.high : range.low;
      lines.push(`${(peak * 100).toFixed(1)} %`, peak === 0 ? '−∞ dB' : `${(20 * Math.log10(Math.abs(peak))).toFixed(1)} dB`);
    }
    return lines;
  };
  const lines = reading();

  return (
    <div className="device-panel spectrogram-panel">
      <div className="panel-main spectrogram-main">
        <div className="spectrogram-header">
          <span className="spectrogram-status">
            {frozen ? 'Frozen · drag to move, wheel to zoom' : waiting ? 'Waiting for a hit' : 'Wheel to zoom'}
          </span>
          <Toggle className="spectrogram-freeze" on={frozen} title="Freeze: hold the picture, to zoom into it and drag along it" onChange={freeze}>
            Freeze
          </Toggle>
        </div>
        <div className="spectrogram-plot">
          <canvas
            ref={canvas.ref}
            className={`panel-canvas ${frozen ? 'pannable' : ''}`}
            data-takes-wheel
            onPointerDown={(e) => {
              if (!frozen) return;
              e.currentTarget.setPointerCapture(e.pointerId);
              pan.current = { x: e.clientX, start: store.current.start };
            }}
            onPointerMove={(e) => {
              const r = e.currentTarget.getBoundingClientRect();
              const s = store.current;
              if (pan.current && s.mono) {
                const start = pan.current.start - (e.clientX - pan.current.x) * perPixel();
                const span = width * perPixel();
                s.start = Math.max(s.mono.oldest - span / 2, Math.min(s.mono.total - span / 2, start));
              }
              setHover({ x: e.clientX - r.left, y: e.clientY - r.top });
            }}
            onPointerUp={() => (pan.current = null)}
            onPointerCancel={() => (pan.current = null)}
            onPointerLeave={() => setHover(null)}
          />
          {lines && hover && (
            <div
              className="spectrogram-tooltip"
              style={{
                left: hover.x > width - 130 ? undefined : hover.x + 12,
                right: hover.x > width - 130 ? width - hover.x + 12 : undefined,
                top: Math.min(Math.max(0, hover.y - 20), Math.max(0, height - 60)),
              }}
            >
              {lines.map((line, i) => (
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
          <Knob track={track} node={node} param={param('time')} />
          <Knob track={track} node={node} param={param('gain')} />
          <ChoiceSlot track={track} node={node} param={param('channels')} />
        </Section>
        <Section label="Trigger">
          <ChoiceSlot track={track} node={node} param={param('trigger')} />
          <Knob track={track} node={node} param={param('level')} />
        </Section>
      </div>
    </div>
  );
}
