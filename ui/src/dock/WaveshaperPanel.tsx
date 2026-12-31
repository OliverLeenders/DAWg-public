import { useLayoutEffect } from 'react';
import type { Command, CurvePoint } from '../bridge/protocol';
import { dispatch } from '../store/store';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { CurveEditor } from '../graph/CurveEditor';
import { useNodeAnalysis, useResponse } from './analysis';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER, levelDb } from './Fader';
import { useGrip, type Travel } from './Grip';
import { OVERSAMPLING, ParamChoice } from './ParamButtons';
import { outputRange } from './SaturatorPanel';
import {
  ASYMMETRIC_PRESETS,
  DRAWN,
  drawnDot,
  drawnPoints,
  GRID,
  inputRange,
  isSymmetric,
  mirrored,
  pinOrigin,
  PLOT_PAD,
  plotSize,
  positiveHalf,
  symmetricReach,
  SYMMETRIC_PRESETS,
  type WaveshaperMeters,
} from './waveshaper';
import { drawLevelDot, MIN_DOT_LEVEL, shaperDot } from './panelDraw';
import type { PanelProps } from './panels';
import { Segmented, Select } from '../ui/controls';

// The waveshaper's panel (docs/design/waveshaper.md, S12), from left to right as the signal goes: Drive as a fader with the
// level that comes in; the Shape and the oversampling over the plot, with the bias on its foot (Grip.tsx); and Tone, Out
// and Mix as faders. The plot shows the static transfer curve, output over input from -1 to 1 before Drive, without Out and
// Mix; with the Drawn shape it shows the drawn curve over the shaper's input instead, with the range a full-scale input
// reaches marked, and is its editor: in the symmetric mode only the positive quadrant, filling the plot, which is then a square. The bias then has a
// strip of its own under the plot, off the curve's points. A dot marks the input level on the curve, as on the compressor.
// Beside a drawn curve are its symmetry and a menu of ready-made curves.

const DECIBELS: Travel = { ...FADER, snap: (db) => Math.round(db * 10) / 10 };
const WHOLE: Travel = { ...FADER, snap: Math.round };
const BIAS = edgeTravel('foot', Math.round);

