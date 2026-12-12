import { useMemo, useRef, type ReactNode } from 'react';
import type { ParamDescriptor } from '../bridge/protocol';
import { formatParam } from '../graph/params';
import { ChoiceSlot, Knob, ParamField } from './Knob';
import { freqToX, MAX_FREQ, MIN_FREQ } from './panelDraw';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { useParam } from './useParam';
import { combFrequency, combResponse, formantResponse, formantsAt, logFrequencies } from './voiceFilters';

// The panels of Comb and Formant (docs/design/voice-instrument-roadmap.md, E2, E3): each a picture of its frequency
// response, worked out as the engine's filter is (voiceFilters.ts), beside its controls, small (dense-controls).
//
// Comb: its mode over the picture, which shows the peaks (feedback) or notches (feed-forward) at the pitch it is tuned
// to (semitones from C4, which Note Expression's pitch drives in a voice graph) and its harmonics; dragging across it
// moves the pitch, up and down the amount. Beside it the pitch with a fine offset, the amount fed forward or back, the
// loop's damping (dimmed when feeding forward) and the mix.
//
// Formant: the five formants of the vowel, morphing from A through E, I and O to U, under the vowels to click; dragging
// across the picture shifts the formants, up and down moves through the vowels. Beside it the vowel, named in the
// section by the nearest one, the shift and the mix.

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

export function CombPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const pitch = useParam(track, node, param('pitch'));
  const amount = useParam(track, node, param('amount'));
  const values = {
    mode: node.params.mode ?? param('mode').default,
    pitch: pitch.value,
    fine: node.params.fine ?? 0,
    amount: amount.value,
    damping: node.params.damping ?? param('damping').default,
    mix: node.params.mix ?? param('mix').default,
  };
  const levels = useMemo(() => combResponse(values, FREQUENCIES), [values.mode, values.pitch, values.fine, values.amount, values.damping, values.mix]);
  const tuned = freqToX(combFrequency(values.pitch, values.fine), 100);
  return (
    <div className="device-panel comb-panel response-panel dense-controls">
      <div className="response-main">
        <ChoiceSlot track={track} node={node} param={param('mode')} />
        <ResponseDisplay
          levels={levels}
          range={[-36, 12]}
          label={`${formatParam(param('pitch'), values.pitch)} · ${formatParam(param('amount'), values.amount)}`}
          x={{ edit: pitch, param: param('pitch'), across: SEMITONES_ACROSS }}
          y={{ edit: amount, param: param('amount'), across: 200 }}
          title="Drag across to tune it, up and down for the amount (Shift: fine), double-click to reset"
        >
          {tuned >= 0 && tuned <= 100 && <line x1={tuned} x2={tuned} y1={0} y2={100} className="response-marker" />}
        </ResponseDisplay>
      </div>
      <div className="panel-sections response-sections">
        <Section label="Pitch">
          {knob('pitch')}
          <ParamField track={track} node={node} param={param('fine')} />
        </Section>
        <Section label="Comb">
          {knob('amount')}
          {knob('damping')}
          {knob('mix')}
        </Section>
      </div>
    </div>
  );
}

