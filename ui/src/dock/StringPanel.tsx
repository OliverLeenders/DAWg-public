import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { PartialsDisplay, SEMITONES_ACROSS } from './PartialsDisplay';
import { Section } from './Section';
import { useParam } from './useParam';

// The String panel (docs/design/sound-nodes.md, ND6): its partials as they are plucked and a second later. Dragging across
// the picture moves the pitch (semitones from C4, which Note Expression's pitch drives in a voice graph), up and down the
// place where it is plucked. Beside it, in two rows, its pitch and the wire, then how it rings and how many there are.

export function StringPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const field = (id: string) => <ParamField track={track} node={node} param={param(id)} />;
  const pitch = useParam(track, node, param('pitch'));
  const position = useParam(track, node, param('position'));
  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const partials = useResponse(node.type, { ...values, pitch: pitch.value, position: position.value });
  return (
    <div className="device-panel string-panel response-panel dense-controls">
      <div className="response-main">
        <PartialsDisplay
          partials={partials}
          label={`${formatParam(param('pitch'), pitch.value)} · ${formatParam(param('position'), position.value)}`}
          x={{ edit: pitch, param: param('pitch'), across: SEMITONES_ACROSS }}
          y={{ edit: position, param: param('position'), across: 50 }}
          title="Drag across to tune it, up and down for where it is plucked (Shift: fine), double-click to reset"
        />
      </div>
      <div className="partials-sections">
        <Section label="Pitch">
          {knob('pitch')}
          {field('fine')}
        </Section>
        <Section label="Wire">
          {knob('position')}
          {knob('stiffness')}
        </Section>
        <Section label="Ring">
          {knob('decayMs')}
          {knob('damping')}
        </Section>
        <Section label="Strings">
          {field('strings')}
          {knob('detune')}
          {knob('coupling')}
        </Section>
      </div>
    </div>
  );
}
