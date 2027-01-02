import { Eraser } from 'lucide-react';
import { useLayoutEffect, useRef } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { MidiLearnable } from '../components/MidiLearn';
import { formatParam, noteOf } from '../graph/params';
import { actions, useDawg } from '../store/store';
import { tempoMapOf } from '../time/tempoMap';
import { IconButton } from '../ui/controls';
import { useNodeDrag, useResponse } from './analysis';
import { CurvePoint } from './CurvePoint';
import { nearestNote, noteBeats, timeSpan } from './delayView';
import { amountShare, amountText, amountTravel, BAND, fullShare, layout, peakShare, timeText, tripShare, yOf } from './feedbackView';
import { useGrip, type Travel } from './Grip';
import { ParamField } from './Knob';
import { freqToX, MAX_FREQ, MIN_FREQ } from './panelDraw';
import { ParamChoice } from './ParamButtons';
import type { PanelProps } from './panels';
import { PointSwing } from './PointSwing';
import { combFrequency } from './voiceFilters';

// The Feedback node's panel (docs/design/feedback-routing.md, section 3): what the loop does to a sound by itself, with nothing else in
// it, which is all that the node can know. As a time it is a click and each of its trips round; as a note, where the loop resonates and
// how strongly. The loop's length is a point on the axis and Amount one at the height of what comes round (Grip.tsx), which is below the
// axis where it comes round upside down.

const TIME = 0;
const SYNC = 1;
const NOTE = 2;

/** Room for what goes in at the left of the trips, in pixels. */
const LEFT = 10;
/** A point's room at the picture's edges, and with its name beside it, in pixels. */
const EDGE = 12;
const NAME = 54;

const GRID = [50, 100, 200, 500, 1000, 2000, 5000, 10000];
const NAMED = new Map([
  [100, '100'],
  [1000, '1k'],
  [10000, '10k'],
]);
const SEMITONES_ACROSS = 12 * Math.log2(MAX_FREQ / MIN_FREQ);

const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));
const widthOf = (held: HTMLElement) => held.closest('.feedback-graph')!.getBoundingClientRect().width;

/** Semitones along the frequency axis, whole ones unless dragged finely. */
const PITCH: Travel = {
  axis: 'x',
  pixels: (held) => (widthOf(held) * 240) / SEMITONES_ACROSS,
  snap: (value, fine) => (fine ? Math.round(value * 10) / 10 : Math.round(value)),
};

