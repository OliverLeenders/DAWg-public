import { Dices } from 'lucide-react';
import { useLayoutEffect, useRef } from 'react';
import type { LoopReverbCurves } from '../bridge/protocol';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { DragNumber } from '../components/DragNumber';
import { MidiLearnable } from '../components/MidiLearn';
import { formatParam } from '../graph/params';
import { dispatch, newGestureId } from '../store/store';
import { IconButton } from '../ui/controls';
import { useNodeAnalysis, useResponse } from './analysis';
import { CurvePoint } from './CurvePoint';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import {
  percentAt,
  percentAtTime,
  reflectionHeight,
  reflectionsCentre,
  shareToTime,
  tableAt,
  tailEchoes,
  tailHeight,
  TIME_TICKS,
  timeAt,
  timeName,
  timeToShare,
  TONE_FOOT,
  TONE_RANGE,
  TONE_TOP,
  toneDown,
} from './loopReverb';
import { drawFrequencyGrid, drawSpectrum, freqToX } from './panelDraw';
import type { PanelProps } from './panels';
import { PointSwing } from './PointSwing';
import { useParam } from './useParam';
import { WIDTH, WidthColumn } from './WidthColumn';

// The Loop Reverb's panel (docs/design/loop-reverb.md, section 5): the reverb on a time line that never rescales, from the dry
// sound over each side's early reflections to where the tail is 60 dB down, and beside it its tone, as it starts and halfway
// through the tail, over the spectrum that comes out. The controls are parts of those pictures (Grip.tsx): Pre-delay, Size,
// Early Timing and Feedback are where things stand in time, Diffusion is how far the echoes run together, and Thin lows and
// Damp highs are points on the tone. Then Width, Modulation and Mix.

/** Room in the time picture at its sides, above the reflections for Early Timing, and under the time line, in pixels. */
const SIDE = 7;
const TOP = 20;
const FOOT = 18;
/** Room for a name beside a point on the time line, in pixels. */
const NAME = 72;
/** How far Early Timing is dragged from one end to the other, in pixels. */
const TIMING_PIXELS = 110;
/** The widest Width that sounds like a room; from there on the tail's sides come apart (SPEC.md, 1.6). */
const NATURAL_WIDTH = 75;

const WHOLE: Travel = { ...FADER, snap: Math.round };
const tenths = (value: number) => (value < 10 ? Math.round(value * 10) / 10 : Math.round(value));

/** How the early reflections look while Mute lets nothing in that could make them. */
const MUTED = 0.25;

const acrossAt = (t: number) => `calc(${SIDE}px + ${timeToShare(t)} * (100% - ${2 * SIDE}px))`;
const ON_LINE = `calc(100% - ${FOOT / 2}px)`;
const SIZE_HEIGHT = `calc(${TOP}px + 0.42 * (100% - ${TOP + FOOT}px))`;
const levelAt = (db: number) => `calc(${TONE_TOP}px + ${toneDown(db)} * (100% - ${TONE_TOP + TONE_FOOT}px))`;

