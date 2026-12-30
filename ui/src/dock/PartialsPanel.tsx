import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { Knob, ParamField, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { PartialsDisplay, SEMITONES_ACROSS } from './PartialsDisplay';
import { Section } from './Section';
import { useParam } from './useParam';

// The Partials panel (docs/design/sound-nodes.md, ND18): a picture of its partials once all have come in, the bright part what
// Fall leaves of each after a second. Dragging across it moves the pitch, up and down the tilt. Beside it where the partials
// lie, how loud each is, the comb across them, how they come and go, how each drifts, and what comes out.

export function PartialsPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  const pitch = useParam(track, node, param('pitch'));
  const tilt = useParam(track, node, param('tilt'));
  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const partials = useResponse(node.type, { ...values, pitch: pitch.value, tilt: tilt.value });
  return (
    <div className="device-panel osc-panel grains-panel partials-panel dense-controls">
      <div className="osc-main">
        <PartialsDisplay
          partials={partials}
          label={`${formatParam(param('pitch'), pitch.value)} · ${formatParam(param('tilt'), tilt.value)}`}
          x={{ edit: pitch, param: param('pitch'), across: SEMITONES_ACROSS }}
          y={{ edit: tilt, param: param('tilt'), across: 30 }}
          title="Drag across to tune it, up and down for the tilt (Shift: fine), double-click to reset"
        />
      </div>
      <div className="panel-sections osc-sections">
        <Section label="Pitch">
          {knob('pitch')}
          {field('fine')}
          {knob('stretch')}
        </Section>
        <Section label="Levels">
          {field('partials')}
          {knob('tilt')}
          {knob('oddEven')}
        </Section>
        <Section label="Comb">
          {knob('comb', 'Depth')}
          {knob('combSpacing')}
          {knob('combShift')}
        </Section>
        <Section label="Come and go">
          {knob('riseMs')}
          {knob('fall')}
        </Section>
        <Section label="Drift">
          {knob('levelDrift', 'Level')}
          {knob('pitchDrift', 'Pitch')}
          {knob('driftRate', 'Rate')}
        </Section>
        <Section label="Output">
          {knob('level')}
          {knob('width')}
          {knob('randomPhase', 'Phase')}
          {field('seed')}
          <SlotToggle track={track} node={node} param={param('newPerPlay')} label="New" />
        </Section>
      </div>
    </div>
  );
}
