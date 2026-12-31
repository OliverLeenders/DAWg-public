import { useLayoutEffect, useRef } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useNodeAnalysis, useNodeDrag, useResponse } from './analysis';
import { CompressorHistory, type CompressorMeters } from './CompressorHistory';
import { CurvePoint, type NameSide } from './CurvePoint';
import { RATIO_AT_DB, ratioToShare, shareToRatio } from './dynamicsCurves';
import { MIN_CURVE, useCurveLayout } from './dynamicsLayout';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import { Knob } from './Knob';
import { drawLevelDot } from './panelDraw';
import type { PanelProps } from './panels';
import { SidechainSection } from './SidechainSection';

// The compressor's panel (docs/design/phase11-faust-panels.md, P4): the transfer curve with the threshold and the ratio on it as
// points to drag, typed into like every value (Grip.tsx), and the level as a dot; a level history beside it (a gain-reduction
// meter instead when the card is narrow); attack and release as knobs; the sidechain; and at the right the makeup as a fader with
// the level that comes out, and the mix. The curve is the compression alone, so neither of those two moves it.

const MIN_DB = -60;
const MAX_DB = 6;
const RANGE = MAX_DB - MIN_DB;
const percent = (share: number) => `${share * 100}%`;
const across = (db: number) => (db - MIN_DB) / RANGE;
const curveOf = (held: HTMLElement) => held.closest('.transfer-curve')!.getBoundingClientRect();
const round = (value: number) => Math.round(value * 10) / 10;

/** The threshold goes sideways with the level that comes in. */
const THRESHOLD: Travel = { axis: 'x', pixels: (held) => (curveOf(held).width * -MIN_DB) / RANGE, snap: round };
const MIX: Travel = { ...FADER, snap: Math.round };

