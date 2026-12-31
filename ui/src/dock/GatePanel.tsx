import { useLayoutEffect, useRef } from 'react';
import { NODE_TYPES } from '../bridge/protocol';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { Segmented } from '../ui/controls';
import { useNodeAnalysis, useNodeDrag } from './analysis';
import { CompressorHistory, type CompressorMeters } from './CompressorHistory';
import { CurvePoint } from './CurvePoint';
import { CLOSED_DB, expanderGainChangeDb, gateCloseDb, gateFloorDb } from './dynamicsCurves';
import { MIN_CURVE, useCurveLayout } from './dynamicsLayout';
import { useGrip, type Travel } from './Grip';
import { Knob } from './Knob';
import { drawLevelDot } from './panelDraw';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { SidechainSection } from './SidechainSection';

// The Gate's and the Expander's panel (docs/design/gate-expander.md, N14), laid out as the Compressor's: the transfer
// curve with its parameters on it as points to drag, typed into like every value (Grip.tsx), the level history (or a
// gain-reduction meter when narrow), the timing knobs, the detector and the Sidechain column.
//
// Gate: the open path (unity above the close threshold) and the closed path (the range's floor below the open
// threshold), joined by the two thresholds, the hysteresis loop. The threshold is at the top of its line and the hysteresis at
// the foot of the other, so the two are apart however close the lines are. Expander: its curve with the knee, the range as a
// dashed line, and the ratio on the curve below the threshold. On both the range is the floor's height at 0 dB in.

const MIN_DB = CLOSED_DB;
const MAX_DB = 6;
const RANGE = MAX_DB - MIN_DB;
const percent = (share: number) => `${share * 100}%`;
const across = (db: number) => (Math.max(MIN_DB, db) - MIN_DB) / RANGE;
/** How far down the curve's square a level is; a point keeps clear of its edges with `inside`. */
const down = (db: number) => percent(1 - across(db));
const inside = (db: number) => `clamp(6px, ${down(db)}, calc(100% - 8px))`;
const insideX = (db: number) => `clamp(6px, ${percent(across(db))}, calc(100% - 6px))`;
const curveOf = (held: HTMLElement) => held.closest('.transfer-curve')!.getBoundingClientRect();
const round = (value: number) => Math.round(value * 10) / 10;

/** The threshold goes sideways with the level that comes in, and the hysteresis away from it. */
const THRESHOLD: Travel = { axis: 'x', pixels: (held) => (curveOf(held).width * -MIN_DB) / RANGE, snap: round };
/** The range goes up and down with the floor. */
const FLOOR: Travel = { axis: 'y', pixels: (held) => (curveOf(held).height * -MIN_DB) / RANGE, snap: round };
/** How far below the threshold the ratio is taken hold of. */
const RATIO_BELOW = 15;

interface GateMeters extends CompressorMeters {
  /** The Gate is open or holding. */
  open?: boolean;
}

function drawArrow(ctx: CanvasRenderingContext2D, x: number, from: number, to: number) {
  const dir = Math.sign(to - from) || 1;
  ctx.beginPath();
  ctx.moveTo(x, from);
  ctx.lineTo(x, to);
  ctx.stroke();
  if (Math.abs(to - from) < 10) return;
  const mid = (from + to) / 2;
  ctx.beginPath();
  ctx.moveTo(x - 4, mid - 4 * dir);
  ctx.lineTo(x, mid + 2 * dir);
  ctx.lineTo(x + 4, mid - 4 * dir);
  ctx.stroke();
}

