import { useMemo } from 'react';
import { formatParam } from '../graph/params';
import { useNodeAnalysis } from './analysis';
import { GATE_FLOOR_DB, GATE_SECONDS, GATE_TONES, gateCurves } from './gateView';
import { ChoiceSlot, Knob } from './Knob';
import type { PanelProps } from './panels';
import { usePlaneDrag } from './planeDrag';
import { Section } from './Section';
import { useParam } from './useParam';

// The Low-pass Gate's panel (docs/design/sound-nodes.md, ND14): its mode over a picture of one strike, with the level of a low,
// a middle and a high tone over three seconds, and at its right edge how much light there is now. A drag moves Decay across and
// Strike up.

const TOP_DB = 12;
const toY = (db: number) => ((TOP_DB - Math.min(TOP_DB, Math.max(GATE_FLOOR_DB, db))) / (TOP_DB - GATE_FLOOR_DB)) * 100;
const TONE_NAMES = GATE_TONES.map((hz) => (hz >= 1000 ? `${hz / 1000} kHz` : `${hz} Hz`));

export function LowPassGatePanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const strike = useParam(track, node, param('strike'));
  const decay = useParam(track, node, param('decay'));
  const open = useParam(track, node, param('open')).value;
  const colour = useParam(track, node, param('colour')).value;
  const resonance = useParam(track, node, param('resonance')).value;
  const mode = Math.round(node.params.mode ?? param('mode').default);
  const light = (useNodeAnalysis(track.id, node.id)?.meters as { light?: number } | null | undefined)?.light ?? 0;
  const curves = useMemo(
    () => gateCurves({ mode, strike: strike.value, open, decay: decay.value, colour, resonance }),
    [mode, strike.value, open, decay.value, colour, resonance],
  );
  const drag = usePlaneDrag({ edit: decay, param: param('decay'), across: GATE_SECONDS * 1000 }, { edit: strike, param: param('strike'), across: 100 });

  return (
    <div className="device-panel gate-panel response-panel dense-controls">
      <div className="response-main">
        <ChoiceSlot track={track} node={node} param={param('mode')} />
        <div
          className="response-display"
          title={`A strike: how loud ${TONE_NAMES.join(', ')} are over ${GATE_SECONDS} seconds. Drag across for Decay, up for Strike (Shift key: fine), double-click to reset`}
          {...drag}
        >
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="How a strike dies away">
            {Array.from({ length: GATE_SECONDS - 1 }, (_, i) => {
              const x = ((i + 1) / GATE_SECONDS) * 100;
              return <line key={x} x1={x} x2={x} y1={0} y2={100} className="response-grid" />;
            })}
            <line x1={0} x2={100} y1={toY(0)} y2={toY(0)} className="response-zero" />
            {curves.map((levels, i) => (
              <path
                key={GATE_TONES[i]}
                className={`response-curve gate-tone-${i}`}
                d={levels.map((db, k) => `${k ? 'L' : 'M'}${((k / (levels.length - 1)) * 100).toFixed(2)} ${toY(db).toFixed(2)}`).join('')}
              />
            ))}
            <rect className="gate-light" x={98.5} width={1.5} y={100 - 100 * light} height={100 * light} />
          </svg>
          <span className="response-label">
            {formatParam(param('decay'), decay.value)} · {formatParam(param('strike'), strike.value)}
          </span>
          <span className="response-label gate-tones">
            {TONE_NAMES.map((name, i) => (
              <span key={name} className={`gate-tone-${i}`}>
                {name}
              </span>
            ))}
          </span>
        </div>
      </div>
      <div className="partials-sections">
        <Section label="Light">
          {knob('strike')}
          {knob('velocity')}
          {knob('open')}
          {knob('decay')}
        </Section>
        <Section label="Tone">
          {knob('colour')}
          {knob('resonance')}
        </Section>
      </div>
    </div>
  );
}
