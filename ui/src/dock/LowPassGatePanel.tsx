import { useMemo } from 'react';
import type { ParamDescriptor } from '../bridge/protocol';
import { paramActive } from '../graph/lfo';
import { useNodeAnalysis } from './analysis';
import { CurvePoint } from './CurvePoint';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { GATE_FLOOR_DB, GATE_SECONDS, GATE_TONES, gateCurves, lampFor } from './gateView';
import { useGrip, type Travel } from './Grip';
import { ParamChoice } from './ParamButtons';
import type { PanelProps } from './panels';
import { inPlane, SwingAcross } from './PlanePoint';

// The Low-pass Gate's panel (docs/design/sound-nodes.md, ND14): its mode over a picture of one strike, with the level of a low,
// a middle and a high tone over three seconds. What makes the strike is taken hold of there: Strike at the left edge, where it
// begins, Decay along the foot, where the light is down to a hundredth, and Open at the right edge, for what light stays, beside
// a bar for how much there is now. Velocity comes before the picture, as it does in the sound, and Colour and Resonance after it.

const TOP_DB = 12;
const toY = (db: number) => ((TOP_DB - Math.min(TOP_DB, Math.max(GATE_FLOOR_DB, db))) / (TOP_DB - GATE_FLOOR_DB)) * 100;
const TONE_NAMES = GATE_TONES.map((hz) => (hz >= 1000 ? `${hz / 1000} kHz` : `${hz} Hz`));

/** Along the picture's seconds, which are fewer than the longest decay. */
const alongTime = ({ min, max }: ParamDescriptor): Travel => ({
  axis: 'x',
  pixels: (held) => (held.closest('.response-display')!.getBoundingClientRect().width * (max - min)) / (GATE_SECONDS * 1000),
  toShare: (ms) => (ms - min) / (max - min),
  fromShare: (share) => min + share * (max - min),
  snap: Math.round,
});
const acrossTime = (ms: number) => ms / (GATE_SECONDS * 1000);
const STRIKE = edgeTravel('left', Math.round);
const OPEN = edgeTravel('right', Math.round);

export function LowPassGatePanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const strike = useGrip(track, node, param('strike'), STRIKE);
  const decay = useGrip(track, node, param('decay'), alongTime(param('decay')));
  const open = useGrip(track, node, param('open'), OPEN);
  const velocity = useGrip(track, node, param('velocity'), FADER);
  const colour = useGrip(track, node, param('colour'), FADER);
  const resonance = useGrip(track, node, param('resonance'), FADER);
  const mode = Math.round(node.params.mode ?? param('mode').default);
  const light = (useNodeAnalysis(track.id, node.id)?.meters as { light?: number } | null | undefined)?.light ?? 0;
  const curves = useMemo(
    () => gateCurves({ mode, strike: strike.value, open: open.value, decay: decay.value, colour: colour.value, resonance: resonance.value }),
    [mode, strike.value, open.value, decay.value, colour.value, resonance.value],
  );
  const foot = acrossTime(decay.value);

  return (
    <div className="device-panel gate-panel response-panel picture-panel dense-controls">
      <Fader grip={velocity} name="Velocity" />
      <div className="response-main">
        <div className="shaper-header">
          <ParamChoice track={track} node={node} param={param('mode')} label="Mode" />
          <span className="gate-tones">
            {TONE_NAMES.map((name, i) => (
              <span key={name} className={`gate-tone-${i}`}>
                {name}
              </span>
            ))}
          </span>
        </div>
        <div className="response-display edged" title={`A strike: how loud ${TONE_NAMES.join(', ')} are over ${GATE_SECONDS} seconds`}>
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
          </svg>
          <span className="gate-light" style={{ height: `calc(${lampFor(light)} * (100% - 38px))` }} />
          <SwingAcross grip={decay} across={acrossTime} down={1} />
          <CurvePoint grip={decay} name="Decay" style={inPlane(foot, 1)} side={foot > 0.6 ? 'left' : 'right'} />
          <EdgePoint grip={strike} name="Strike" edge="left" />
          <EdgePoint grip={open} name="Open" edge="right" />
        </div>
      </div>
      <Fader grip={colour} name="Colour" />
      <Fader grip={resonance} name="Resonance" idle={paramActive(node, 'resonance') ? undefined : 'Only the Low-pass mode resonates'} />
    </div>
  );
}
