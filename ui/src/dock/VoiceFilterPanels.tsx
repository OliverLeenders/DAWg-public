import { useMemo, type ReactNode } from 'react';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type GripState, type Travel } from './Grip';
import { paramActive } from '../graph/lfo';
import { freqToX, MAX_FREQ, MIN_FREQ } from './panelDraw';
import { ParamChoice } from './ParamButtons';
import { usePlaneDrag } from './planeDrag';
import type { PanelProps } from './panels';
import { inPlane, Plane, PlanePoint, POINT_INSET, SwingAcross, SwingUp } from './PlanePoint';
import { combFrequency, combResponse, formantResponse, formantsAt, logFrequencies } from './voiceFilters';

// The panels of Comb and Formant (docs/design/voice-instrument-roadmap.md, E2, E3): each a picture of its frequency
// response, worked out as the engine's filter is (voiceFilters.ts), which is held anywhere to move the point in it
// (PlanePoint.tsx), and faders for the rest.
//
// Comb: its mode over the picture, which shows the peaks (feedback) or notches (feed-forward) at the pitch it is tuned
// to (semitones from C4, which Note Expression's pitch drives in a voice graph) and its harmonics. The point stands at that
// pitch, as high as the amount fed forward or back; the fine offset is a point along the foot. Beside it the loop's damping
// (dimmed when feeding forward) and the mix.
//
// Formant: the five formants of the vowel, morphing from A at the foot through E, I and O to U at the top, with the vowels to
// click up the side. The point is as high as the vowel, and as far from the middle as the formants are shifted.

const VOWELS = ['A', 'E', 'I', 'O', 'U'];

/** The vowel nearest a Vowel position, 0 to 100 %. */
export function nearestVowel(position: number) {
  const index = Math.round((Math.min(100, Math.max(0, position)) / 100) * (VOWELS.length - 1));
  return VOWELS[index];
}

// The pictures' frequencies, and the semitones a drag across their whole width moves.
const FREQUENCIES = logFrequencies(2000);
const SEMITONES_ACROSS = 12 * Math.log2(MAX_FREQ / MIN_FREQ);
const GRID = [50, 100, 200, 500, 1000, 2000, 5000, 10000];

/** The point's two ways, for each parameter by itself: semitones along the frequency axis, and all of a parameter up the picture. */
const pictureOf = (held: HTMLElement) => held.closest('.response-display')!.getBoundingClientRect();
const SEMITONES: Travel = { axis: 'x', pixels: (held) => pictureOf(held).width };
const UPWARDS: Travel = { axis: 'y', pixels: (held) => pictureOf(held).height - 2 * POINT_INSET };
const FINE = edgeTravel('foot', Math.round);

/** Where a frequency is across the picture, 0 to 1. */
const shareOf = (hz: number) => freqToX(hz, 1);

export function CombPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const pitch = useGrip(track, node, param('pitch'), SEMITONES);
  const amount = useGrip(track, node, param('amount'), UPWARDS);
  const fine = useGrip(track, node, param('fine'), FINE);
  const damping = useGrip(track, node, param('damping'), FADER);
  const mix = useGrip(track, node, param('mix'), FADER);
  const values = {
    mode: node.params.mode ?? param('mode').default,
    pitch: pitch.value,
    fine: fine.value,
    amount: amount.value,
    damping: damping.value,
    mix: mix.value,
  };
  const levels = useMemo(() => combResponse(values, FREQUENCIES), [values.mode, values.pitch, values.fine, values.amount, values.damping, values.mix]);
  const tuned = shareOf(combFrequency(values.pitch, values.fine)) * 100;
  return (
    <div className="device-panel comb-panel response-panel picture-panel dense-controls">
      <div className="response-main">
        <div className="shaper-header">
          <ParamChoice track={track} node={node} param={param('mode')} label="Mode" />
        </div>
        <ResponseDisplay
          levels={levels}
          range={[-36, 12]}
          x={{ grip: pitch, name: 'Pitch', across: SEMITONES_ACROSS }}
          y={{ grip: amount, name: 'Amount' }}
          at={(semitones, percent) => [shareOf(combFrequency(semitones, fine.value)), (100 - percent) / 200]}
          title="Drag across to tune it, up and down for the amount (Shift: fine), double-click to reset"
          edge={<EdgePoint grip={fine} name="Fine" edge="foot" />}
        >
          {tuned >= 0 && tuned <= 100 && <line x1={tuned} x2={tuned} y1={0} y2={100} className="response-marker" />}
        </ResponseDisplay>
      </div>
      <Fader grip={damping} name="Damping" idle={paramActive(node, 'damping') ? undefined : 'Damping is in the feedback loop, which Feed-forward has none of'} />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}

