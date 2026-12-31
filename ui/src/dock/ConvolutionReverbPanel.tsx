import { FlipHorizontal2, FolderOpen, RotateCcw, Search, UnfoldVertical } from 'lucide-react';
import { useLayoutEffect, useRef, useState, type ReactNode } from 'react';
import * as bridge from '../bridge/bridge';
import { PATHS_MIME } from '../arrangement/importAudio';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { dispatch, projectActions, reportError, useDawg } from '../store/store';
import { useNodeAnalysis } from './analysis';
import {
  decayPointAge,
  decaySlopeDb,
  decayToShare,
  impulseName,
  impulseSpan,
  impulseTimes,
  keptRange,
  reverbCutDb,
  reverbTime,
  reverbTimeReadout,
  shapedEnvelope,
  shareToDecay,
  shareToTime,
  timeTicks,
  timeToShare,
  type ConvolutionMeters,
} from './convolution';
import { CurvePoint } from './CurvePoint';
import { CutsView } from './CutsView';
import { Fader, FADER } from './Fader';
import { Grip, GripValue, useGrip, type GripState, type Travel } from './Grip';
import type { PanelProps } from './panels';
import { EDGE } from './SpectrumEdge';
import { useParam } from './useParam';
import { WIDTH, WidthColumn } from './WidthColumn';
import { IconButton } from '../ui/controls';

// The Convolution Reverb's panel (docs/design/convolution-reverb.md, the panel): the impulse response's name with Load, Locate
// and back-to-default buttons and the reverb time, over its envelope in dB on a time line that starts at the dry sound. The
// controls are parts of that picture (Grip.tsx): the impulse's beginning and end drag sideways on the axis for Pre-delay and
// Stretch, the lines that trim it for Start and Length, and a point on its slope up and down for Decay. Beside it, as on the
// Delay, the width, the cuts over the spectrum that comes out, and the levels. Files dropped from the sound explorer load as
// the IR.

/** How far down the picture goes, in dB below the envelope's peak. */
const RANGE_DB = 72;
/** Room for the dry sound at the picture's left, above the peak, and under the curve for the points on the axis, in pixels. */
const LEFT = 10;
const TOP = 7;
const FOOT = 18;
/** Room for the name of a point on the axis. */
const NAME = 58;
/** The latest a stretched and delayed impulse ends, in seconds. */
const LATEST = 40.25;

const WHOLE: Travel = { ...FADER, snap: Math.round };
const pictureOf = (held: HTMLElement) => held.closest('.impulse-graph')!.getBoundingClientRect();
const tenths = (value: number) => (value < 100 ? Math.round(value * 10) / 10 : Math.round(value));

/** A line that trims the impulse, dragged sideways. */
function TrimLine({ grip, name, left, leftwards }: { grip: GripState; name: string; left: string; leftwards: boolean }) {
  return (
    <Grip
      grip={grip}
      className={`grip-edge ${leftwards ? 'leftwards' : ''}`}
      style={{ left }}
      bodyClass="grip-edge-body"
      beside={
        <span className="grip-tag">
          {name} <GripValue grip={grip} />
        </span>
      }
    />
  );
}

