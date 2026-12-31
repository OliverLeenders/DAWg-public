import { ArrowLeftRight, Link2, Music } from 'lucide-react';
import { useLayoutEffect, useRef, type ReactNode } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useDawg } from '../store/store';
import { tempoMapOf } from '../time/tempoMap';
import { useNodeAnalysis, useNodeDrag } from './analysis';
import { CutsView } from './CutsView';
import { cutResponse, delayEchoes, levelToShare, MAX_SECONDS, nearestNote, noteBeats, shareToLevel, timeSpan, widthShares } from './delayView';
import { Fader, FADER } from './Fader';
import { Grip, GripValue, useGrip, type GripState, type Travel } from './Grip';
import { ParamField } from './Knob';
import type { PanelProps } from './panels';
import { EDGE } from './SpectrumEdge';
import { WIDTH, WidthColumn } from './WidthColumn';

// The delay's panel (docs/design/sampler-midi-delay-limiter.md, section 1): its echoes on a time line, the left channel above
// the middle and the right below, which are the controls themselves (Grip.tsx). The first echo drags sideways for the time, and
// the top of the second up and down for Feedback, the slope they die away with. Beside it how far apart the sides are, and the
// low and the high cut over the spectrum that comes out. Wet only mixes the echoes in, so it is a fader after all of it, and
// the picture shows the echoes as they are before it.

/** Room for the dry sound at the picture's left, and for the tops of the loudest echoes, in pixels. */
const LEFT = 10;
const TOP = 7;

const pictureOf = (held: HTMLElement) => held.closest('.delay-graph')!.getBoundingClientRect();

/** The way of a level in percent, up its half of the picture, or down the lower one. */
const level = (side: 1 | -1): Travel => ({
  axis: 'y',
  pixels: (held) => side * (pictureOf(held).height / 2 - TOP),
  toShare: (value) => levelToShare(value / 100),
  fromShare: (share) => shareToLevel(share) * 100,
  snap: (value) => (value < 10 ? Math.round(value * 10) / 10 : Math.round(value)),
});
const UP = level(1);
const DOWN = level(-1);
const WET: Travel = { ...FADER, snap: Math.round };

/** How far down the picture a level is: `share` of the way up its half, or down the lower one. */
const topAt = (share: number, side: 1 | -1) => `calc(50% - ${side * share} * (50% - ${TOP}px))`;
/** How far across it a time is, as a share of the time line. */
const leftAt = (share: number) => `calc(${LEFT}px + ${share} * (100% - ${LEFT}px))`;

/** An echo's time: the whole of its stem's half of the picture, dragged sideways. */
function TimeGrip({ grip, name, share, side, toShare }: { grip: GripState; name: string; share: number; side: 1 | -1; toShare: (value: number) => number }) {
  const { swing } = grip;
  // Where modulation takes it, as far from its line as it is from its value.
  const off = (value: number) => leftAt(share + toShare(value) - toShare(grip.value));
  return (
    <>
      {swing && (
        <span
          className={`grip-swing delay-time-swing ${side > 0 ? 'left' : 'right'}`}
          style={{ left: off(swing.low), width: `calc(${toShare(swing.high) - toShare(swing.low)} * (100% - ${LEFT}px))` }}
        />
      )}
      {swing?.now !== undefined && <span className={`grip-now across delay-time-swing ${side > 0 ? 'left' : 'right'}`} style={{ left: off(swing.now) }} />}
      <Grip
        grip={grip}
        className={`grip-edge delay-time ${side > 0 ? 'left' : 'right'} ${share > 0.6 ? 'leftwards' : ''}`}
        style={{ left: leftAt(share) }}
        bodyClass="grip-edge-body"
        beside={
          <span className="grip-tag">
            {name} <GripValue grip={grip} />
          </span>
        }
      />
    </>
  );
}

