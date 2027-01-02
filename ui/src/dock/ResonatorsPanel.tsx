import { useLayoutEffect } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { paramActive } from '../graph/lfo';
import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { CurvePoint } from './CurvePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import { ChoiceSlot, ParamField } from './Knob';
import { freqToX, MAX_FREQ, MIN_FREQ } from './panelDraw';
import type { PanelProps } from './panels';
import { PointSwing } from './PointSwing';
import { AXIS, highsAt, keyOf, layout, LEVEL_RANGE, LEVEL_TOP, levelY, ringAt, ringPerOctave, ringY, STRETCH_AT, stretched, stretchFor, toneLineAt } from './resonators';
import { StruckThing, strikeTravel } from './StruckThing';
import { combFrequency } from './voiceFilters';
import { WIDTH, WidthColumn } from './WidthColumn';

// The Resonators panel (docs/design/sound-nodes.md, ND4): what is struck, with the point where (StruckThing.tsx), and its partials as
// the engine works them out, each a line at its frequency: up from the axis as loud as it is when struck, and down as long as it rings.
// The controls are points in that picture (Grip.tsx). The note is Pitch along the axis and Decay below it; two octaves up, Stretch
// moves the partials apart; and four octaves up, where Tone stops, are Tone, which tilts the levels, and Damping, which tilts the
// times. Then Width, Level and Mix. How many partials there are and the fine tuning are numbers.

const OCTAVES_ACROSS = Math.log2(MAX_FREQ / MIN_FREQ);
/** A point's radius with the room it needs at the picture's edge, in pixels. */
const EDGE = 9;
/** How near to the right edge the note's points and the highs' can get, and to each other, so that both can be taken hold of. */
const NOTE_RIGHT = 62;
const HIGHS_LEFT = 40;
const APART = 20;
/** Room for a name beside a point. */
const NAME = 58;
/** About how wide a character of a value is, and what is beside the text, in pixels. */
const CHARACTER = 6.8;
const BESIDE = 26;

const GRID = [50, 100, 200, 500, 1000, 2000, 5000, 10000];
const NAMED = new Map([
  [100, '100'],
  [1000, '1k'],
  [10000, '10k'],
]);
const TIMES = new Map([
  [0.1, '0.1 s'],
  [1, '1 s'],
  [10, '10 s'],
]);

const WHOLE: Travel = { ...FADER, snap: Math.round };
const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));
const boxOf = (held: HTMLElement) => held.closest('.partials-graph')!.getBoundingClientRect();
const layoutOf = (held: HTMLElement) => layout(boxOf(held).height);

/** Semitones along the frequency axis, whole ones unless dragged finely. */
const PITCH: Travel = {
  axis: 'x',
  pixels: (held) => boxOf(held).width * (240 / 12 / OCTAVES_ACROSS),
  snap: (value, fine) => (fine ? Math.round(value * 10) / 10 : Math.round(value)),
};
const DECAY: Travel = {
  axis: 'y',
  pixels: (held) => -layoutOf(held).ringHeight,
  // The picture goes over the parameter's own range.
  toShare: (ms) => ringY({ axis: 0, ring: 0, ringHeight: 1 }, ms / 1000),
  fromShare: (share) => 10 * Math.pow(6000, share),
  snap: (ms) => Number(ms.toPrecision(3)),
};

