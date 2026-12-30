import { formatParam } from '../graph/params';
import { Knob } from './Knob';
import type { PanelProps } from './panels';
import { usePlaneDrag } from './planeDrag';
import { Section } from './Section';
import { NOTE_HZ, overtones, TOP_HZ, type Overtone } from './shifterView';
import { useParam } from './useParam';

// The Frequency Shifter's panel (docs/design/modern-bass.md, MB7): the overtones of a note as faint lines, and over them where
// the shift puts each, the two sides in two colours once Spread parts them. A drag moves them across, and apart going up.

const SPREAD_UP = 400;

const lines = (stems: Overtone[], className: string) =>
  stems.map(({ x, height }, i) => <line key={`${className}-${i}`} className={className} x1={x} x2={x} y1={100 - height} y2={100} />);

export function FrequencyShifterPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const shift = useParam(track, node, param('shift'));
  const spread = useParam(track, node, param('spread'));
  const fine = useParam(track, node, param('fine')).value;
  const drag = usePlaneDrag({ edit: shift, param: param('shift'), across: TOP_HZ }, { edit: spread, param: param('spread'), across: SPREAD_UP });
  const centre = shift.value + fine;

  return (
    <div className="device-panel shifter-panel response-panel dense-controls">
      <div className="response-main">
        <div
          className="response-display"
          title={`A ${NOTE_HZ} Hz note's overtones, and where they go. Drag across for Shift, up for Spread (Shift key: fine), double-click to reset`}
          {...drag}
        >
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="Where the overtones of a note go">
            {lines(overtones(0), 'shifter-before')}
            {spread.value > 0 && lines(overtones(centre - spread.value), 'shifter-after right')}
            {lines(overtones(centre + spread.value), 'shifter-after')}
          </svg>
          <span className="response-label">
            {formatParam(param('shift'), centre)}
            {spread.value > 0 && ` ± ${formatParam(param('spread'), spread.value)}`}
          </span>
        </div>
      </div>
      <div className="partials-sections">
        <Section label="Shift">
          {knob('shift')}
          {knob('fine')}
          {knob('spread')}
        </Section>
        <Section label="Output">
          {knob('feedback')}
          {knob('mix')}
        </Section>
      </div>
    </div>
  );
}