/** The top of an echo, dragged up and down. `base` is the share a value of 100 % would have. */
function LevelGrip({ grip, name, share, base, side }: { grip: GripState; name: string; share: number; base: number; side: 1 | -1 }) {
  const up = (value: number) => Math.max(0, base - 1 + levelToShare(value / 100));
  const { swing } = grip;
  const [from, to] = swing ? (side > 0 ? [up(swing.high), up(swing.low)] : [up(swing.low), up(swing.high)]) : [0, 0];
  return (
    <>
      {swing && (
        <span
          className="grip-swing delay-level-swing"
          style={{ left: leftAt(share), top: topAt(from, side), height: `calc(${Math.abs(from - to)} * (50% - ${TOP}px))` }}
        />
      )}
      {swing?.now !== undefined && <span className="grip-now delay-level-swing" style={{ left: leftAt(share), top: topAt(up(swing.now), side) }} />}
      <Grip
        grip={grip}
        className={`delay-level ${share > 0.6 ? 'leftwards' : ''}`}
        style={{ left: leftAt(share), top: topAt(up(grip.value), side) }}
        bodyClass="delay-level-body"
        beside={
          <span className="point-name">
            {name} <GripValue grip={grip} />
          </span>
        }
      />
    </>
  );
}

export function DelayPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const edit = useNodeDrag(track.id, node.id, node.params);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const on = (id: string) => value(id) >= 0.5;
  const set = (id: string, v: number) => {
    edit.begin([id]);
    edit.set({ [id]: v });
    edit.end();
  };

  const bpm = useDawg((s) => (s.project ? tempoMapOf(s.project).bpmAt(s.telemetry.positionBeats * 15360) : 120));
  const synced = on('sync');
  const linked = on('link');
  const pingPong = on('pingPong');
  const notes = param('noteL').choices;
  const beats = notes.map(noteBeats);
  const beat = 60 / bpm;

  // How long the time line is while a time is dragged, so that the echo stays under the pointer.
  const heldSpan = useRef<number | null>(null);
  const span = useRef(1);
  const seconds = (v: number) => Math.min(MAX_SECONDS, synced ? beats[Math.round(v)] * beat : v / 1000);
  const longest = synced ? Math.max(...beats) * beat : param('timeL').max / 1000;
  const time: Travel = {
    axis: 'x',
    pixels: (held) => ((pictureOf(held).width - LEFT) * longest) / span.current,
    toShare: (v) => (synced ? beats[Math.round(v)] * beat : v / 1000) / longest,
    fromShare: (share) => (synced ? nearestNote(beats, (share * longest) / beat) : share * longest * 1000),
    snap: (v) => (synced || v >= 100 ? Math.round(v) : Math.round(v * 10) / 10),
  };
  const [l, r] = synced ? ['noteL', 'noteR'] : ['timeL', 'timeR'];
  const timeL = useGrip(track, node, param(l), time);
  const timeR = useGrip(track, node, param(r), time);
  const mix = useGrip(track, node, param('mix'), WET);
  const feedback = useGrip(track, node, param('feedback'), pingPong ? DOWN : UP);
  const width = useGrip(track, node, param('width'), WIDTH);
  const lowCut = useGrip(track, node, param('lowCut'), EDGE);
  const highCut = useGrip(track, node, param('highCut'), EDGE);

  const left = seconds(timeL.value);
  const right = linked ? left : seconds(timeR.value);
  // The first echo on the right, and the second there is, whose height is Feedback.
  const firstRight = pingPong ? left + right : right;
  const second = pingPong ? left + right : 2 * left;
  const shown = Math.max(second, pingPong || linked ? 0 : 2 * right);
  const fitting = timeSpan(shown, synced ? beat : 1, synced);
  if (!timeL.held && !timeR.held) heldSpan.current = null;
  else if (heldSpan.current === null) heldSpan.current = span.current;
  // It gives way when what is dragged would leave the picture.
  if (heldSpan.current !== null && shown > heldSpan.current) heldSpan.current = fitting;
  span.current = heldSpan.current ?? fitting;
  const total = span.current;

  const stereo = pingPong || !linked;
  const [own, other] = widthShares(stereo ? width.value : 100);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const { width: w, height: h } = canvas.size;
    const middle = h / 2;
    const toX = (s: number) => LEFT + (s / total) * (w - LEFT);
    const size = (amount: number) => levelToShare(amount) * (middle - TOP);
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, w, h);

    // The beats, or fifths of the time line.
    const step = synced ? beat * 2 ** Math.max(0, Math.ceil(Math.log2(total / beat / 8))) : total / 5;
    ctx.strokeStyle = theme.border;
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let s = step; s < total * 0.999; s += step) {
      ctx.moveTo(Math.round(toX(s)) + 0.5, 0);
      ctx.lineTo(Math.round(toX(s)) + 0.5, h);
    }
    ctx.moveTo(0, Math.round(middle) + 0.5);
    ctx.lineTo(w, Math.round(middle) + 0.5);
    ctx.stroke();

    // The dry sound at the start, then each echo as a stem as tall as it is loud: in its side's colour, and as much
    // of it on the other side as Width leaves there.
    ctx.fillStyle = theme.textDim;
    ctx.fillRect(3, TOP, 3, h - 2 * TOP);
    const echoes = delayEchoes(left, right, feedback.value / 100, pingPong, total);
    const colours = [theme.toneLeft, theme.toneRight];
    for (const channel of [0, 1] as const) {
      const mine = echoes.filter((echo) => echo.channel === channel);
      const up = channel === 0 ? -1 : 1;
      ctx.fillStyle = ctx.strokeStyle = colours[channel];
      for (const echo of mine) {
        const x = toX(echo.seconds) - 2;
        const near = size(echo.level * own);
        const far = size(echo.level * other);
        ctx.fillRect(x, up < 0 ? middle - near : middle, 4, near);
        ctx.fillRect(x, up < 0 ? middle : middle - far, 4, far);
      }
      ctx.globalAlpha = 0.45;
      ctx.beginPath();
      mine.forEach((echo, i) => ctx[i ? 'lineTo' : 'moveTo'](toX(echo.seconds), middle + up * size(echo.level * own)));
      ctx.stroke();
      ctx.globalAlpha = 1;
    }

    ctx.font = font(theme, 'xs');
    ctx.textAlign = 'right';
    ctx.fillStyle = theme.textDim;
    ctx.fillText(synced ? `${total / beat} ${total === beat ? 'beat' : 'beats'}` : total < 1 ? `${Math.round(total * 1000)} ms` : `${total} s`, w - 4, 12);
    ctx.textAlign = 'left';
  });

  const spectrum = useNodeAnalysis(track.id, node.id)?.spectrum ?? null;

  const toggle = (id: string, label: string, title: string, icon: ReactNode) => (
    <button className={on(id) ? 'active' : ''} title={`${label}: ${title}`} aria-label={label} onClick={() => set(id, on(id) ? 0 : 1)}>
      {icon}
    </button>
  );
  const timeField = (held: GripState, label: string) =>
    synced ? (
      <label className="field">
        <span>{label}</span>
        <select value={Math.round(held.value)} title={`${label} delay as a note length`} onChange={(e) => held.edit.set(Number(e.target.value))}>
          {notes.map((name, i) => (
            <option key={name} value={i}>
              {name}
            </option>
          ))}
        </select>
      </label>
    ) : (
      <ParamField track={track} node={node} param={held.param} label={label} />
    );

  const alongLine = (v: number) => seconds(v) / total;
  return (
    <div className="device-panel delay-panel dense-controls">
      <div className="delay-main">
        <div className="delay-header">
          <div className="segmented toggles">
            {toggle('sync', 'Sync', 'times follow the tempo', <Music size={13} />)}
            {toggle('link', 'Link', 'the right time follows the left', <Link2 size={13} />)}
            {toggle('pingPong', 'Ping-pong', 'echoes cross from side to side', <ArrowLeftRight size={13} />)}
          </div>
          {timeField(timeL, linked ? 'Time' : 'Left')}
          {!linked && timeField(timeR, 'Right')}
        </div>
        <div className="delay-graph">
          <canvas ref={canvas.ref} />
          <TimeGrip grip={timeL} name={linked ? 'Time' : 'Left'} share={left / total} side={1} toShare={alongLine} />
          {!linked && <TimeGrip grip={timeR} name="Right" share={firstRight / total} side={-1} toShare={alongLine} />}
          <LevelGrip grip={feedback} name="Feedback" share={second / total} base={levelToShare(own)} side={pingPong ? -1 : 1} />
        </div>
      </div>
      <WidthColumn grip={width} idle={stereo ? undefined : 'Width: for ping-pong, or sides with their own times'} />
      <CutsView
        lowCut={lowCut}
        highCut={highCut}
        response={(hz) => cutResponse(hz, lowCut.value, highCut.value)}
        spectrum={spectrum}
        title="What the cuts leave of the echoes, over the spectrum that comes out"
      />
      <Fader grip={mix} name="Wet" />
    </div>
  );
}