export function LoopReverbPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const tone = useCanvas();
  const spectrum = useNodeAnalysis(track.id, node.id)?.spectrum ?? null;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const seed = useParam(track, node, param('seed'));
  const mute = useParam(track, node, param('mute'));
  const muted = mute.value >= 0.5;

  // What the engine says the reverb does with the values below, for the drags along it.
  const latest = useRef<LoopReverbCurves | null>(null);
  const along = (toTime: (value: number) => number, fromTime: (t: number) => number, snap: Travel['snap']): Travel => ({
    axis: 'x',
    pixels: (held) => held.closest('.reverb-time')!.getBoundingClientRect().width - 2 * SIDE,
    toShare: (value) => timeToShare(toTime(value)),
    fromShare: (share) => fromTime(shareToTime(share)),
    snap,
  });
  // A time after the pre-delay, by the engine's table for the parameter.
  const after = (table: 'sizeEnds' | 'feedbackDecays') =>
    along(
      (value) => onset + (latest.current ? timeAt(latest.current[table], value) : 0),
      (t) => (latest.current ? percentAtTime(latest.current[table], t - onset) : 0),
      Math.round,
    );
  const onTone = (table: 'thinLevels' | 'dampLevels'): Travel => ({
    axis: 'y',
    pixels: (held) => held.closest('.reverb-tone')!.getBoundingClientRect().height - TONE_TOP - TONE_FOOT,
    toShare: (value) => 1 + (latest.current ? tableAt(latest.current[table], value) : 0) / TONE_RANGE,
    fromShare: (share) => (latest.current ? percentAt(latest.current[table], (share - 1) * TONE_RANGE) : 0),
    snap: Math.round,
  });

  const predelay = useGrip(track, node, param('predelay'), along((ms) => ms / 1000, (t) => t * 1000, tenths));
  const onset = predelay.value / 1000;
  const earlyTiming = useGrip(track, node, param('earlyTiming'), { axis: 'x', pixels: () => TIMING_PIXELS, snap: Math.round });
  const size = useGrip(track, node, param('size'), after('sizeEnds'));
  const feedback = useGrip(track, node, param('feedback'), after('feedbackDecays'));
  const diffusion = useGrip(track, node, param('diffusion'), edgeTravel('right', Math.round));
  const thin = useGrip(track, node, param('thin'), onTone('thinLevels'));
  const damp = useGrip(track, node, param('damp'), onTone('dampLevels'));
  const width = useGrip(track, node, param('width'), WIDTH);
  const modulation = useGrip(track, node, param('modulation'), WHOLE);
  const mix = useGrip(track, node, param('mix'), WHOLE);

  const response = useResponse(node.type, {
    earlyTiming: earlyTiming.value,
    size: size.value,
    feedback: feedback.value,
    diffusion: diffusion.value,
    thin: thin.value,
    damp: damp.value,
    width: width.value,
    seed: seed.value,
  });
  const curves = response?.reverb ?? null;
  latest.current = curves;

  const early = curves ? timeAt(curves.sizeEnds, size.value) : 0;
  const decay = curves ? timeAt(curves.feedbackDecays, feedback.value) : 0;
  const centre = curves ? reflectionsCentre(curves.early) : 0;
  const end = onset + decay;
  // Feedback's value is long: it goes to where the picture has room for it, but not over the pre-delay's point. Where there is no room
  // for the pre-delay's name between the two, it goes above its point.
  const apart = (timeToShare(end) - timeToShare(onset)) * (canvas.size.width - 2 * SIDE);
  const late = timeToShare(end) > 0.5 && apart > NAME + 12;
  const close = apart < (late ? 2 : 1) * NAME + 12;

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width: w, height: h } = canvas.size;
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, w, h);
    ctx.font = font(theme, 'xs');
    ctx.textBaseline = 'alphabetic';
    ctx.lineWidth = 1;
    const foot = h - FOOT;
    const toX = (t: number) => SIDE + timeToShare(t) * (w - 2 * SIDE);
    const toY = (height: number) => TOP + (1 - height) * (foot - TOP);
    const upright = (x: number, top: number) => {
      ctx.beginPath();
      ctx.moveTo(x, top);
      ctx.lineTo(x, foot);
      ctx.stroke();
    };

    // The time line, its names where the names of the points on it leave room.
    const [onsetX, endX] = [toX(onset), toX(end)];
    const taken = [
      [onsetX - 12, onsetX + (close ? 12 : NAME)],
      [endX - (late ? NAME : 12), endX + (late ? 12 : NAME)],
    ];
    ctx.strokeStyle = theme.border;
    ctx.fillStyle = theme.textDim;
    ctx.textAlign = 'center';
    for (const t of TIME_TICKS) {
      const x = Math.round(toX(t)) + 0.5;
      upright(x, 0);
      if (curves && taken.some(([from, to]) => x + 18 > from && x - 18 < to)) continue;
      if (x < w - 14) ctx.fillText(t < 1 ? `${t * 1000} ms` : `${t} s`, x, h - 5);
    }
    ctx.beginPath();
    ctx.moveTo(0, foot + 0.5);
    ctx.lineTo(w, foot + 0.5);
    ctx.stroke();

    // The dry sound.
    ctx.fillRect(SIDE - 2, toY(1), 3, foot - toY(1));
    if (!curves) return;

    // The reverb doesn't come before the pre-delay is over.
    ctx.fillStyle = theme.borderStrong;
    ctx.globalAlpha = 0.28;
    ctx.fillRect(SIDE + 1, 0, Math.max(0, onsetX - SIDE - 1), foot);

    // The tail: echoes that stand apart without Diffusion, and run together with it.
    const together = diffusion.value / 100;
    const outline = () => {
      ctx.beginPath();
      ctx.moveTo(onsetX, foot);
      for (let x = onsetX; x < endX; x += 2) ctx.lineTo(x, toY(tailHeight(shareToTime((x - SIDE) / (w - 2 * SIDE)) - onset, early, decay)));
      ctx.lineTo(endX, foot);
    };
    ctx.fillStyle = ctx.strokeStyle = theme.accent;
    ctx.globalAlpha = 0.03 + 0.3 * together * together;
    outline();
    ctx.fill();
    ctx.globalAlpha = 0.75 - 0.6 * together;
    ctx.lineWidth = 1.25;
    let last = onsetX;
    for (const { t, height } of tailEchoes(curves.pass, decay, seed.value)) {
      const x = toX(onset + t);
      if (x - last < 2.6) continue;
      last = x;
      upright(x, toY(tailHeight(t, early, decay) * (height + (1 - height) * together)));
    }
    ctx.globalAlpha = 0.25 + 0.75 * together;
    ctx.lineWidth = 1.5;
    outline();
    ctx.stroke();

    // The early reflections, each side's in its colour, the right ones under the left.
    ctx.globalAlpha = muted ? MUTED : 0.9;
    ctx.lineWidth = 1.25;
    for (const side of [1, 0]) {
      ctx.strokeStyle = side === 0 ? theme.toneLeft : theme.toneRight;
      const { ms, db } = curves.early[side];
      ms.forEach((time, i) => upright(toX(onset + time / 1000) + (side === 0 ? -0.8 : 0.8), toY(reflectionHeight(db[i]))));
    }

    // How long they go on, which is what Size sets.
    ctx.globalAlpha = 0.45;
    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.text;
    ctx.setLineDash([3, 3]);
    upright(toX(onset + early), TOP);
    ctx.setLineDash([]);
    ctx.globalAlpha = 1;
  });

  useLayoutEffect(() => {
    const ctx = tone.context();
    const { width: w, height: h } = tone.size;
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    // No dB lines: the curves are what the reverb leaves of each frequency, the spectrum is a level.
    drawFrequencyGrid(ctx, tone.size, theme, 1, 2);
    drawSpectrum(ctx, tone.size, theme, spectrum, { colour: theme.signalAudio, fill: 0.3, line: 0.4 });
    if (!response || !curves) return;

    const toY = (db: number) => TONE_TOP - (db / TONE_RANGE) * (h - TONE_TOP - TONE_FOOT);
    const trace = (levels: number[]) => {
      // What is further down than the picture goes leaves it at the foot.
      ctx.save();
      ctx.beginPath();
      ctx.rect(0, 0, w, h - TONE_FOOT);
      ctx.clip();
      ctx.beginPath();
      levels.forEach((db, i) => ctx[i === 0 ? 'moveTo' : 'lineTo'](freqToX(response.x[i], w), toY(db)));
      ctx.stroke();
      ctx.restore();
    };
    ctx.strokeStyle = theme.accent;
    ctx.setLineDash([3, 3]);
    ctx.globalAlpha = 0.7;
    ctx.lineWidth = 1;
    trace(curves.halfway);

    // What the dashed one is.
    ctx.font = font(theme, 'xs');
    const long = 'halfway through the tail';
    const name = ctx.measureText(long).width + 24 < w ? long : 'mid-tail';
    const from = Math.max(3, (w - ctx.measureText(name).width - 18) / 2);
    const y = h - TONE_FOOT - 8;
    ctx.beginPath();
    ctx.moveTo(from, y - 3.5);
    ctx.lineTo(from + 14, y - 3.5);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.globalAlpha = 1;
    ctx.fillStyle = theme.textDim;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'alphabetic';
    ctx.fillText(name, from + 18, y);

    ctx.lineWidth = 1.5;
    trace(response.y);
  });

  const [thinHz, dampHz] = curves?.pointHz ?? [0, 0];
  const atHz = (hz: number) => `${freqToX(hz, 100)}%`;
  const [thinDb, dampDb] = curves ? [tableAt(curves.thinLevels, thin.value), tableAt(curves.dampLevels, damp.value)] : [0, 0];
  // Thin's name is under its point and Damp's is beside it, or above where the two would meet.
  const lower = (toneDown(dampDb) - toneDown(thinDb)) * (tone.size.height - TONE_TOP - TONE_FOOT);

  const newSeed = (value: number, gesture = newGestureId()) =>
    dispatch({ command: 'setNodeParam', args: { trackId: track.id, nodeId: node.id, param: 'seed', value } }, gesture);

  return (
    <div className="device-panel loop-reverb-panel dense-controls">
      <div className="reverb-main">
        <div className="reverb-header">
          <span className="faust-control-label">Pattern</span>
          <DragNumber
            className="number-box"
            value={Math.round(seed.value)}
            min={param('seed').min}
            max={param('seed').max}
            integer
            title="The pattern of the early reflections: drag or double-click to type"
            onChange={(value, gesture) => newSeed(Math.round(value), gesture)}
          />
          <IconButton title="New random pattern" onClick={() => newSeed(1 + Math.floor(Math.random() * (param('seed').max - 1)))}>
            <Dices size={14} />
          </IconButton>
          <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: 'mute' }}>
            <div className="segmented toggles">
              <button
                className={muted ? 'active' : ''}
                aria-pressed={muted}
                title="Mute: nothing new goes into the reverb or comes out dry, and the tail rings out"
                onClick={() => mute.set(muted ? 0 : 1)}
              >
                Mute
              </button>
            </div>
          </MidiLearnable>
        </div>
        <div className="reverb-time edged">
          <canvas ref={canvas.ref} />
          {curves && (
            <>
              <PointSwing grip={predelay} across x={(v) => acrossAt(v / 1000)} y={() => ON_LINE} />
              <PointSwing grip={size} across x={(v) => acrossAt(onset + timeAt(curves.sizeEnds, v))} y={() => SIZE_HEIGHT} />
              <PointSwing grip={feedback} across x={(v) => acrossAt(onset + timeAt(curves.feedbackDecays, v))} y={() => ON_LINE} />
              <PointSwing
                grip={earlyTiming}
                across
                x={(v) => `calc(${acrossAt(onset + centre)} + ${((v - earlyTiming.value) / 100) * TIMING_PIXELS}px)`}
                y={() => `${TOP / 2}px`}
              />
              <CurvePoint grip={earlyTiming} name="Early Timing" style={{ left: acrossAt(onset + centre), top: TOP / 2 }} side="right" />
              <CurvePoint grip={size} name="Size" style={{ left: acrossAt(onset + early), top: SIZE_HEIGHT }} side="right" />
              <EdgePoint grip={diffusion} name="Diffusion" edge="right" />
              <CurvePoint grip={predelay} name="Pre-delay" style={{ left: acrossAt(onset), top: ON_LINE }} side={close ? 'above-right' : 'right'} />
              <CurvePoint
                grip={feedback}
                name="Feedback"
                style={{ left: acrossAt(end), top: ON_LINE }}
                side={late ? 'left' : 'right'}
                text={`${formatParam(feedback.param, feedback.value)} · −60 dB after ${timeName(decay)}`}
              />
            </>
          )}
        </div>
      </div>
      <div className="reverb-tone spectrum-graph" title="What Thin lows and Damp highs leave of the reverb, over the spectrum that comes out">
        <canvas ref={tone.ref} />
        {curves && (
          <>
            <PointSwing grip={thin} x={() => atHz(thinHz)} y={(v) => levelAt(tableAt(curves.thinLevels, v))} />
            <PointSwing grip={damp} x={() => atHz(dampHz)} y={(v) => levelAt(tableAt(curves.dampLevels, v))} />
            <CurvePoint grip={thin} name="Thin lows" style={{ left: atHz(thinHz), top: levelAt(thinDb) }} side="below-right" />
            <CurvePoint
              grip={damp}
              name="Damp highs"
              style={{ left: atHz(dampHz), top: levelAt(dampDb) }}
              side={Math.abs(lower - 16) < 15 ? 'above-left' : 'left'}
            />
          </>
        )}
      </div>
      <WidthColumn grip={width} mark={NATURAL_WIDTH} />
      <Fader grip={modulation} name="Modulation" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
