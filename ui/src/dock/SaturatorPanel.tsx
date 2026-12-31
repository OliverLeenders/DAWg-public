import { useLayoutEffect } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useNodeAnalysis, useResponse } from './analysis';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER, levelDb } from './Fader';
import { useGrip, type Travel } from './Grip';
import { drawLevelDot, shaperDot } from './panelDraw';
import { OVERSAMPLING, ParamChoice } from './ParamButtons';
import type { PanelProps } from './panels';

// The saturator's panel (docs/design/saturator.md, W9), from left to right as the signal goes: Drive as a fader with the level
// that comes in, the static transfer curve, output over input from -1 to 1, with the bias on its foot (Grip.tsx), and Out and
// Mix as faders. The curve is the saturation alone, so neither of those two moves it. Drive keeps small signals at unity, so
// loud ones come out quieter as it rises (at most 1 / gain): the output axis follows the curve's peak, named in the corner,
// so the shape stays readable at any drive. A dot marks the input level on the curve, as on the compressor.

const DECIBELS: Travel = { ...FADER, snap: (db) => Math.round(db * 10) / 10 };
const WHOLE: Travel = { ...FADER, snap: Math.round };
const BIAS = edgeTravel('foot', Math.round);

export function SaturatorPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const drive = useGrip(track, node, param('drive'), DECIBELS);
  const bias = useGrip(track, node, param('bias'), BIAS);
  const output = useGrip(track, node, param('output'), DECIBELS);
  const mix = useGrip(track, node, param('mix'), WHOLE);
  const curve = useResponse(node.type, { drive: drive.value, bias: bias.value, output: 0, mix: 100 });
  const level = (useNodeAnalysis(track.id, node.id)?.meters as { input?: number } | null | undefined)?.input;

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const { width, height } = canvas.size;
    const range = curve ? outputRange(curve.y) : 1;
    const toX = (x: number) => ((x + 1) / 2) * width;
    const toY = (y: number) => height - ((y / range + 1) / 2) * height;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, width, height);

    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    for (const v of [-0.5, 0, 0.5]) {
      ctx.globalAlpha = v === 0 ? 1 : 0.45;
      ctx.beginPath();
      ctx.moveTo(Math.round(toX(v)) + 0.5, 0);
      ctx.lineTo(Math.round(toX(v)) + 0.5, height);
      ctx.moveTo(0, Math.round(toY(v * range)) + 0.5);
      ctx.lineTo(width, Math.round(toY(v * range)) + 0.5);
      ctx.stroke();
    }
    ctx.globalAlpha = 1;
    ctx.fillStyle = theme.textDim;
    ctx.font = font(theme, 'xs');
    ctx.fillText(`out ±${range < 1 ? range.toFixed(2) : range.toFixed(1)}`, 4, 12);

    // Unity for reference, then the curve, both clipped to the plot.
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, width, height);
    ctx.clip();
    ctx.setLineDash([3, 3]);
    ctx.strokeStyle = theme.textDim;
    ctx.beginPath();
    ctx.moveTo(toX(-1), toY(-1));
    ctx.lineTo(toX(1), toY(1));
    ctx.stroke();
    ctx.setLineDash([]);
    if (curve) {
      ctx.beginPath();
      curve.x.forEach((x, i) => (i === 0 ? ctx.moveTo(toX(x), toY(curve.y[i])) : ctx.lineTo(toX(x), toY(curve.y[i]))));
      ctx.strokeStyle = theme.accent;
      ctx.lineWidth = 2;
      ctx.stroke();
    }

    // The signal: the input level on the curve, as on the compressor.
    const dot = shaperDot(curve, level);
    if (dot) drawLevelDot(ctx, theme, toX(dot.x), toY(dot.y));
    ctx.restore();
  });

  return (
    <div className="device-panel shaper-panel dense-controls">
      <Fader grip={drive} name="Drive" level={levelDb(level)} />
      <div className="shaper-main">
        <div className="shaper-header">
          <ParamChoice track={track} node={node} param={param('oversampling')} label={OVERSAMPLING} />
        </div>
        <div className="shaper-plot edged">
          <canvas ref={canvas.ref} />
          <EdgePoint grip={bias} name="Bias" edge="foot" />
        </div>
      </div>
      <Fader grip={output} name="Out" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}

/** The output axis's half-range: the curve's peak, rounded up to a step of 0.05 below 1 and 0.5 above, so it doesn't
    jump with every small change. */
export function outputRange(y: number[]): number {
  const peak = Math.max(...y.map(Math.abs));
  const step = peak < 1 ? 0.05 : 0.5;
  return Math.max(step, Math.ceil(peak / step - 1e-9) * step);
}
