import { useLayoutEffect } from 'react';
import { font, readTheme, type Theme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useDawg } from '../store/store';
import { bitsText, holdRate, rateText, scope, SCOPE_HZ, transfer } from './bitCrusher';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import { ParamChoice, ParamToggle } from './ParamButtons';
import type { PanelProps } from './panels';

// The Bit Crusher's panel (docs/design/bit-crusher.md, section 4), from left to right as the signal goes: Drive as a fader; the
// quantiser's staircase, output over input from -1 to 1 through Drive, the clip and the bias, with the depth up its side and the
// bias along its foot (Grip.tsx); one cycle of a 220 Hz test tone, dry and crushed, with the rate along its foot and the jitter
// up its side; and Out and Mix as faders. The choices that change a picture stand over it.

const FALLBACK_RATE = 48000;

const tenths = (value: number) => Math.round(value * 10) / 10;
const DECIBELS: Travel = { ...FADER, snap: tenths };
const WHOLE: Travel = { ...FADER, snap: Math.round };
const BITS = edgeTravel('left', tenths);
const BIAS = edgeTravel('foot', Math.round);
const RATE = edgeTravel('foot', (hz) => Number(hz.toPrecision(3)));
const NOTE = edgeTravel('foot', Math.round);
const JITTER = edgeTravel('right', Math.round);

type Context = CanvasRenderingContext2D;

/** The transfer curve, both axes -1 to 1, over the identity. */
function drawStaircase(ctx: Context, theme: Theme, width: number, height: number, params: Record<string, number>) {
  const toX = (x: number) => ((x + 1) / 2) * width;
  const toY = (y: number) => height - ((y + 1) / 2) * height;
  ctx.fillStyle = theme.bg;
  ctx.fillRect(0, 0, width, height);
  ctx.lineWidth = 1;
  ctx.strokeStyle = theme.border;
  ctx.globalAlpha = 0.6;
  ctx.beginPath();
  ctx.moveTo(Math.round(toX(0)) + 0.5, 0);
  ctx.lineTo(Math.round(toX(0)) + 0.5, height);
  ctx.moveTo(0, Math.round(toY(0)) + 0.5);
  ctx.lineTo(width, Math.round(toY(0)) + 0.5);
  ctx.stroke();
  ctx.globalAlpha = 1;
  ctx.setLineDash([3, 3]);
  ctx.strokeStyle = theme.textDim;
  ctx.beginPath();
  ctx.moveTo(toX(-1), toY(-1));
  ctx.lineTo(toX(1), toY(1));
  ctx.stroke();
  ctx.setLineDash([]);

  // Two points per pixel, drawn as steps: each value holds until the next.
  const points = Math.max(2, Math.ceil(width * 2));
  const levels = Array.from({ length: points + 1 }, (_, i) => transfer(-1 + (2 * i) / points, params));
  strokeSteps(ctx, theme, levels, (i) => (i / points) * width, toY);
}

/** One cycle of the test tone, the dry wave dim, the crushed one in the accent colour. */
function drawScope(ctx: Context, theme: Theme, width: number, height: number, params: Record<string, number>, sampleRate: number) {
  const { dry, wet } = scope(params, sampleRate);
  const toX = (i: number) => (i / dry.length) * width;
  const toY = (v: number) => height / 2 - v * (height / 2 - 4);
  ctx.fillStyle = theme.bg;
  ctx.fillRect(0, 0, width, height);
  ctx.lineWidth = 1;
  ctx.strokeStyle = theme.border;
  ctx.globalAlpha = 0.6;
  ctx.beginPath();
  ctx.moveTo(0, Math.round(toY(0)) + 0.5);
  ctx.lineTo(width, Math.round(toY(0)) + 0.5);
  ctx.stroke();
  ctx.globalAlpha = 1;
  ctx.strokeStyle = theme.textDim;
  ctx.beginPath();
  dry.forEach((v, i) => (i === 0 ? ctx.moveTo(toX(i), toY(v)) : ctx.lineTo(toX(i), toY(v))));
  ctx.stroke();
  strokeSteps(ctx, theme, [...wet, wet[wet.length - 1]], toX, toY);
  if (width < 110 || height < 60) return;
  ctx.fillStyle = theme.textDim;
  ctx.font = font(theme, 'xs');
  ctx.textAlign = 'right';
  ctx.fillText(`${SCOPE_HZ} Hz${params.smooth >= 0.5 ? ' · Smooth not drawn' : ''}`, width - 4, 12);
  ctx.textAlign = 'left';
}