export function WaveshaperPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const drive = useGrip(track, node, param('drive'), DECIBELS);
  const bias = useGrip(track, node, param('bias'), BIAS);
  const tone = useGrip(track, node, param('tone'), DECIBELS);
  const output = useGrip(track, node, param('output'), DECIBELS);
  const mix = useGrip(track, node, param('mix'), WHOLE);
  const params: Record<string, number> = {
    ...Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default])),
    drive: drive.value,
    bias: bias.value,
    tone: 0,
    output: 0,
    mix: 100,
  };
  const drawn = Math.round(params.shape) === DRAWN;
  const curve = useResponse(node.type, params);
  const meters = useNodeAnalysis(track.id, node.id)?.meters as WaveshaperMeters | null | undefined;
  const size = plotSize(canvas.size.width, canvas.size.height);
  // The drawn curve's editor works on a square; the other shapes fill the plot.
  const { width, height } = drawn ? { width: size, height: size } : canvas.size;
  const symmetric = isSymmetric(params);
  const shown = drawn && symmetric;
  const band: [number, number] = shown ? [0, symmetricReach(params.drive, params.bias)] : inputRange(params.drive, params.bias);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx) return;
    ctx.clearRect(0, 0, canvas.size.width, canvas.size.height);
    if (size < 2 * PLOT_PAD + 8) return;
    const theme = readTheme();
    const range = drawn ? 1 : Math.max(1, curve ? outputRange(curve.y) : 1);
    // The symmetric drawn curve shows only the positive quadrant, 0..1 on both axes.
    const low = shown ? 0 : -1;
    const toX = (x: number) => PLOT_PAD + ((x - low) / (1 - low)) * (width - 2 * PLOT_PAD);
    const toY = (y: number) => height - PLOT_PAD - ((y / range - low) / (1 - low)) * (height - 2 * PLOT_PAD);
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, width, height);

    // With the drawn curve, the part a full-scale input reaches at the current Drive and Bias.
    if (drawn) {
      ctx.fillStyle = theme.accent;
      ctx.globalAlpha = 0.1;
      ctx.fillRect(toX(band[0]), 0, toX(band[1]) - toX(band[0]), height);
      ctx.globalAlpha = 1;
    }

    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    for (const v of GRID.slice(1, -1).map((part) => low + part * (1 - low))) {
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
    if (range > 1) ctx.fillText(`out ±${range.toFixed(1)}`, 4, 12);

    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, width, height);
    ctx.clip();
    ctx.setLineDash([3, 3]);
    ctx.strokeStyle = theme.textDim;
    ctx.beginPath();
    ctx.moveTo(toX(low), toY(low));
    ctx.lineTo(toX(1), toY(1));
    ctx.stroke();
    ctx.setLineDash([]);
    // The drawn curve is the editor's to draw, so it follows a drag.
    if (curve && !drawn) {
      ctx.beginPath();
      curve.x.forEach((x, i) => (i === 0 ? ctx.moveTo(toX(x), toY(curve.y[i])) : ctx.lineTo(toX(x), toY(curve.y[i]))));
      ctx.strokeStyle = theme.accent;
      ctx.lineWidth = 2;
      ctx.stroke();
    }

    // The signal: the input level on the curve, as on the compressor; on the drawn curve's plot, at the shaper's input.
    const dot = drawn ? drawnDot(meters, symmetric, MIN_DOT_LEVEL) : shaperDot(curve, meters?.input);
    if (dot) drawLevelDot(ctx, theme, toX(dot.x), toY(dot.y));
    ctx.restore();
    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    ctx.strokeRect(0.5, 0.5, width - 1, height - 1);
  });

  // Switching to asymmetric keeps the sound: the curve becomes its positive half and that half's mirror image, with a
  // control point at (0, 0). Switching to symmetric plays the positive half of whatever is drawn.
  const switchSymmetry = (to: boolean): Command => ({
    command: 'batch',
    args: {
      label: to ? 'Symmetric curve' : 'Asymmetric curve',
      commands: [
        { command: 'setNodeParam', args: { trackId: track.id, nodeId: node.id, param: 'symmetric', value: to ? 1 : 0 } },
        ...(to
          ? []
          : [
              {
                command: 'setModulationShape',
                args: { trackId: track.id, nodeId: node.id, points: mirrored(positiveHalf(drawnPoints(node))) },
              } as Command,
            ]),
      ],
    },
  });

  const presets: Record<string, CurvePoint[]> = symmetric ? SYMMETRIC_PRESETS : ASYMMETRIC_PRESETS;

  return (
    <div className="device-panel shaper-panel waveshaper-panel dense-controls">
      <Fader grip={drive} name="Drive" level={levelDb(meters?.input)} />
      <div className={`shaper-main ${drawn ? 'drawn' : ''}`}>
        <div className="shaper-header">
          <ParamChoice track={track} node={node} param={param('shape')} label="Shape: the transfer curve" />
          <ParamChoice track={track} node={node} param={param('oversampling')} label={OVERSAMPLING} />
        </div>
        <div className="waveshaper-box edged">
          <div className="waveshaper-plot">
            <canvas ref={canvas.ref} />
            {drawn && size > 2 * PLOT_PAD + 8 && (
              // The drawn curve's editor over the canvas's square (S6): symmetric, only the positive half, its first point
              // pinned at the origin, stored with its mirror image so the whole curve always plays as drawn.
              <CurveEditor
                className="waveshaper-editor"
                points={symmetric ? positiveHalf(drawnPoints(node)) : drawnPoints(node)}
                sync={[node.id, node.modulationShape, symmetric]}
                onCommit={(points, gesture) =>
                  dispatch(
                    {
                      command: 'setModulationShape',
                      args: { trackId: track.id, nodeId: node.id, points: symmetric ? mirrored(points) : points },
                    },
                    gesture,
                  )
                }
                low={symmetric ? 0 : -1}
                anchorStart={symmetric}
                pin={symmetric ? pinOrigin : undefined}
                diagonal
                size={{ width: size, height: size }}
                pad={PLOT_PAD}
              />
            )}
          </div>
          <EdgePoint grip={bias} name="Bias" edge="foot" />
        </div>
        {drawn && (
          <div className="waveshaper-presets">
            <Segmented
              label="Symmetry"
              value={symmetric ? 0 : 1}
              onChange={(i) => symmetric !== (i === 0) && dispatch(switchSymmetry(i === 0))}
              options={[
                { value: 0, label: 'Symmetric', title: 'draw the positive half, mirrored for negative inputs' },
                { value: 1, label: 'Asymmetric', title: 'draw the whole curve' },
              ]}
            />
            <Select
              className="choice-menu"
              title="Draw a ready-made curve"
              value=""
              onChange={(e) => {
                const preset = presets[e.target.value];
                if (!preset) return;
                dispatch({
                  command: 'setModulationShape',
                  args: {
                    trackId: track.id,
                    nodeId: node.id,
                    points: (symmetric ? mirrored(preset) : preset).map((p) => [...p] as CurvePoint),
                  },
                });
              }}
            >
              <option value="" disabled>
                Curve
              </option>
              {Object.keys(presets).map((name) => (
                <option key={name} value={name}>
                  {name}
                </option>
              ))}
            </Select>
          </div>
        )}
      </div>
      <Fader grip={tone} name="Tone" />
      <Fader grip={output} name="Out" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