export function FormantPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const vowel = useGrip(track, node, param('vowel'), UPWARDS);
  const shift = useGrip(track, node, param('shift'), SEMITONES);
  const mix = useGrip(track, node, param('mix'), FADER);
  const values = { vowel: vowel.value, shift: shift.value, mix: mix.value };
  const levels = useMemo(() => formantResponse(values, FREQUENCIES), [values.vowel, values.shift, values.mix]);
  const formants = formantsAt(values.vowel, values.shift);
  const nearest = nearestVowel(values.vowel);
  return (
    <div className="device-panel formant-panel response-panel picture-panel dense-controls">
      <div className="response-main">
        <ResponseDisplay
          levels={levels}
          range={[-36, 24]}
          x={{ grip: shift, name: 'Shift', across: SEMITONES_ACROSS }}
          y={{ grip: vowel, name: 'Vowel' }}
          at={(semitones, percent) => [0.5 + semitones / SEMITONES_ACROSS, 1 - percent / 100]}
          title="Drag across to shift the formants, up and down through the vowels (Shift: fine), double-click to reset"
          edge={VOWELS.map((name, i) => (
            <button
              key={name}
              className={`response-vowel ${name === nearest ? 'active' : ''}`}
              style={{ top: inPlane(0, 1 - i / (VOWELS.length - 1)).top }}
              title={`Vowel ${name}`}
              aria-pressed={name === nearest}
              onPointerDown={(e) => e.stopPropagation()}
              onDoubleClick={(e) => e.stopPropagation()}
              onClick={() => vowel.edit.set((i / (VOWELS.length - 1)) * 100)}
            >
              {name}
            </button>
          ))}
        >
          {formants.map(({ frequency }, i) => {
            const x = shareOf(frequency) * 100;
            return x >= 0 && x <= 100 && <line key={i} x1={x} x2={x} y1={0} y2={100} className="response-marker" />;
          })}
        </ResponseDisplay>
      </div>
      <Fader grip={mix} name="Mix" />
    </div>
  );
}

/**
 * A frequency response over a log frequency axis, with the levels in `range` (dB) up the side, held anywhere to move the point
 * in it: `x.across` of its value across the picture's width, and all of `y` up its height. `at` says where the point is for two
 * values, in shares of the picture. `edge` is what else is taken hold of, at the picture's edges.
 */
function ResponseDisplay({
  levels,
  range: [bottom, top],
  x,
  y,
  at,
  title,
  edge,
  children,
}: {
  levels: number[];
  range: [number, number];
  x: { grip: GripState; name: string; across: number };
  y: { grip: GripState; name: string };
  at: (x: number, y: number) => [across: number, down: number];
  title: string;
  edge: ReactNode;
  children?: ReactNode;
}) {
  const { min, max } = y.grip.param;
  const handlers = usePlaneDrag(
    { edit: x.grip.edit, param: x.grip.param, across: x.across },
    { edit: y.grip.edit, param: y.grip.param, across: max - min, inset: 2 * POINT_INSET },
  );
  const toY = (db: number) => ((top - Math.min(top, Math.max(bottom, db))) / (top - bottom)) * 100;
  const path = levels.map((db, i) => `${i ? 'L' : 'M'}${freqToX(FREQUENCIES[i], 100).toFixed(2)} ${toY(db).toFixed(2)}`).join('');
  const [across, down] = at(x.grip.value, y.grip.value);
  return (
    <Plane className="response-display edged" title={title} handlers={handlers}>
      {(held) => (
        <>
          <svg viewBox="0 0 100 100" preserveAspectRatio="none">
            {GRID.map((f) => {
              const line = freqToX(f, 100);
              return <line key={f} x1={line} x2={line} y1={0} y2={100} className="response-grid" />;
            })}
            <line x1={0} x2={100} y1={toY(0)} y2={toY(0)} className="response-zero" />
            {children}
            <path d={`${path}L100 100L0 100Z`} className="response-fill" />
            <path d={path} className="response-curve" />
          </svg>
          <SwingAcross grip={x.grip} across={(value) => at(value, y.grip.value)[0]} down={down} />
          <SwingUp grip={y.grip} across={across} down={(value) => at(x.grip.value, value)[1]} />
          {edge}
          <PlanePoint x={x} y={y} style={inPlane(across, down)} side={`${down > 0.7 ? 'above-' : ''}${across > 0.6 ? 'left' : 'right'}`} held={held} />
        </>
      )}
    </Plane>
  );
}