export function ResonatorsPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const { width: w, height: h } = canvas.size;
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const model = node.params.model ?? param('model').default;
  const fine = node.params.fine ?? param('fine').default;

  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const slopes = useResponse(node.type, values)?.slopes;

  const position = useGrip(track, node, param('position'), strikeTravel(model));
  const pitch = useGrip(track, node, param('pitch'), PITCH);
  const stretch = useGrip(track, node, param('stretch'), {
    axis: 'x',
    pixels: (held) => boxOf(held).width,
    toShare: (value) => (slopes ? stretched(slopes, value, STRETCH_AT) / OCTAVES_ACROSS : 0),
    fromShare: (share) => (slopes ? stretchFor(slopes, share * OCTAVES_ACROSS, STRETCH_AT) : 0),
    snap: Math.round,
  });
  const tone = useGrip(track, node, param('tone'), {
    axis: 'y',
    pixels: (held) => (slopes ? ((slopes.toneDb * highsAt(slopes)) / LEVEL_RANGE) * (layoutOf(held).axis - LEVEL_TOP) : 1),
    snap: Math.round,
  });
  const decay = useGrip(track, node, param('decayMs'), DECAY);
  const damping = useGrip(track, node, param('damping'), {
    axis: 'y',
    pixels: (held) => (slopes ? slopes.dampingHalves * highsAt(slopes) * ringPerOctave(layoutOf(held)) : 1),
    snap: Math.round,
  });
  const width = useGrip(track, node, param('width'), WIDTH);
  const level = useGrip(track, node, param('level'), FADER);
  const mix = useGrip(track, node, param('mix'), WHOLE);

  const partials = useResponse(node.type, {
    ...values,
    position: position.value,
    pitch: pitch.value,
    stretch: stretch.value,
    tone: tone.value,
    decayMs: decay.value,
    damping: damping.value,
  });

  // Where the points are across the picture. What lies beyond it stays at its edge, the note's points clear of the highs'.
  const places = layout(h);
  const acrossAt = (semitones: number, octaves: number) => freqToX(combFrequency(semitones, fine) * Math.pow(2, octaves), w);
  const noteAt = (semitones: number) => clamp(acrossAt(semitones, 0), EDGE, w - NOTE_RIGHT);
  const noteX = noteAt(pitch.value);
  const highs = slopes ? highsAt(slopes) : 0;
  const highsX = clamp(acrossAt(pitch.value, highs), HIGHS_LEFT, w - EDGE - 2);
  const stretchAt = (value: number) => (slopes ? clamp(acrossAt(pitch.value, stretched(slopes, value, STRETCH_AT)), noteX + APART, w - EDGE - 2) : 0);
  const stretchX = stretchAt(stretch.value);

  const onAxis = `${places.axis + AXIS / 2}px`;
  const toneAtHighs = (value: number) => (slopes ? levelY(places, toneLineAt(slopes, value, highs)) : 0);
  const decayY = (ms: number) => ringY(places, ms / 1000);
  // A time too short for the picture is at its top.
  const dampingY = (value: number) => (slopes ? clamp(ringY(places, ringAt(slopes, decay.value, value, highs)), places.axis + AXIS + 4, h - EDGE) : 0);

  // A name goes to the left of the note's points where its value has room there, and to the right otherwise.
  const pitchText = `${formatParam(pitch.param, pitch.value)} · ${keyOf(pitch.value, fine)}`;
  const leftOf = (x: number, text: string) => x > text.length * CHARACTER + BESIDE;
  const pitchLeft = leftOf(noteX, pitchText);
  const pitchSide = pitchLeft ? 'left' : stretchX - noteX > NAME - 6 ? 'right' : 'above-right';
  const rightOf = (x: number) => (x < w - NAME - 8 ? 'right' : 'left');
  // Against the right edge its name would run over the Decay's point beside it.
  const dampingSide = rightOf(highsX) === 'left' && highsX - noteX < NAME + 8 ? 'above-left' : rightOf(highsX);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || w < 16 || h < 16) return;
    const theme = readTheme();
    const { axis } = places;
    const foot = axis + AXIS;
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

    // The frequencies, whose names are on the axis where the points' names leave room.
    const taken = partials
      ? [
          [noteX - (pitchSide === 'left' ? NAME - 10 : 12), noteX + (pitchSide === 'right' ? NAME - 10 : 12)],
          [stretchX - (rightOf(stretchX) === 'left' ? NAME : 12), stretchX + (rightOf(stretchX) === 'right' ? NAME : 12)],
        ]
      : [];
    ctx.strokeStyle = theme.border;
    ctx.fillStyle = theme.textDim;
    ctx.textAlign = 'center';
    for (const f of GRID) {
      const x = Math.round(freqToX(f, w)) + 0.5;
      line(x, 0, x, axis);
      line(x, foot, x, h);
      const name = NAMED.get(f);
      if (name && !taken.some(([from, to]) => x + 12 > from && x - 12 < to)) ctx.fillText(name, x, axis + 12);
    }

    // The times, whose names are at the left unless the Decay's point is there.
    ctx.textAlign = 'left';
    const close = ringY(places, 10) - ringY(places, 1) < 13;
    for (const [t, name] of TIMES) {
      const y = Math.round(ringY(places, t)) + 0.5;
      line(0, y, w, y);
      if (close && t !== 1) continue;
      if (noteX > NAME || Math.abs(y - decayY(decay.value)) > 14) ctx.fillText(name, 4, y + 4);
    }
    ctx.strokeStyle = theme.borderStrong;
    line(0, axis + 0.5, w, axis + 0.5);
    line(0, foot - 0.5, w, foot - 0.5);

    if (partials && slopes) {
      // Each partial, whose time is as bright as it is loud.
      ctx.strokeStyle = theme.accent;
      ctx.lineWidth = 1.75;
      partials.x.forEach((frequency, i) => {
        const x = freqToX(frequency, w);
        const db = partials.y[i];
        if (x < 0 || x > w) return;
        ctx.globalAlpha = 1;
        if (db > -LEVEL_RANGE) line(x, axis, x, levelY(places, db));
        ctx.globalAlpha = clamp(1.15 + db / LEVEL_RANGE, 0.22, 1);
        const end = ringY(places, partials.decays?.[i] ?? 0);
        if (end > foot) line(x, foot, x, end);
      });

      // What Tone and Damping do to them, as lines over all frequencies.
      ctx.strokeStyle = theme.text;
      ctx.globalAlpha = 0.5;
      ctx.lineWidth = 1;
      ctx.setLineDash([3, 3]);
      const note = combFrequency(pitch.value, fine);
      const trace = (top: number, height: number, toY: (octaves: number) => number) => {
        ctx.save();
        ctx.beginPath();
        ctx.rect(0, top, w, height);
        ctx.clip();
        ctx.beginPath();
        for (let x = 0; x <= w; x += 2) ctx[x === 0 ? 'moveTo' : 'lineTo'](x, toY(Math.log2(MIN_FREQ / note) + (x / w) * OCTAVES_ACROSS));
        ctx.stroke();
        ctx.restore();
      };
      trace(0, axis, (octaves) => levelY(places, toneLineAt(slopes, tone.value, octaves)));
      trace(foot, h - foot, (octaves) => ringY(places, ringAt(slopes, decay.value, damping.value, octaves)));
      ctx.setLineDash([]);

      // How far apart the partials are.
      ctx.lineWidth = 2;
      line(noteX, axis + AXIS / 2, stretchX, axis + AXIS / 2);
      ctx.globalAlpha = 1;
    }

    ctx.fillStyle = theme.textDim;
    ctx.fillText('Loudness', 4, 13);
    ctx.textAlign = 'right';
    ctx.fillText('Ring time', w - 4, h - 4);
    ctx.textAlign = 'left';
  });

  return (
    <div className="device-panel resonators-panel dense-controls">
      <div className="struck-main">
        <ChoiceSlot track={track} node={node} param={param('model')} />
        <StruckThing
          grip={position}
          model={model}
          idle={paramActive(node, 'position') ? undefined : 'Position does nothing for Semitones, whose strings are as loud wherever they are struck'}
        />
        <div className="struck-numbers">
          <ParamField track={track} node={node} param={param('partials')} />
          <ParamField track={track} node={node} param={param('fine')} />
        </div>
      </div>
      <div className="partials-graph">
        <canvas ref={canvas.ref} role="img" aria-label="The partials: how loud each is when struck, and how long it rings" />
        {partials && slopes && w > 0 && (
          <>
            <PointSwing grip={pitch} across x={(v) => `${noteAt(v)}px`} y={() => onAxis} />
            <PointSwing grip={stretch} across x={(v) => `${stretchAt(v)}px`} y={() => onAxis} />
            <PointSwing grip={tone} x={() => `${highsX}px`} y={(v) => `${toneAtHighs(v)}px`} />
            <PointSwing grip={decay} x={() => `${noteX}px`} y={(v) => `${decayY(v)}px`} />
            <PointSwing grip={damping} x={() => `${highsX}px`} y={(v) => `${dampingY(v)}px`} />
            <CurvePoint grip={stretch} name="Stretch" style={{ left: stretchX, top: onAxis }} side={rightOf(stretchX)} />
            <CurvePoint grip={pitch} name="Pitch" style={{ left: noteX, top: onAxis }} side={pitchSide} text={pitchText} />
            <CurvePoint grip={tone} name="Tone" style={{ left: highsX, top: toneAtHighs(tone.value) }} side={rightOf(highsX)} />
            <CurvePoint grip={damping} name="Damping" style={{ left: highsX, top: dampingY(damping.value) }} side={dampingSide} />
            <CurvePoint
              grip={decay}
              name="Decay"
              style={{ left: noteX, top: decayY(decay.value) }}
              side={leftOf(noteX, formatParam(decay.param, decay.value)) ? 'left' : 'right'}
            />
          </>
        )}
      </div>
      <WidthColumn grip={width} />
      <Fader grip={level} name="Level" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
