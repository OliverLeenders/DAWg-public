import { useLayoutEffect } from 'react';
import { readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useNodeAnalysis, useResponse } from './analysis';
import { CurvePoint } from './CurvePoint';
import { Fader, FADER, levelDb } from './Fader';
import { useGrip, type Travel } from './Grip';
import { LevelLine } from './LevelLine';
import { drawLevelDot, shaperDot } from './panelDraw';
import { OVERSAMPLING, ParamChoice } from './ParamButtons';
import type { PanelProps } from './panels';

// The clipper's panel (docs/design/clipper.md, C10), laid out like the saturator's: Drive as a fader with the level that comes
// in; the static transfer curve, output over input from -1 to 1 (before Drive, so Drive moves the knee inwards), whose
// ceiling is a line to drag up and down and whose knee a point where the curve begins to bend, dragged sideways (Grip.tsx);
// a meter of how much is clipped off; and Out and Mix as faders. The curve is the clipping alone, so neither of those two
// moves it. A dot marks the input level on the curve, as on the compressor.

/** The meter's range: how much clipped off it shows, in dB. */
export const METER_RANGE_DB = 12;

const DECIBELS: Travel = { ...FADER, snap: (db) => Math.round(db * 10) / 10 };
const WHOLE: Travel = { ...FADER, snap: Math.round };
const plotOf = (held: HTMLElement) => held.closest('.shaper-plot')!.getBoundingClientRect();
const percent = (share: number) => `${share * 100}%`;

/** The ceiling goes up and down with its level, over the upper half of the plot. */
const CEILING: Travel = {
  axis: 'y',
  pixels: (held) => plotOf(held).height / 2,
  toShare: ceilingLevel,
  fromShare: (share) => 20 * Math.log10(Math.max(1e-3, share)),
  snap: (db) => Math.round(db * 10) / 10,
};

export function ClipperPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const meters = useNodeAnalysis(track.id, node.id)?.meters as { over?: number; input?: number } | null | undefined;
  const over = meters?.over ?? 0;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const drive = useGrip(track, node, param('drive'), DECIBELS);
  const ceilingGrip = useGrip(track, node, param('ceiling'), CEILING);
  const ceiling = ceilingLevel(ceilingGrip.value);
  // The input that reaches the ceiling, where the hard clip's corner is; with little drive it is beyond the plot.
  const corner = Math.min(1, ceiling / ceilingLevel(drive.value));
  const knee = useGrip(track, node, param('knee'), {
    axis: 'x',
    pixels: (held) => -Math.max(40, (corner * plotOf(held).width) / 2),
    snap: Math.round,
  });
  const output = useGrip(track, node, param('output'), DECIBELS);
  const mix = useGrip(track, node, param('mix'), WHOLE);
  const curve = useResponse(node.type, { drive: drive.value, ceiling: ceilingGrip.value, knee: knee.value, output: 0, mix: 100 });

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const { width, height } = canvas.size;
    const toX = (x: number) => ((x + 1) / 2) * width;
    const toY = (y: number) => height - ((y + 1) / 2) * height;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, width, height);

    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    for (const v of [-0.5, 0, 0.5]) {
      ctx.globalAlpha = v === 0 ? 1 : 0.45;
      ctx.beginPath();
      ctx.moveTo(Math.round(toX(v)) + 0.5, 0);
      ctx.lineTo(Math.round(toX(v)) + 0.5, height);
      ctx.moveTo(0, Math.round(toY(v)) + 0.5);
      ctx.lineTo(width, Math.round(toY(v)) + 0.5);
      ctx.stroke();
    }
    ctx.globalAlpha = 1;

    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, width, height);
    ctx.clip();
    // Unity for reference, the ceiling, then the curve.
    ctx.setLineDash([3, 3]);
    ctx.strokeStyle = theme.textDim;
    ctx.beginPath();
    ctx.moveTo(toX(-1), toY(-1));
    ctx.lineTo(toX(1), toY(1));
    ctx.stroke();
    ctx.strokeStyle = over > 0 ? theme.accent : theme.textDim;
    ctx.beginPath();
    for (const level of [ceiling, -ceiling]) {
      ctx.moveTo(0, Math.round(toY(level)) + 0.5);
      ctx.lineTo(width, Math.round(toY(level)) + 0.5);
    }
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
    const dot = shaperDot(curve, meters?.input);
    if (dot) drawLevelDot(ctx, theme, toX(dot.x), toY(dot.y));
    ctx.restore();
  });

  // Where a level is in the plot, and where the curve begins to bend.
  const down = (level: number) => `clamp(6px, ${percent((1 - level) / 2)}, calc(100% - 6px))`;
  const bendAt = (value: number) => corner * (1 - value / 100);
  const across = (input: number) => `clamp(6px, ${percent((1 + input) / 2)}, calc(100% - 6px))`;
  const bend = bendAt(knee.value);
  const bendLevel = clipped(bend * ceilingLevel(drive.value), ceiling, knee.value);

  return (
    <div className="device-panel shaper-panel dense-controls">
      <Fader grip={drive} name="Drive" level={levelDb(meters?.input)} />
      <div className="shaper-main">
        <div className="shaper-header">
          <ParamChoice track={track} node={node} param={param('oversampling')} label={OVERSAMPLING} />
        </div>
        <div className="shaper-plot">
          <canvas ref={canvas.ref} />
          <LevelLine grip={ceilingGrip} name="Ceiling" at={(db) => (1 - ceilingLevel(db)) / 2} />
          {knee.swing && (
            <span
              className="grip-swing point-swing-across"
              style={{ left: across(bendAt(knee.swing.high)), top: down(bendLevel), width: percent((corner * (knee.swing.high - knee.swing.low)) / 200) }}
            />
          )}
          {knee.swing?.now !== undefined && <span className="grip-now point-now-across" style={{ left: across(bendAt(knee.swing.now)), top: down(bendLevel) }} />}
          <CurvePoint grip={knee} name="Knee" style={{ left: across(bend), top: down(bendLevel) }} side={bend > 0.4 ? 'below-left' : 'below-right'} />
        </div>
      </div>
      <div className="gr-meter" title={overReadout(over)}>
        <div className="gr-meter-track">
          <div className="gr-meter-fill" style={{ height: percent(meterFraction(over)) }} />
        </div>
        <span>Clip</span>
      </div>
      <Fader grip={output} name="Out" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}

/** The ceiling, or Drive's gain, as a linear level. */
export function ceilingLevel(db: number): number {
  return Math.pow(10, db / 20);
}

/** What the curve makes of a driven input of 0 or more, as the engine does (C3): a line, a quadratic knee, and the ceiling. */
export function clipped(input: number, ceiling: number, kneePercent: number): number {
  const width = (kneePercent / 100) * ceiling;
  const from = ceiling - width;
  if (input <= from) return input;
  if (input < ceiling + width) return input - (input - from) ** 2 / (4 * width);
  return ceiling;
}

/** How full the meter is, 0 to 1, for a clip amount in dB. */
export function meterFraction(overDb: number): number {
  return Math.min(1, Math.max(0, overDb / METER_RANGE_DB));
}

/** The meter's tooltip: the clip amount, or a dash when nothing clips. */
export function overReadout(overDb: number): string {
  return overDb < 0.05 ? 'Clip —' : `Clip ${overDb.toFixed(1)} dB`;
}
