import { Music } from 'lucide-react';
import { useLayoutEffect, useRef, type CSSProperties } from 'react';
import { NODE_TYPES } from '../bridge/protocol';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { glyphFor } from '../components/Glyphs';
import { useDawg } from '../store/store';
import { tempoMapOf } from '../time/tempoMap';
import { useNodeAnalysis, useNodeDrag } from './analysis';
import { CurvePoint } from './CurvePoint';
import { nearestNote, noteBeats } from './delayView';
import { Fader, FADER } from './Fader';
import { Grip, GripValue, useGrip, type GripState, type Travel } from './Grip';
import {
  CYCLE_TRAVEL,
  cycleShare,
  DEPTH_SHARE,
  effectResponseDb,
  hzToShare,
  lfoValue,
  rateToShare,
  REFERENCE_MS,
  shareToHz,
  shareToRate,
  sweepSpan,
  sweepValue,
  tapOffsets,
  voiceCount,
} from './modulationEffects';
import { drawFrequencyGrid, drawSpectrum, xToFreq } from './panelDraw';
import type { PanelProps } from './panels';

// The Chorus, Flanger and Phaser panels (docs/design/modulation-effects.md, the panels): what the LFO sweeps, over time, the
// left channel's taps in its colour and the right's in the other, with where they are now. The controls are parts of that
// picture (Grip.tsx): the sweep's middle goes up and down for Delay or Centre, its top for Depth, the end of the first cycle
// sideways for Rate (or Cycle), and the right side's low point sideways for Spread. Beside it, for the Flanger and the Phaser,
// what the sweep does to the spectrum now, and Feedback and Mix as faders.

/** Room for the points at the start of the first cycle and over the sweep's top and foot, in pixels. */
const LEFT = 10;
const PAD = 9;
/** The longest a delay is swept to, in ms. */
const LONGEST = 80;
/** The response's picture, in dB from its top to its foot. */
const RESPONSE_TOP = 18;
const RESPONSE_RANGE = 54;
/** How many frequencies are looked at in each pixel of it, where the notches stand closer than those. */
const WITHIN = 8;
/** How many pixels apart the notches have to be to be drawn one by one. */
const CLOSE = 4;

const WHOLE: Travel = { ...FADER, snap: Math.round };
const pictureOf = (held: HTMLElement) => held.closest('.sweep-graph')!.getBoundingClientRect();
const plotOf = (held: HTMLElement) => pictureOf(held).height - 2 * PAD;

/** Where modulation takes a point: up and down, or with `across` sideways. `x` and `y` place a value in the picture. */
function PointSwing({ grip: { swing }, across, x, y }: { grip: GripState; across?: boolean; x: (value: number) => string; y: (value: number) => string }) {
  if (!swing) return null;
  // A calc() from one value's place to the other's, whichever way they lie.
  const from = across ? x : y;
  const apart = `max(${from(swing.high)} - ${from(swing.low)}, ${from(swing.low)} - ${from(swing.high)})`;
  const first = `min(${from(swing.high)}, ${from(swing.low)})`;
  const style: CSSProperties = across ? { left: first, width: apart, top: y(swing.low) } : { left: x(swing.low), top: first, height: apart };
  return (
    <>
      <span className={`grip-swing ${across ? 'point-swing-across' : 'point-swing'}`} style={style} />
      {swing.now !== undefined && (
        <span className={`grip-now ${across ? 'point-now-across' : 'point-swing'}`} style={{ left: x(swing.now), top: y(swing.now) }} />
      )}
    </>
  );
}

function ModulationEffectPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const answer = useCanvas();
  const edit = useNodeDrag(track.id, node.id, node.params);
  const analysis = useNodeAnalysis(track.id, node.id);
  const phase = (analysis?.meters as { phase?: number } | null | undefined)?.phase;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const on = (id: string) => value(id) >= 0.5;
  const set = (id: string, v: number) => {
    edit.begin([id]);
    edit.set({ [id]: v });
    edit.end();
  };

  const { type } = node;
  const chorus = type === NODE_TYPES.chorus;
  const phaser = type === NODE_TYPES.phaser;
  const throughZero = type === NODE_TYPES.flanger && on('throughZero');
  const synced = on('sync');
  const cycles = param('cycle').choices;
  const beats = cycles.map(noteBeats);
  const bpm = useDawg((s) => (s.project ? tempoMapOf(s.project).bpmAt(s.telemetry.positionBeats * 15360) : 120));
  const voices = voiceCount(type, { voices: chorus ? value('voices') : 1 });

  // The height of the picture in ms while something in it is dragged up or down, so that it stays under the pointer.
  const heldSpan = useRef<number | null>(null);
  const span = useRef(1);
  const middle = useGrip(track, node, param(phaser ? 'centre' : 'delay'), {
    axis: 'y',
    pixels: (held) => plotOf(held) * (phaser ? 1 : LONGEST / span.current),
    toShare: phaser ? hzToShare : (ms) => ms / LONGEST,
    fromShare: phaser ? shareToHz : (share) => share * LONGEST,
    snap: phaser ? Math.round : (ms) => (chorus ? Math.round(ms * 10) / 10 : Math.round(ms * 100) / 100),
  });
  const depth = useGrip(track, node, param('depth'), {
    axis: 'y',
    pixels: (held) => plotOf(held) * (phaser ? DEPTH_SHARE : middle.value / span.current),
    snap: Math.round,
  });
  // The end of the first cycle, further left the faster it is.
  const rate = useGrip(track, node, param(synced ? 'cycle' : 'rate'), {
    axis: 'x',
    pixels: (held) => (synced ? 1 : -1) * CYCLE_TRAVEL * (pictureOf(held).width - LEFT),
    toShare: synced ? (i) => 1 - rateToShare(bpm / 60 / beats[Math.round(i)]) : rateToShare,
    fromShare: synced ? (share) => nearestNote(beats, bpm / 60 / shareToRate(1 - share)) : shareToRate,
    snap: synced ? undefined : (hz) => Number(hz.toPrecision(3)),
  });
  const rateOf = (v: number) => (synced ? bpm / 60 / beats[Math.round(v)] : v);
  const cycle = cycleShare(rateOf(rate.value));
  const spread = useGrip(track, node, param('spread'), {
    axis: 'x',
    // Half a cycle, or half the gap between two voices, to the left.
    pixels: (held) => (-0.5 / voices) * cycle * (pictureOf(held).width - LEFT),
    snap: Math.round,
  });
  const feedback = useGrip(track, node, param('feedback'), WHOLE);
  const mix = useGrip(track, node, param('mix'), WHOLE);

  const params = {
    ...Object.fromEntries(info.params.map((p) => [p.id, value(p.id)])),
    [phaser ? 'centre' : 'delay']: middle.value,
    depth: depth.value,
    spread: spread.value,
    feedback: feedback.value,
    mix: mix.value,
  };
  const swept = (m: number, changed: Record<string, number> = {}) => sweepValue(type, { ...params, ...changed }, m);

  // Through zero the sweep is around the reference, and Delay is how far it can go.
  const middleAt = (v: number) => (throughZero ? REFERENCE_MS + v : v);
  const top = Math.max(middleAt(middle.value), swept(1));
  const fitting = sweepSpan(top);
  if (!middle.held && !depth.held) heldSpan.current = null;
  else if (heldSpan.current === null) heldSpan.current = span.current;
  // It gives way when the sweep would leave the picture.
  if (heldSpan.current !== null && top > heldSpan.current) heldSpan.current = fitting;
  span.current = heldSpan.current ?? fitting;
  const total = span.current;

  /** How far up the picture a delay or a frequency is, 0 to 1. */
  const up = (v: number) => (phaser ? hzToShare(v) : Math.min(1, Math.max(0, v / total)));
  const topAt = (v: number) => `(${PAD}px + ${1 - up(v)} * (100% - ${2 * PAD}px))`;
  const leftAt = (cyclesIn: number, width = cycle) => `(${LEFT}px + ${cyclesIn * width} * (100% - ${LEFT}px))`;
  const place = (left: string, top_: string): CSSProperties => ({ left: `calc${left}`, top: `calc${top_}` });
  // Where the right side's first voice is lowest.
  const lowAt = (degrees: number) => 0.75 - degrees / 360 / voices;

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width: w, height: h } = canvas.size;
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    const colours = [theme.toneLeft, theme.toneRight];
    const toY = (v: number) => PAD + (1 - up(v)) * (h - 2 * PAD);
    const cycleWidth = cycle * (w - LEFT);
    const line = (y: number) => {
      ctx.beginPath();
      ctx.moveTo(0, Math.round(y) + 0.5);
      ctx.lineTo(w, Math.round(y) + 0.5);
      ctx.stroke();
    };
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, w, h);
    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    for (const v of phaser ? [100, 1000, 10000] : [total / 2, total]) line(toY(v));

    if (throughZero) {
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = theme.textDim;
      line(toY(REFERENCE_MS));
      ctx.setLineDash([]);
    }

    // The right channel first, so the left one stays on top where they meet, and the voices the points are on brighter. What
    // comes after the first cycle is fainter.
    const shape = value('shape');
    for (const channel of [1, 0] as const) {
      ctx.strokeStyle = ctx.fillStyle = colours[channel];
      tapOffsets(type, params, channel).forEach((offset, voice) => {
        const at = (x: number) => toY(swept(lfoValue(shape, (x - LEFT) / cycleWidth + offset)));
        for (const [from, to, alpha] of [
          [LEFT, LEFT + cycleWidth, voice === 0 ? 1 : 0.5],
          [LEFT + cycleWidth, w, voice === 0 ? 0.35 : 0.2],
        ]) {
          ctx.globalAlpha = alpha;
          ctx.lineWidth = voice === 0 ? 2 : 1.25;
          ctx.beginPath();
          ctx.moveTo(from, at(from));
          for (let x = from + 1; x < to; x += 1) ctx.lineTo(x, at(x));
          ctx.lineTo(to, at(to));
          ctx.stroke();
        }
        ctx.globalAlpha = 1;
        if (phase === undefined) return;
        const x = LEFT + phase * cycleWidth;
        ctx.beginPath();
        ctx.arc(x, at(x), voice === 0 ? 4 : 3, 0, 2 * Math.PI);
        ctx.fill();
      });
    }

    ctx.font = font(theme, 'xs');
    ctx.textBaseline = 'alphabetic';
    ctx.textAlign = 'right';
    ctx.fillStyle = theme.textDim;
    if (phaser) for (const [hz, text] of [[100, '100'], [1000, '1k'], [10000, '10k']] as const) ctx.fillText(text, w - 3, toY(hz) - 2);
    else ctx.fillText(`${Number(total.toPrecision(3))} ms`, w - 3, PAD + 11);
    ctx.textAlign = 'left';
  });

  // What comes out of a frequency now, on each side.
  const spectrum = analysis?.spectrum ?? null;
  useLayoutEffect(() => {
    const ctx = answer.context();
    const { width: w, height: h } = answer.size;
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    drawFrequencyGrid(ctx, answer.size, theme, RESPONSE_RANGE / 2, RESPONSE_RANGE);
    drawSpectrum(ctx, answer.size, theme, spectrum);
    const toY = (db: number) => Math.min(h, Math.max(0, ((RESPONSE_TOP - db) / RESPONSE_RANGE) * h));
    ctx.lineWidth = 1.5;
    for (const channel of [1, 0] as const) {
      const tap = swept(lfoValue(value('shape'), (phase ?? 0) + tapOffsets(type, params, channel)[0]));
      ctx.strokeStyle = channel === 0 ? theme.toneLeft : theme.toneRight;
      ctx.beginPath();
      // Through the highest and the lowest in each pixel, so that close notches fill it instead of being missed; from where
      // they do, it is fainter.
      let filled = false;
      for (let x = 0; x < w; x += 1) {
        if (!filled && !phaser && (xToFreq(x + CLOSE, w) - xToFreq(x, w)) * tap > 1000) {
          filled = true;
          ctx.stroke();
          ctx.beginPath();
          ctx.globalAlpha = 0.35;
        }
        const levels = Array.from({ length: WITHIN }, (_, i) => effectResponseDb(type, params, tap, xToFreq(x + i / WITHIN, w)));
        const ends = [Math.max(...levels), Math.min(...levels)];
        if (levels[0] < levels[WITHIN - 1]) ends.reverse();
        ends.forEach((db, i) => ctx[x + i === 0 ? 'moveTo' : 'lineTo'](x + i / 2, toY(db)));
      }
      ctx.stroke();
      ctx.globalAlpha = 1;
    }
  });

  const choice = (id: string, title: string, label?: string) => (
    <label className="field">
      {label && <span>{label}</span>}
      <select value={Math.round(value(id))} title={title} onChange={(e) => set(id, Number(e.target.value))}>
        {param(id).choices.map((name, i) => (
          <option key={name} value={i}>
            {name}
          </option>
        ))}
      </select>
    </label>
  );

  return (
    <div className="device-panel modfx-panel dense-controls">
      <div className="modfx-main">
        <div className="modfx-header">
          <div className="segmented toggles">
            <button
              className={synced ? 'active' : ''}
              title="Sync: the LFO's cycle follows the tempo"
              aria-label="Sync"
              onClick={() => set('sync', synced ? 0 : 1)}
            >
              <Music size={13} />
            </button>
          </div>
          {synced && choice('cycle', "The LFO's cycle as a note length")}
          <div className="segmented" title="The LFO's shape">
            {param('shape').choices.map((name, i) => (
              <button key={name} className={Math.round(value('shape')) === i ? 'active' : ''} title={name} aria-label={name} onClick={() => set('shape', i)}>
                {glyphFor(name) ?? name}
              </button>
            ))}
          </div>
          {chorus && (
            <div className="field">
              <span>Voices</span>
              <div className="segmented" title="How many voices each side has">
                {[1, 2, 3, 4].map((count) => (
                  <button key={count} className={voices === count ? 'active' : ''} aria-label={`${count} voices`} onClick={() => set('voices', count)}>
                    {count}
                  </button>
                ))}
              </div>
            </div>
          )}
          {phaser && choice('stages', 'How many allpass stages: half as many notches', 'Stages')}
          {type === NODE_TYPES.flanger && (
            <div className="segmented toggles">
              <button
                className={throughZero ? 'active' : ''}
                title="Sweep through zero against a 5 ms reference (adds 5 ms of latency)"
                onClick={() => set('throughZero', throughZero ? 0 : 1)}
              >
                Through-zero
              </button>
            </div>
          )}
        </div>
        <div className="sweep-graph">
          <canvas ref={canvas.ref} />
          <PointSwing grip={middle} x={() => `calc${leftAt(0)}`} y={(v) => `calc${topAt(middleAt(v))}`} />
          <PointSwing grip={depth} x={() => `calc${leftAt(0.25)}`} y={(v) => `calc${topAt(swept(1, { depth: v }))}`} />
          <PointSwing grip={spread} across x={(v) => `calc${leftAt(lowAt(v))}`} y={() => `calc${topAt(swept(-1))}`} />
          <PointSwing grip={rate} across x={(v) => `calc${leftAt(1, cycleShare(rateOf(v)))}`} y={() => '50%'} />
          <Grip
            grip={rate}
            className={`grip-edge ${cycle > 0.55 ? 'leftwards' : ''}`}
            style={{ left: `calc${leftAt(1)}` }}
            bodyClass="grip-edge-body"
            beside={
              <span className="grip-tag">
                {synced ? 'Cycle' : 'Rate'} <GripValue grip={rate} />
              </span>
            }
          />
          <CurvePoint grip={middle} name={phaser ? 'Centre' : 'Delay'} style={place(leftAt(0), topAt(middleAt(middle.value)))} side="below-right" />
          <CurvePoint grip={depth} name="Depth" style={place(leftAt(0.25), topAt(swept(1)))} side="right" />
          <CurvePoint grip={spread} name="Spread" style={place(leftAt(lowAt(spread.value)), topAt(swept(-1)))} side="right" />
        </div>
      </div>
      {!chorus && (
        <div className="answer-graph spectrum-graph" title="What the sweep does to each side now, over the spectrum that comes out">
          <canvas ref={answer.ref} />
        </div>
      )}
      <Fader grip={feedback} name="Feedback" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}

export const ChorusPanel = ModulationEffectPanel;
export const FlangerPanel = ModulationEffectPanel;
export const PhaserPanel = ModulationEffectPanel;