export function GatePanel({ track, node, info }: PanelProps) {
  const isGate = node.type === NODE_TYPES.gate;
  const canvas = useCanvas();
  const edit = useNodeDrag(track.id, node.id, node.params);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const meters = (useNodeAnalysis(track.id, node.id)?.meters ?? null) as GateMeters | null;
  const panel = useRef<HTMLDivElement>(null);
  const fit = useCurveLayout(panel);

  const threshold = useGrip(track, node, param('threshold'), THRESHOLD);
  const range = useGrip(track, node, param('range'), FLOOR);
  // The second parameter: the Gate's hysteresis, or the Expander's ratio, which goes down with the output it leaves.
  const second = param(isGate ? 'hysteresis' : 'ratio');
  const ratioAt = Math.max(MIN_DB + 10, threshold.value - RATIO_BELOW);
  const under = Math.max(3, threshold.value - ratioAt);
  const shape = useGrip(track, node, second, {
    axis: isGate ? 'x' : 'y',
    pixels: (held) => (-curveOf(held).width * (second.max - second.min) * (isGate ? 1 : under)) / RANGE,
    toShare: (v) => (v - second.min) / (second.max - second.min),
    fromShare: (share) => second.min + share * (second.max - second.min),
    snap: round,
  });

  const open = threshold.value;
  const close = isGate ? gateCloseDb(open, shape.value) : open;
  const floor = gateFloorDb(range.value);
  const outputAt = (db: number, ratio = isGate ? 1 : shape.value) => db + expanderGainChangeDb(db, open, ratio, range.value);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width: s } = canvas.size;
    if (!ctx || s < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const toX = (db: number) => ((db - MIN_DB) / RANGE) * s;
    const toY = (db: number) => s - across(db) * s;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, s, s);
    ctx.lineWidth = 1;
    ctx.font = font(theme, 'xs');
    for (let db = -72; db <= 0; db += 12) {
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
    ctx.fillText('out', 4, 12);

    // Unity.
    ctx.setLineDash([3, 3]);
    ctx.strokeStyle = theme.textDim;
    ctx.beginPath();
    ctx.moveTo(0, s);
    ctx.lineTo(s, 0);
    ctx.stroke();
    ctx.setLineDash([]);

    ctx.strokeStyle = theme.accent;
    if (isGate) {
      // The closed path along the floor up to the open threshold, the open path from the close threshold up, and the
      // two thresholds joining them: up at the one, down at the other.
      const floorY = (db: number) => (floor === -Infinity ? s - 1 : toY(db + floor));
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(0, floorY(MIN_DB));
      ctx.lineTo(toX(open), floorY(open));
      ctx.moveTo(toX(close), toY(close));
      ctx.lineTo(s, toY(MAX_DB));
      ctx.stroke();
      // The floor on above the threshold, dashed: where the gain would be if the gate were closed.
      ctx.lineWidth = 1;
      ctx.setLineDash([2, 3]);
      ctx.globalAlpha = 0.6;
      ctx.beginPath();
      ctx.moveTo(toX(open), floorY(open));
      ctx.lineTo(s, floorY(MAX_DB));
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.lineWidth = 1.5;
      ctx.globalAlpha = 0.7;
      drawArrow(ctx, toX(open), floorY(open), toY(open));
      if (close < open - 0.05) drawArrow(ctx, toX(close), toY(close), floorY(close));
      ctx.globalAlpha = 1;
    } else {
      // The range, then the curve.
      ctx.setLineDash([2, 3]);
      ctx.globalAlpha = 0.6;
      ctx.beginPath();
      ctx.moveTo(toX(MIN_DB - range.value), toY(MIN_DB));
      ctx.lineTo(s, toY(MAX_DB + range.value));
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.globalAlpha = 1;
      ctx.lineWidth = 2;
      ctx.beginPath();
      for (let db = MIN_DB; db <= MAX_DB; db += 0.5) {
        if (db === MIN_DB) ctx.moveTo(toX(db), toY(outputAt(db)));
        else ctx.lineTo(toX(db), toY(outputAt(db)));
      }
      ctx.stroke();
    }

    // The signal: input and output level.
    if (meters && meters.input > MIN_DB && meters.output > MIN_DB)
      drawLevelDot(ctx, theme, toX(Math.min(MAX_DB, meters.input)), toY(Math.min(MAX_DB, meters.output)));
  });

  const reduction = Math.max(-48, Math.min(0, meters?.reduction ?? 0));
  const choose = (id: string, choice: number) => {
    edit.begin([id]);
    edit.set({ [id]: choice });
    edit.end();
  };
  const isOpen = !!meters?.open;

  // Where modulation takes the points: the thresholds as a band across the picture, the ratio and the range as a bar at their
  // point.
  const band = (low: number, high: number, now?: number) => (
    <>
      <span className="grip-swing across" style={{ left: percent(across(low)), right: percent(1 - across(high)) }} />
      {now !== undefined && <span className="grip-now across" style={{ left: percent(across(now)) }} />}
    </>
  );
  const bar = (at: number, low: number, high: number, now?: number) => (
    <>
      <span className="grip-swing point-swing" style={{ left: percent(across(at)), top: down(high), bottom: percent(across(low)) }} />
      {now !== undefined && <span className="grip-now point-swing" style={{ left: percent(across(at)), top: down(now) }} />}
    </>
  );
  const threshSwing = threshold.swing;
  const shapeSwing = shape.swing;
  const rangeSwing = range.swing;
  const nowOf = (now: number | undefined, to: (value: number) => number) => (now === undefined ? undefined : to(now));

  return (
    <div ref={panel} className={`device-panel compressor-panel dynamics-panel dense-controls fit-${fit.mode}`}>
      <div className="panel-main">
        <div className={`transfer-curve ${fit.curve < MIN_CURVE ? 'small' : ''}`} style={{ width: fit.curve, height: fit.curve }}>
          <canvas ref={canvas.ref} />
          {isGate && (
            <span className={`gate-state ${isOpen ? 'open' : ''}`} title="Whether the gate lets the sound through now">
              {isOpen ? 'Open' : 'Closed'}
            </span>
          )}
          {threshSwing && band(threshSwing.low, threshSwing.high, threshSwing.now)}
          {shapeSwing &&
            (isGate
              ? band(open - shapeSwing.high, open - shapeSwing.low, nowOf(shapeSwing.now, (v) => open - v))
              : bar(ratioAt, outputAt(ratioAt, shapeSwing.high), outputAt(ratioAt, shapeSwing.low), nowOf(shapeSwing.now, (v) => outputAt(ratioAt, v))))}
          {rangeSwing && bar(0, rangeSwing.low, rangeSwing.high, rangeSwing.now)}
          <CurvePoint
            grip={range}
            name="Range"
            side={range.value < -30 ? 'above-left' : 'below-left'}
            text={isGate && floor === -Infinity ? '−∞ dB' : undefined}
            style={{ left: percent(across(0)), top: inside(range.value) }}
          />
          {isGate ? (
            <CurvePoint
              grip={shape}
              name="Hysteresis"
              side={close >= -45 ? 'above-left' : 'above-right'}
              style={{ left: insideX(close), top: inside(close + floor) }}
            />
          ) : (
            <CurvePoint grip={shape} name="Ratio" side="right" style={{ left: insideX(ratioAt), top: inside(outputAt(ratioAt)) }} />
          )}
          <CurvePoint
            grip={threshold}
            name="Threshold"
            side={open >= -45 ? 'left' : 'below-right'}
            style={{ left: insideX(open), top: inside(outputAt(open)) }}
          />
        </div>
      </div>
      <CompressorHistory
        meters={meters}
        threshold={open}
        closeThreshold={isGate ? close : undefined}
        minDb={MIN_DB}
        grRange={48}
        keyed={value('detector') > 0.5}
        onThreshold={{ begin: threshold.edit.begin, set: threshold.edit.drag, end: threshold.edit.end }}
      />
      <div className="gr-meter" title={`Gain reduction ${reduction.toFixed(1)} dB`}>
        <div className="gr-meter-track">
          <div className="gr-meter-fill" style={{ height: `${(-reduction / 48) * 100}%` }} />
        </div>
        <span>GR</span>
      </div>
      <div className="panel-sections dynamics-sections">
        <div className="panel-section-items">
          {['attack', 'hold', 'release'].map((id) => (
            <Knob key={id} track={track} node={node} param={param(id)} />
          ))}
        </div>
        <Section label="Detector" column>
          <Segmented
            label="Detector: peak reacts to the first transient; RMS follows loudness more smoothly"
            value={Math.round(value('detection'))}
            onChange={(i) => choose('detection', i)}
            options={param('detection').choices.map((label, i) => ({ value: i, label }))}
          />
          <label
            className="field dynamics-lookahead"
            title="Lookahead: delays the audio so the gain moves before a transient arrives. Adds that much latency."
          >
            <span>Lookahead</span>
            <select value={Math.round(value('lookahead'))} onChange={(e) => choose('lookahead', Number(e.target.value))}>
              {param('lookahead').choices.map((label, i) => (
                <option key={label} value={i}>
                  {label}
                </option>
              ))}
            </select>
          </label>
        </Section>
      </div>
      <SidechainSection
        track={track}
        node={node}
        param={param}
        value={value}
        toggle={(id) => choose(id, value(id) > 0.5 ? 0 : 1)}
        keyLateMs={meters?.keyLateMs ?? 0}
      />
    </div>
  );
}