export function FormantPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const vowel = useParam(track, node, param('vowel'));
  const shift = useParam(track, node, param('shift'));
  const values = { vowel: vowel.value, shift: shift.value, mix: node.params.mix ?? param('mix').default };
  const levels = useMemo(() => formantResponse(values, FREQUENCIES), [values.vowel, values.shift, values.mix]);
  const formants = formantsAt(values.vowel, values.shift);
  const nearest = nearestVowel(values.vowel);
  return (
    <div className="device-panel formant-panel response-panel dense-controls">
      <div className="response-main">
        <div className="segmented-slot response-vowels" role="group" aria-label="Vowel">
          {VOWELS.map((name, i) => (
            <button
              key={name}
              className={`segment ${name === nearest ? 'active' : ''}`}
              title={`Vowel ${name}`}
              onClick={() => vowel.set((i / (VOWELS.length - 1)) * 100)}
            >
              {name}
            </button>
          ))}
        </div>
        <ResponseDisplay
          levels={levels}
          range={[-36, 24]}
          label={`${formatParam(param('vowel'), values.vowel)} · ${formatParam(param('shift'), values.shift)}`}
          x={{ edit: shift, param: param('shift'), across: SEMITONES_ACROSS }}
          y={{ edit: vowel, param: param('vowel'), across: 100 }}
          title="Drag across to shift the formants, up and down through the vowels (Shift: fine), double-click to reset"
        >
          {formants.map(({ frequency }, i) => {
            const x = freqToX(frequency, 100);
            return x >= 0 && x <= 100 && <line key={i} x1={x} x2={x} y1={0} y2={100} className="response-marker" />;
          })}
        </ResponseDisplay>
      </div>
      <div className="panel-sections response-sections">
        <Section label={`Vowel ${nearest}`}>
          <Knob track={track} node={node} param={param('vowel')} />
          <Knob track={track} node={node} param={param('shift')} />
          <Knob track={track} node={node} param={param('mix')} />
        </Section>
      </div>
    </div>
  );
}

type Axis = { edit: ReturnType<typeof useParam>; param: ParamDescriptor; across: number };

/**
 * A frequency response over a log frequency axis, -range..range dB up the side, which a drag changes two parameters
 * with: `x.across` of its value across the picture's width, `y.across` up its height. Double-click resets both.
 */
function ResponseDisplay({
  levels,
  range: [bottom, top],
  label,
  x,
  y,
  title,
  children,
}: {
  levels: number[];
  range: [number, number];
  label: string;
  x: Axis;
  y: Axis;
  title: string;
  children?: ReactNode;
}) {
  const drag = useRef<{ x: number; y: number; from: [number, number]; last: [number, number]; fine: boolean } | null>(null);
  const toY = (db: number) => ((top - Math.min(top, Math.max(bottom, db))) / (top - bottom)) * 100;
  const path = levels.map((db, i) => `${i ? 'L' : 'M'}${freqToX(FREQUENCIES[i], 100).toFixed(2)} ${toY(db).toFixed(2)}`).join('');
  const clamp = (axis: Axis, v: number) => Math.min(axis.param.max, Math.max(axis.param.min, v));
  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    x.edit.end();
    y.edit.end();
  };
  return (
    <div
      className="response-display"
      title={title}
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture(e.pointerId);
        const from: [number, number] = [x.edit.value, y.edit.value];
        drag.current = { x: e.clientX, y: e.clientY, from, last: from, fine: e.shiftKey };
        x.edit.begin();
        y.edit.begin();
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d) return;
        // Pressing or letting go of Shift carries on from where it is.
        if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, y: e.clientY, from: d.last, fine: e.shiftKey });
        const bounds = e.currentTarget.getBoundingClientRect();
        const fine = d.fine ? 10 : 1;
        const next: [number, number] = [
          clamp(x, d.from[0] + ((e.clientX - d.x) / Math.max(1, bounds.width * fine)) * x.across),
          clamp(y, d.from[1] - ((e.clientY - d.y) / Math.max(1, bounds.height * fine)) * y.across),
        ];
        d.last = next;
        x.edit.drag(next[0]);
        y.edit.drag(next[1]);
      }}
      onPointerUp={end}
      onPointerCancel={end}
      onDoubleClick={() => {
        x.edit.set(x.param.default);
        y.edit.set(y.param.default);
      }}
    >
      <svg viewBox="0 0 100 100" preserveAspectRatio="none">
        {GRID.map((f) => {
          const at = freqToX(f, 100);
          return <line key={f} x1={at} x2={at} y1={0} y2={100} className="response-grid" />;
        })}
        <line x1={0} x2={100} y1={toY(0)} y2={toY(0)} className="response-zero" />
        {children}
        <path d={`${path}L100 100L0 100Z`} className="response-fill" />
        <path d={path} className="response-curve" />
      </svg>
      <span className="response-label">{label}</span>
    </div>
  );
}