export function ConvolutionReverbPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const analysis = useNodeAnalysis(track.id, node.id);
  const meters = (analysis?.meters ?? null) as ConvolutionMeters | null;
  const files = useDawg((s) => s.project?.audioFiles);
  const [dropping, setDropping] = useState(false);
  const param = (id: string) => info.params.find((p) => p.id === id)!;

  const envelope = meters?.envelope ?? [];
  const seconds = meters?.seconds ?? 0;
  const decaySeconds = meters?.decay ?? 0;

  // How long the time line is while something on it is dragged, so that it stays under the pointer.
  const heldSpan = useRef<number | null>(null);
  const span = useRef(1);
  // What the travels need of the other values, which the grips below give.
  const now = useRef({ onset: 0, from: 0, stretch: 1, age: 0 });
  const along = (toTime: (value: number) => number, fromTime: (t: number) => number, snap: Travel['snap']): Travel => ({
    axis: 'x',
    pixels: (held) => (pictureOf(held).width - LEFT) / timeToShare(span.current, LATEST),
    toShare: (value) => timeToShare(toTime(value), LATEST),
    fromShare: (share) => fromTime(shareToTime(share, LATEST)),
    snap,
  });
  const inFile = (t: number) => (t - now.current.onset) / now.current.stretch;
  const inPicture = (t: number) => now.current.onset + t * now.current.stretch;

  const predelay = useGrip(track, node, param('predelay'), along((v) => v / 1000, (t) => t * 1000, tenths));
  const stretch = useGrip(
    track,
    node,
    param('stretch'),
    along(
      (v) => now.current.onset + (seconds * v) / 100,
      (t) => (seconds > 0 ? ((t - now.current.onset) / seconds) * 100 : 100),
      Math.round,
    ),
  );
  const start = useGrip(track, node, param('start'), along((v) => inPicture(v / 1000), (t) => inFile(t) * 1000, tenths));
  const length = useGrip(
    track,
    node,
    param('length'),
    along(
      (v) => inPicture(now.current.from + ((seconds - now.current.from) * v) / 100),
      (t) => (seconds > now.current.from ? ((inFile(t) - now.current.from) / (seconds - now.current.from)) * 100 : 100),
      Math.round,
    ),
  );
  const decay = useGrip(track, node, param('decay'), {
    axis: 'y',
    // From 100 % down to 10 %, by what the slope takes off where the point is.
    pixels: (held) => ((-decaySlopeDb(decaySeconds, 10) * now.current.age) / RANGE_DB) * (pictureOf(held).height - TOP - FOOT),
    toShare: decayToShare,
    fromShare: shareToDecay,
    snap: Math.round,
  });
  const width = useGrip(track, node, param('width'), WIDTH);
  const lowCut = useGrip(track, node, param('lowCut'), EDGE);
  const highCut = useGrip(track, node, param('highCut'), EDGE);
  const gain = useGrip(track, node, param('gain'), FADER);
  const mix = useGrip(track, node, param('mix'), WHOLE);
  const reverse = useParam(track, node, param('reverse'));
  const normalise = useParam(track, node, param('normalise'));
  const reversed = reverse.value >= 0.5;

  const fileId = node.fileId ?? 0;
  const file = fileId ? files?.[String(fileId)] : undefined;
  const missing = !!meters?.missing || (fileId !== 0 && file === undefined);
  const name = impulseName(fileId, file?.name, missing);
  const target = { trackId: track.id, nodeId: node.id };
  const ready = !missing && envelope.length > 0 && seconds > 0;

  const shape = { startMs: start.value, lengthPercent: length.value, decayPercent: decay.value, reverse: reversed };
  const times = impulseTimes(seconds, predelay.value, start.value, length.value, stretch.value);
  const kept = keptRange(seconds, start.value, length.value);
  const age = decayPointAge(decaySeconds, seconds, kept.to - kept.from);
  now.current = { onset: times.onset, from: kept.from, stretch: stretch.value / 100, age };

  const fitting = impulseSpan(times.tail);
  if (![predelay, stretch, start, length].some((grip) => grip.held)) heldSpan.current = null;
  else if (heldSpan.current === null) heldSpan.current = span.current;
  // It gives way when the impulse would leave the picture.
  if (heldSpan.current !== null && times.tail > heldSpan.current) heldSpan.current = fitting;
  span.current = heldSpan.current ?? fitting;
  const total = span.current;

  // A late pre-delay has its name at its left.
  const late = timeToShare(times.onset, total) > 0.5;
  const peak = Math.max(...envelope);
  const down = (db: number) => Math.min(1, Math.max(0, (peak - db) / RANGE_DB));
  const leftAt = (t: number) => `calc(${LEFT}px + ${timeToShare(t, total)} * (100% - ${LEFT}px))`;

  // The point that Decay is dragged by, on the slope.
  const heldLevel = ready ? envelope[Math.min(envelope.length - 1, Math.floor(((kept.from + age) / seconds) * envelope.length))] : 0;
  const decayLevel = heldLevel + decaySlopeDb(decaySeconds, decay.value) * age;
  const decayTime = inPicture(reversed ? kept.to - age : kept.from + age);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width: w, height: h } = canvas.size;
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, w, h);
    ctx.font = font(theme, 'xs');
    ctx.textBaseline = 'alphabetic';

    if (!ready) {
      ctx.fillStyle = theme.textDim;
      ctx.textAlign = 'center';
      ctx.fillText(missing ? 'The file is missing' : 'Building…', w / 2, h / 2 + 4);
      return;
    }

    const foot = h - FOOT;
    const toX = (t: number) => LEFT + timeToShare(t, total) * (w - LEFT);
    const fileX = (t: number) => toX(times.onset + (t * stretch.value) / 100);
    const toY = (db: number) => TOP + down(db) * (foot - TOP);

    // The time line.
    ctx.lineWidth = 1;
    ctx.strokeStyle = theme.border;
    const ticks = timeTicks(total, w - LEFT);
    ctx.beginPath();
    for (const t of ticks) {
      ctx.moveTo(Math.round(toX(t)) + 0.5, 0);
      ctx.lineTo(Math.round(toX(t)) + 0.5, foot);
    }
    ctx.moveTo(0, foot + 0.5);
    ctx.lineTo(w, foot + 0.5);
    ctx.stroke();

    // The dry sound, and the whole file, dim.
    ctx.fillStyle = theme.textDim;
    ctx.fillRect(3, TOP, 3, foot - TOP);
    const each = seconds / envelope.length;
    ctx.beginPath();
    ctx.moveTo(fileX(0), foot);
    ctx.lineTo(fileX(0), toY(envelope[0]));
    envelope.forEach((db, i) => ctx.lineTo(fileX((i + 0.5) * each), toY(db)));
    ctx.lineTo(fileX(seconds), foot);
    ctx.closePath();
    ctx.globalAlpha = 0.18;
    ctx.fill();
    ctx.globalAlpha = 1;

    // What is left of it.
    const shaped = shapedEnvelope(envelope, seconds, decaySeconds, shape);
    if (shaped.length > 1) {
      ctx.beginPath();
      ctx.moveTo(fileX(kept.from), toY(shaped[0].db));
      shaped.forEach((p) => ctx.lineTo(fileX(p.t), toY(p.db)));
      ctx.strokeStyle = theme.accent;
      ctx.lineWidth = 1.5;
      ctx.stroke();
      ctx.lineTo(fileX(shaped[shaped.length - 1].t), foot);
      ctx.lineTo(fileX(kept.from), foot);
      ctx.closePath();
      ctx.fillStyle = theme.accent;
      ctx.globalAlpha = 0.3;
      ctx.fill();
      ctx.globalAlpha = 1;
    }

    // The times go between the names of the points on the axis.
    ctx.fillStyle = theme.textDim;
    ctx.textAlign = 'center';
    const [onsetX, tailX] = [toX(times.onset), toX(times.tail)];
    const taken = [
      [onsetX - (late ? NAME : 0), onsetX + (late ? 0 : NAME)],
      [tailX - (late ? 0 : NAME), tailX],
    ];
    for (const t of ticks) {
      const x = toX(t);
      if (taken.some(([from, to]) => x > from - 25 && x < to + 25)) continue;
      ctx.fillText(t < 1 ? `${Math.round(t * 1000)} ms` : `${t} s`, x, h - 5);
    }
    if (meters?.truncated) {
      ctx.textAlign = 'right';
      ctx.fillText('cut at 20 s', w - 4, 11);
    }
  });

  const drop = {
    onDragOver: (e: React.DragEvent) => {
      if (!e.dataTransfer.types.includes(PATHS_MIME)) return;
      e.preventDefault();
      e.stopPropagation();
      setDropping(true);
    },
    onDragLeave: () => setDropping(false),
    onDrop: (e: React.DragEvent) => {
      setDropping(false);
      const paths = e.dataTransfer.getData(PATHS_MIME);
      if (!paths) return;
      e.preventDefault();
      e.stopPropagation();
      bridge.call('convolution.import', { ...target, paths: JSON.parse(paths) as string[] }).catch(reportError);
    },
  };

  const toggle = (edit: typeof reverse, label: string, title: string, icon: ReactNode) => (
    <button className={edit.value >= 0.5 ? 'active' : ''} title={`${label}: ${title}`} aria-label={label} onClick={() => edit.set(edit.value >= 0.5 ? 0 : 1)}>
      {icon}
    </button>
  );

  return (
    <div className="device-panel convolution-panel dense-controls">
      <div className={`panel-main convolution-main ${dropping ? 'dropping' : ''}`} {...drop} title="Drop a sound here to use it as the impulse response">
        <div className="convolution-header">
          <span className={`convolution-name ${missing ? 'missing' : ''}`} title={file?.path ?? name}>
            {name}
          </span>
          {missing && fileId !== 0 && (
            <IconButton title="Locate the missing file" onClick={() => projectActions.locateAudio(fileId)}>
              <Search size={12} />
            </IconButton>
          )}
          <IconButton
            title="Load an impulse response"
            onClick={() => bridge.call('convolution.importDialog', target).catch(reportError)}
          >
            <FolderOpen size={12} />
          </IconButton>
          {fileId !== 0 && (
            <IconButton
              title="Back to the default room"
              onClick={() => dispatch({ command: 'setNodeFile', args: { ...target, fileId: 0 } })}
            >
              <RotateCcw size={12} />
            </IconButton>
          )}
          <div className="segmented toggles">
            {toggle(reverse, 'Reverse', 'the impulse plays backwards', <FlipHorizontal2 size={13} />)}
            {toggle(normalise, 'Normalise', 'every impulse is as loud as the dry sound', <UnfoldVertical size={13} />)}
          </div>
          <span className="convolution-rt" title="The reverb time to −60 dB, after Decay and Stretch">
            {reverbTimeReadout(reverbTime(decaySeconds, decay.value, stretch.value))}
          </span>
        </div>
        <div className="impulse-graph">
          <canvas ref={canvas.ref} />
          {ready && (
            <>
              <TrimLine grip={start} name="Start" left={leftAt(times.start)} leftwards={timeToShare(times.start, total) > 0.6} />
              <TrimLine grip={length} name="Length" left={leftAt(times.end)} leftwards={timeToShare(times.end, total) > 0.4} />
              {decaySeconds > 0 && (
                <CurvePoint
                  grip={decay}
                  name="Decay"
                  style={{ left: leftAt(decayTime), top: `calc(${TOP}px + ${down(decayLevel)} * (100% - ${TOP + FOOT}px))` }}
                  side={timeToShare(decayTime, total) > 0.7 ? 'left' : 'right'}
                />
              )}
              <CurvePoint grip={predelay} name="Pre-delay" style={{ left: leftAt(times.onset), top: `calc(100% - ${FOOT / 2}px)` }} side={late ? 'left' : 'right'} />
              <CurvePoint grip={stretch} name="Stretch" style={{ left: leftAt(times.tail), top: `calc(100% - ${FOOT / 2}px)` }} side={late ? 'above-left' : 'left'} />
            </>
          )}
        </div>
      </div>
      <WidthColumn grip={width} />
      <CutsView
        lowCut={lowCut}
        highCut={highCut}
        response={(hz) => reverbCutDb(hz, lowCut.value, highCut.value)}
        spectrum={analysis?.spectrum ?? null}
        title="What the cuts leave of the reverb, over the spectrum that comes out"
      />
      <Fader grip={gain} name="Gain" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