export function CompressorPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const edit = useNodeDrag(track.id, node.id, node.params);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const panel = useRef<HTMLDivElement>(null);
  const fit = useCurveLayout(panel);
  const meters = (useNodeAnalysis(track.id, node.id)?.meters ?? null) as CompressorMeters | null;

  const threshold = useGrip(track, node, param('threshold'), THRESHOLD);
  // The ratio goes down with the output it leaves above the threshold.
  const most = param('ratio').max;
  const reach = (RATIO_AT_DB - threshold.value) * (1 - 1 / most);
  const ratio = useGrip(track, node, param('ratio'), {
    axis: 'y',
    pixels: (held) => -Math.max(40, (curveOf(held).height * reach) / RANGE),
    toShare: (v) => ratioToShare(v, most),
    fromShare: (share) => shareToRatio(share, most),
    snap: round,
  });
  const makeup = useGrip(track, node, param('makeup'), { ...FADER, snap: round });
  const mix = useGrip(track, node, param('mix'), MIX);

  const curve = useResponse(node.type, {
    ...Object.fromEntries(info.params.map((p) => [p.id, value(p.id)])),
    threshold: threshold.value,
    ratio: ratio.value,
    makeup: 0,
  });
  const outputAt = (inputDb: number) => {
    if (!curve) return inputDb;
    const i = Math.round((inputDb - curve.x[0]) / (curve.x[1] - curve.x[0]));
    return curve.y[Math.min(curve.y.length - 1, Math.max(0, i))];
  };
  /** How far down the curve's square a level is. */
  const down = (db: number) => percent(1 - across(db));
  const outputFor = (r: number) => threshold.value + (RATIO_AT_DB - threshold.value) / r;

  // The names go where the curve isn't: the threshold's left of it, above the line of equal levels, as long as there is room; the
  // ratio's under its end, unless that is far down.
  const thresholdSide: NameSide = threshold.value >= -35 ? 'left' : threshold.value >= -50 ? 'below-right' : 'above-right';
  const ratioSide: NameSide = outputFor(ratio.value) > -30 ? 'below-left' : 'above-left';

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width: s } = canvas.size;
    if (!ctx || s < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const toX = (db: number) => across(db) * s;
    const toY = (db: number) => s - across(db) * s;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, s, s);
    ctx.lineWidth = 1;
    ctx.font = font(theme, 'xs');
    for (let db = -54; db <= 0; db += 6) {
      ctx.strokeStyle = theme.border;
      ctx.globalAlpha = db === 0 ? 1 : 0.45;
      ctx.beginPath();
      ctx.moveTo(Math.round(toX(db)) + 0.5, 0);
      ctx.lineTo(Math.round(toX(db)) + 0.5, s);
      ctx.moveTo(0, Math.round(toY(db)) + 0.5);
      ctx.lineTo(s, Math.round(toY(db)) + 0.5);
      ctx.stroke();
      ctx.globalAlpha = 1;
    }
    ctx.fillStyle = theme.textDim;
    ctx.fillText('in', s - 14, s - 5);
    ctx.fillText('out', 4, 12);

    // Unity, then the curve.
    ctx.setLineDash([3, 3]);
    ctx.strokeStyle = theme.textDim;
    ctx.beginPath();
    ctx.moveTo(0, s);
    ctx.lineTo(s, 0);
    ctx.stroke();
    ctx.setLineDash([]);
    if (curve) {
      ctx.beginPath();
      curve.x.forEach((x, i) => (i === 0 ? ctx.moveTo(toX(x), toY(curve.y[i])) : ctx.lineTo(toX(x), toY(curve.y[i]))));
      ctx.strokeStyle = theme.accent;
      ctx.lineWidth = 2;
      ctx.stroke();
    }

    // The signal: the level that comes in, and what the compression makes of it.
    if (meters && meters.input > MIN_DB) {
      const input = Math.min(MAX_DB, meters.input);
      drawLevelDot(ctx, theme, toX(input), toY(Math.max(MIN_DB, input + meters.reduction)));
    }
  });

  const reduction = Math.max(-24, Math.min(0, meters?.reduction ?? 0));
  const toggle = (id: string) => {
    edit.begin([id]);
    edit.set({ [id]: value(id) > 0.5 ? 0 : 1 });
    edit.end();
  };

  return (
    <div ref={panel} className={`device-panel compressor-panel dense-controls fit-${fit.mode}`}>
      <div className="panel-main">
        <div className={`transfer-curve ${fit.curve < MIN_CURVE ? 'small' : ''}`} style={{ width: fit.curve, height: fit.curve }}>
          <canvas ref={canvas.ref} />
          {threshold.swing && (
            <span
              className="grip-swing across"
              style={{ left: percent(across(threshold.swing.low)), right: percent(1 - across(threshold.swing.high)) }}
            />
          )}
          {threshold.swing?.now !== undefined && <span className="grip-now across" style={{ left: percent(across(threshold.swing.now)) }} />}
          {ratio.swing && (
            <span
              className="grip-swing point-swing"
              style={{ left: percent(across(RATIO_AT_DB)), top: down(outputFor(ratio.swing.low)), bottom: percent(across(outputFor(ratio.swing.high))) }}
            />
          )}
          {ratio.swing?.now !== undefined && (
            <span className="grip-now point-swing" style={{ left: percent(across(RATIO_AT_DB)), top: down(outputFor(ratio.swing.now)) }} />
          )}
          <CurvePoint
            grip={threshold}
            name="Threshold"
            side={thresholdSide}
            style={{ left: percent(across(threshold.value)), top: down(outputAt(threshold.value)) }}
          />
          <CurvePoint
            grip={ratio}
            name="Ratio"
            side={ratioSide}
            style={{ left: percent(across(RATIO_AT_DB)), top: down(outputAt(RATIO_AT_DB)) }}
          />
        </div>
      </div>
      <CompressorHistory
        meters={meters}
        threshold={threshold.value}
        keyed={value('detector') > 0.5}
        onThreshold={{ begin: threshold.edit.begin, set: threshold.edit.drag, end: threshold.edit.end }}
      />
      <div className="gr-meter" title={`Gain reduction ${reduction.toFixed(1)} dB`}>
        <div className="gr-meter-track">
          <div className="gr-meter-fill" style={{ height: `${(-reduction / 24) * 100}%` }} />
        </div>
        <span>GR</span>
      </div>
      <div className="panel-sections compressor-timing">
        {['attack', 'release'].map((id) => (
          <Knob key={id} track={track} node={node} param={param(id)} />
        ))}
      </div>
      <SidechainSection track={track} node={node} param={param} value={value} toggle={toggle} keyLateMs={meters?.keyLateMs ?? 0} />
      <div className="panel-faders">
        <Fader grip={makeup} name="Out" level={meters?.output ?? -120} />
        <Fader grip={mix} name="Mix" />
      </div>
    </div>
  );
}