export function FeedbackPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const { width: w, height: h } = canvas.size;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const edit = useNodeDrag(track.id, node.id, node.params);
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const meters = useDawg((s) => s.telemetry.loops?.[`${track.id}:${node.id}`]);
  const bpm = useDawg((s) => (s.project ? tempoMapOf(s.project).bpmAt(s.telemetry.positionBeats * 15360) : 120));

  const mode = Math.round(node.params.mode ?? param('mode').default);
  const resonant = mode === NOTE;
  const synced = mode === SYNC;
  const above = value('above') >= 0.5;
  const places = layout(h);

  // The loop's length, by whichever of the three sets it. The time line stays as it is while that is dragged, so that the point is under
  // the pointer, unless it would leave the picture.
  const notes = param('note').choices;
  const beats = notes.map(noteBeats);
  const beat = 60 / bpm;
  const span = useRef(1);
  const heldSpan = useRef<number | null>(null);
  const longest = synced ? Math.max(...beats) * beat : param('time').max / 1000;
  const along: Travel = {
    axis: 'x',
    pixels: (held) => ((widthOf(held) - LEFT) * longest) / span.current,
    toShare: (v) => (synced ? beats[Math.round(v)] * beat : v / 1000) / longest,
    fromShare: (share) => (synced ? nearestNote(beats, (share * longest) / beat) : share * longest * 1000),
    snap: (v) => (synced ? Math.round(v) : Number(v.toPrecision(v >= 100 ? 3 : 2))),
  };
  const time = useGrip(track, node, param('time'), along);
  const note = useGrip(track, node, param('note'), along);
  const pitch = useGrip(track, node, param('pitch'), PITCH);
  const length = { [TIME]: time, [SYNC]: note, [NOTE]: pitch }[mode] ?? time;

  const tune = node.params.tune ?? param('tune').default;
  const heard = combFrequency(pitch.value, tune);
  const secondsOf = (v: number) => (resonant ? 1 / combFrequency(v, tune) : synced ? beats[Math.round(v)] * beat : v / 1000);

  // Without Above 100 % it stops there, and so does what modulation makes of it.
  const most = param('amount');
  const amount = useGrip(track, node, above ? most : { ...most, min: -100, max: 100 }, amountTravel(places, resonant, above));
  const level = above ? amount.value : clamp(amount.value, -100, 100);

  // What else is in the loop can make the shortest one longer, which the node tells while it runs. A note higher than that stays there.
  const reached = meters ? 12 * Math.log2(1000 / meters.shortestMs / combFrequency(0, tune)) : Infinity;
  const response = useResponse(node.type, {
    mode,
    pitch: Math.min(pitch.value, reached),
    tune,
    trim: node.params.trim ?? param('trim').default,
    amount: level,
    above: above ? 1 : 0,
  });
  const loop = response?.loop;
  const shortest = (meters?.shortestMs ?? loop?.shortestMs ?? 0) / 1000;
  const wanted = secondsOf(length.value);
  const tooShort = wanted < shortest * 0.9999;
  const seconds = Math.max(wanted, shortest);

  const fitting = timeSpan(2 * seconds, synced ? beat : 1, synced);
  if (resonant || !length.held) heldSpan.current = null;
  else if (heldSpan.current === null) heldSpan.current = span.current;
  if (heldSpan.current !== null && seconds > heldSpan.current) heldSpan.current = fitting;
  span.current = heldSpan.current ?? fitting;
  const total = span.current;

  // Where things are across the picture. A point whose place is beyond it stays at its edge.
  const timeX = (s: number) => LEFT + (s / total) * (w - LEFT);
  const pointX = (s: number) => (resonant ? clamp(freqToX(1 / s, w), EDGE, w - EDGE) : clamp(timeX(s), LEFT + 4, w - EDGE));
  const lengthX = pointX(wanted);
  const amountX = pointX(seconds);
  const amountY = (v: number) => yOf(places, amountShare(above ? v : clamp(v, -100, 100), resonant, above), v < 0);
  const sideAt = (x: number, text: string) => (x + 24 + text.length * 6.8 > w && x > w / 2 ? 'left' : 'right');

  const lengthText = `${resonant ? `${formatParam(pitch.param, pitch.value)} · ${noteOf(heard).replace(/ [+−]0 ct$/, '')}` : synced ? `${notes[Math.round(note.value)]} · ${timeText(wanted)}` : formatParam(time.param, time.value)}${tooShort ? ' · too short' : ''}`;
  const ringing = amountText(level, loop?.tripsToSilence, seconds);
  const lengthSide = sideAt(lengthX, lengthText);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    const { middle, top, foot } = places;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, w, h);
    ctx.font = font(theme, 'xs');
    ctx.textBaseline = 'alphabetic';
    ctx.lineWidth = 1;
    const line = (x1: number, y1: number, x2: number, y2: number) => {
      ctx.beginPath();
      ctx.moveTo(x1, y1);
      ctx.lineTo(x2, y2);
      ctx.stroke();
    };

    // The axis' lines and names, which leave room for the point's own.
    const from = lengthX - (lengthSide === 'left' ? NAME : EDGE);
    const to = lengthX + (lengthSide === 'right' ? NAME : EDGE);
    const mark = (at: number, name?: string) => {
      const x = Math.round(at) + 0.5;
      ctx.strokeStyle = theme.border;
      line(x, 0, x, top);
      line(x, foot, x, h);
      const half = name ? ctx.measureText(name).width / 2 + 4 : 0;
      if (!name || x + half > w || (x + half > from && x - half < to)) return;
      ctx.fillStyle = theme.textDim;
      ctx.textAlign = 'center';
      ctx.fillText(name, x, middle + 4);
    };
    if (resonant) GRID.forEach((f) => mark(freqToX(f, w), NAMED.get(f)));
    else {
      const step = synced ? beat * 2 ** Math.max(0, Math.ceil(Math.log2(total / beat / 8))) : total / 5;
      const named = synced ? Math.max(1, Math.round(total / step / 4)) : 1;
      for (let i = 1; i * step < total * 0.999; i++) {
        const beatsIn = (i * step) / beat;
        mark(timeX(i * step), i % named ? undefined : synced ? `${beatsIn} ${beatsIn === 1 ? 'beat' : 'beats'}` : timeText(i * step));
      }
    }

    // What is too short for this loop, or too high.
    const limitX = resonant ? freqToX(1 / shortest, w) : timeX(shortest);
    if (shortest > 0 && limitX > (resonant ? 0 : LEFT + 2) && limitX < w) {
      ctx.fillStyle = theme.warn;
      ctx.globalAlpha = 0.22;
      if (resonant) ctx.fillRect(limitX, top, w - limitX, BAND);
      else ctx.fillRect(0, top, limitX, BAND);
      ctx.globalAlpha = 1;
      ctx.fillRect(limitX - 0.5, top, 1, BAND);
    }
    ctx.strokeStyle = theme.borderStrong;
    line(0, top + 0.5, w, top + 0.5);
    line(0, foot - 0.5, w, foot - 0.5);

    if (above) {
      const full = resonant ? fullShare(above) : tripShare(1, above);
      ctx.strokeStyle = ctx.fillStyle = theme.warn;
      ctx.globalAlpha = 0.6;
      ctx.setLineDash([3, 3]);
      for (const upsideDown of [false, true]) line(0, yOf(places, full, upsideDown), w, yOf(places, full, upsideDown));
      ctx.setLineDash([]);
      ctx.globalAlpha = 1;
    }

    if (response && loop) {
      const upsideDown = level < 0;
      ctx.strokeStyle = theme.accent;
      if (resonant) {
        // Each resonance, fainter where they are too close to be told apart.
        const { x: frequencies, y: levels } = response;
        ctx.lineWidth = 1.75;
        frequencies.forEach((frequency, i) => {
          const x = freqToX(frequency, w);
          const next = i + 1 < frequencies.length ? freqToX(frequencies[i + 1], w) - x : 8;
          ctx.globalAlpha = clamp(next / 5, 0.3, 1);
          line(x, upsideDown ? foot : top, x, yOf(places, peakShare(levels[i], above), upsideDown));
        });
        ctx.globalAlpha = 0.4;
        ctx.strokeStyle = theme.text;
        ctx.lineWidth = 1;
        ctx.setLineDash([3, 3]);
        if (level !== 0) line(0, amountY(level), w, amountY(level));
      } else {
        // The click that goes in, and what comes round each time.
        ctx.lineWidth = 2.5;
        ctx.strokeStyle = theme.text;
        line(LEFT, top, LEFT, yOf(places, tripShare(1, above), false));
        ctx.strokeStyle = theme.accent;
        const trips = loop.trips.map((size, i) => ({ x: timeX(i * seconds), size })).filter(({ x }) => x <= w);
        for (const { x, size } of trips.slice(1)) {
          ctx.globalAlpha = clamp(0.35 + Math.abs(size), 0.35, 1);
          line(x, size < 0 ? foot : top, x, yOf(places, tripShare(size, above), size < 0));
        }
        ctx.globalAlpha = 0.4;
        ctx.strokeStyle = theme.text;
        ctx.lineWidth = 1;
        ctx.setLineDash([3, 3]);
        for (const down of [false, true]) {
          ctx.beginPath();
          trips.filter(({ size }) => size < 0 === down).forEach(({ x, size }, i) => ctx[i ? 'lineTo' : 'moveTo'](x, yOf(places, tripShare(size, above), down)));
          ctx.stroke();
        }
      }
      ctx.setLineDash([]);
      ctx.globalAlpha = 1;
      ctx.lineWidth = 1;
    }

    ctx.textAlign = 'right';
    if (above) {
      const y = yOf(places, resonant ? fullShare(above) : tripShare(1, above), false) + 4;
      ctx.fillStyle = theme.bg;
      // Left of the limit's lamp, which can be as high.
      const right = w - 50;
      ctx.fillRect(right - 36, y - 10, 40, 13);
      ctx.fillStyle = theme.warn;
      ctx.fillText('100 %', right, y);
    }
    ctx.fillStyle = theme.textDim;
    ctx.fillText('Upside down', w - 4, h - 4);
    ctx.textAlign = 'left';
    if (!resonant) ctx.fillText('In', LEFT + 5, top - 4);
    else if (amountX > 76 || amountY(level) > 26) ctx.fillText('Resonances', 4, 13);
    ctx.textAlign = 'left';
  });

  const setAbove = () => {
    edit.begin(['above', 'amount']);
    edit.set(above ? { above: 0, amount: level > 100 ? 100 : Math.max(-100, level) } : { above: 1 });
    edit.end();
  };

  return (
    <div className="device-panel feedback-panel dense-controls">
      <div className="feedback-header">
        <ParamChoice track={track} node={node} param={param('mode')} label="The loop's length" />
        {synced && (
          <select
            className="feedback-note"
            value={Math.round(note.value)}
            title="The loop's length as a note"
            aria-label="Length"
            onChange={(e) => note.edit.set(Number(e.target.value))}
          >
            {notes.map((name, i) => (
              <option key={name} value={i}>
                {name}
              </option>
            ))}
          </select>
        )}
        {resonant && <ParamField track={track} node={node} param={param('tune')} />}
        {resonant && <ParamField track={track} node={node} param={param('trim')} />}
        <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: 'above' }} contents>
          <div className="segmented toggles feedback-above">
            <button
              className={above ? 'active' : ''}
              aria-pressed={above}
              title="Let the loop grow. It stays under the node's limit, and rings until it's cleared."
              onClick={setAbove}
            >
              Above 100 %
            </button>
          </div>
        </MidiLearnable>
        <IconButton title="Clear: empty the loop now" aria-label="Clear" onClick={() => actions.clearNode(track.id, node.id)}>
          <Eraser size={13} />
        </IconButton>
      </div>
      <div className="feedback-graph">
        <canvas
          ref={canvas.ref}
          role="img"
          aria-label={resonant ? 'Where the loop resonates, and how strongly' : 'A click, and what comes of it each time round the loop'}
        />
        <span
          className={`feedback-limit ${meters?.limiting ? 'on' : ''}`}
          title="Lights when the loop reaches the node's limit, which is normal for a loop above 100 %"
        >
          Limit
        </span>
        {w > 0 && (
          <>
            <PointSwing grip={length} across x={(v) => `${pointX(secondsOf(v))}px`} y={() => `${places.middle}px`} />
            <PointSwing grip={amount} x={() => `${amountX}px`} y={(v) => `${amountY(v)}px`} />
            <CurvePoint
              key={mode}
              grip={length}
              name={resonant ? 'Pitch' : 'Length'}
              style={{ left: lengthX, top: places.middle }}
              side={lengthSide}
              text={lengthText}
              warn={tooShort ? `A loop can't be shorter than ${timeText(shortest)} with what is in it` : undefined}
            />
            <CurvePoint
              grip={amount}
              name="Amount"
              style={{ left: amountX, top: amountY(level) }}
              side={sideAt(amountX, ringing)}
              text={ringing}
              typing={String(Number(amount.value.toFixed(2)))}
            />
          </>
        )}
      </div>
    </div>
  );
}
