import { PhaseGlyph } from '../components/Glyphs';
import { useEffect } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useNodeAnalysis } from './analysis';
import { CurvePoint } from './CurvePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import { ParamToggle } from './ParamButtons';
import type { PanelProps } from './panels';
import { WIDTH, WidthColumn } from './WidthColumn';

// The utility's panel (docs/design/phase11-faust-panels.md, P4): a goniometer (the stereo image: mid up, side across) with the
// pan as a point on its rim, from the left's axis to the right's (Grip.tsx), and a correlation meter; the phase and mono
// switches; how far apart the sides are; and the gain as a fader with the level that comes out.

/** How far the rim that the pan moves along is from the picture's edge, in pixels. */
const RIM = 9;
const HALF = Math.SQRT1_2;

/** How far to the right of the middle a pan of -100 to 100 is, as a share of the rim's radius, and back. */
export const panToSide = (pan: number) => Math.sin(((pan / 100) * Math.PI) / 4);
export const sideToPan = (side: number) => (Math.asin(Math.max(-HALF, Math.min(HALF, side))) / (Math.PI / 4)) * 100;

const PAN: Travel = {
  axis: 'x',
  pixels: (held) => {
    const box = held.closest('.goniometer-plot')!.getBoundingClientRect();
    return 2 * HALF * Math.max(12, Math.min(box.width, box.height) / 2 - RIM);
  },
  toShare: (pan) => (panToSide(pan) / HALF + 1) / 2,
  fromShare: (share) => sideToPan((2 * share - 1) * HALF),
  snap: Math.round,
};
const GAIN: Travel = { ...FADER, snap: (db) => Math.round(db * 10) / 10 };

export function UtilityPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const analysis = useNodeAnalysis(track.id, node.id);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const pan = useGrip(track, node, param('pan'), PAN);
  const width = useGrip(track, node, param('width'), WIDTH);
  const gain = useGrip(track, node, param('gain'), GAIN);

  useEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const s = Math.min(canvas.size.width, canvas.size.height);
    const c = s / 2;
    ctx.fillStyle = theme.bgRaised;
    ctx.fillRect(0, 0, canvas.size.width, canvas.size.height);
    ctx.fillStyle = theme.bg;
    ctx.beginPath();
    ctx.arc(c, c, c - 1, 0, Math.PI * 2);
    ctx.fill();

    // Axes: mono (M) up, left and right on the diagonals.
    ctx.strokeStyle = theme.border;
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(c, 4);
    ctx.lineTo(c, s - 4);
    ctx.moveTo(4, c);
    ctx.lineTo(s - 4, c);
    const d = (c - 4) / Math.SQRT2;
    ctx.moveTo(c - d, c - d);
    ctx.lineTo(c + d, c + d);
    ctx.moveTo(c + d, c - d);
    ctx.lineTo(c - d, c + d);
    ctx.stroke();
    ctx.fillStyle = theme.textDim;
    ctx.font = font(theme, 'xs');
    ctx.fillText('M', c + 4, s - 6);
    ctx.fillText('L', c - d - 10, c - d);
    ctx.fillText('R', c + d + 4, c - d);

    const scope = analysis?.scope;
    if (!scope) return;
    const scale = c - 6;
    ctx.fillStyle = theme.signalAudio;
    ctx.globalAlpha = 0.7;
    for (let i = 0; i + 1 < scope.length; i += 2) {
      const l = scope[i];
      const r = scope[i + 1];
      const x = c + ((r - l) / Math.SQRT2) * scale;
      const y = c - ((l + r) / Math.SQRT2) * scale;
      ctx.fillRect(x - 1, y - 1, 2, 2);
    }
    ctx.globalAlpha = 1;
  });

  const correlation = analysis?.correlation ?? 0;
  const centre = Math.min(canvas.size.width, canvas.size.height) / 2;
  const radius = Math.max(0, centre - RIM);
  /** Where on the rim a pan is. */
  const onRim = (value: number) => {
    const side = panToSide(value);
    return { left: centre + radius * side, top: centre - radius * Math.sqrt(1 - side * side) };
  };
  const { swing } = pan;
  const level = analysis?.level ? Math.max(...analysis.level) : -120;
  const switches = { track, node };

  return (
    <div className="device-panel utility-panel dense-controls">
      <div className="panel-main goniometer">
        <div className="goniometer-plot">
          <canvas ref={canvas.ref} />
          {swing && (
            <span
              className="grip-swing point-swing-across"
              style={{ left: onRim(swing.low).left, top: onRim(pan.value).top, width: onRim(swing.high).left - onRim(swing.low).left }}
            />
          )}
          {swing?.now !== undefined && <span className="grip-now point-now-across" style={onRim(swing.now)} />}
          <CurvePoint grip={pan} name="Pan" style={onRim(pan.value)} side={pan.value > 0 ? 'below-left' : 'below-right'} />
        </div>
        <div className="correlation" title={`Correlation ${correlation.toFixed(2)}`}>
          <span>-1</span>
          <div className="correlation-track">
            <div
              className={`correlation-fill ${correlation < 0 ? 'negative' : ''}`}
              style={{
                left: `${50 + Math.min(0, correlation) * 50}%`,
                width: `${Math.abs(correlation) * 50}%`,
              }}
            />
          </div>
          <span>+1</span>
        </div>
      </div>
      <div className="utility-switches">
        <ParamToggle {...switches} param={param('invertLeft')} label="Invert L" hint="turns the left channel over">
          <PhaseGlyph /> L
        </ParamToggle>
        <ParamToggle {...switches} param={param('invertRight')} label="Invert R" hint="turns the right channel over">
          <PhaseGlyph /> R
        </ParamToggle>
        <ParamToggle {...switches} param={param('mono')} label="Mono" hint="both sides play the middle" />
      </div>
      <WidthColumn grip={width} idle={(node.params.mono ?? 0) > 0.5 ? 'Mono: both sides are the same' : undefined} />
      <Fader grip={gain} name="Gain" level={level} />
    </div>
  );
}