/** A line that holds each value until the next. */
function strokeSteps(ctx: Context, theme: Theme, values: number[], toX: (i: number) => number, toY: (v: number) => number) {
  ctx.beginPath();
  values.forEach((v, i) => {
    if (i > 0) ctx.lineTo(toX(i), toY(values[i - 1]));
    if (i === 0) ctx.moveTo(toX(0), toY(v));
    else ctx.lineTo(toX(i), toY(v));
  });
  ctx.strokeStyle = theme.accent;
  ctx.lineWidth = 2;
  ctx.stroke();
}

export function BitCrusherPanel({ track, node, info }: PanelProps) {
  const staircase = useCanvas();
  const wave = useCanvas();
  const audio = useDawg((s) => s.audio);
  const sampleRate = audio.open && audio.sampleRate ? audio.sampleRate : FALLBACK_RATE;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const drive = useGrip(track, node, param('drive'), DECIBELS);
  const bits = useGrip(track, node, param('bits'), BITS);
  const bias = useGrip(track, node, param('bias'), BIAS);
  const rate = useGrip(track, node, param('rate'), RATE);
  const note = useGrip(track, node, param('note'), NOTE);
  const jitter = useGrip(track, node, param('jitter'), JITTER);
  const output = useGrip(track, node, param('output'), DECIBELS);
  const mix = useGrip(track, node, param('mix'), WHOLE);
  const params: Record<string, number> = {
    ...Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default])),
    drive: drive.value,
    bits: bits.value,
    bias: bias.value,
    rate: rate.value,
    note: note.value,
  };
  const held = rateText(holdRate(params), sampleRate);

  useLayoutEffect(() => {
    const stairs = staircase.context();
    if (stairs) drawStaircase(stairs, readTheme(), staircase.size.width, staircase.size.height, params);
    const tone = wave.context();
    if (tone) drawScope(tone, readTheme(), wave.size.width, wave.size.height, params, sampleRate);
  });

  const switches = { track, node };
  return (
    <div className="device-panel shaper-panel dense-controls">
      <Fader grip={drive} name="Drive" />
      <div className="crusher-view">
        <div className="shaper-header">
          <ParamChoice {...switches} param={param('clip')} label="Clip" />
          <ParamChoice {...switches} param={param('quantiser')} label="Quantiser" />
          <ParamToggle {...switches} param={param('dither')} label="Dither" hint="noise before the quantiser, which turns its distortion into hiss" />
        </div>
        <div className="crusher-plot edged">
          <canvas ref={staircase.ref} />
          <EdgePoint grip={bits} name="Bits" edge="left" text={bitsText(bits.value, params.quantiser >= 0.5)} />
          <EdgePoint grip={bias} name="Bias" edge="foot" />
        </div>
      </div>
      <div className="crusher-view">
        <div className="shaper-header">
          <ParamChoice {...switches} param={param('rateMode')} label="Rate in" />
          <ParamToggle {...switches} param={param('antiAlias')} label="Anti-alias" hint="a low-pass at 0.45 × the rate before the hold (less fold-back)" />
          <ParamToggle {...switches} param={param('smooth')} label="Smooth" hint="a low-pass at 0.45 × the rate after the quantiser (rounds the steps)" />
        </div>
        <div className="crusher-plot edged">
          <canvas ref={wave.ref} />
          {params.rateMode >= 0.5 ? (
            <EdgePoint key="note" grip={note} name="Note" edge="foot" text={`${tenths(note.value)} st · ${held}`} />
          ) : (
            <EdgePoint key="rate" grip={rate} name="Rate" edge="foot" text={held} />
          )}
          <EdgePoint grip={jitter} name="Jitter" edge="right" />
        </div>
      </div>
      <Fader grip={output} name="Out" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
