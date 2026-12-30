import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { ChoiceSlot, Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { PartialsDisplay, SEMITONES_ACROSS } from './PartialsDisplay';
import { Section } from './Section';
import { useParam } from './useParam';

// The Reed panel (docs/design/sound-nodes.md, ND15), laid out as Pipe's: its harmonics, which the engine finds by playing it for a
// moment, at the usual breath where an envelope blows and the knob is at 0. Dragging across the picture moves the pitch, up and
// down the tone. Beside it its pitch and the breath, then how the lips hold the reed and what is heard of it.

export function ReedPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const pitch = useParam(track, node, param('pitch'));
  const tone = useParam(track, node, param('tone'));
  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const partials = useResponse(node.type, { ...values, pitch: pitch.value, tone: tone.value });
  return (
    <div className="device-panel reed-panel response-panel dense-controls">
      <div className="response-main">
        <ChoiceSlot track={track} node={node} param={param('bore')} />
        <PartialsDisplay
          partials={partials}
          label={`${formatParam(param('pitch'), pitch.value)} · ${formatParam(param('tone'), tone.value)}`}
          x={{ edit: pitch, param: param('pitch'), across: SEMITONES_ACROSS }}
          y={{ edit: tone, param: param('tone'), across: 200 }}
          title="Drag across to tune it, up and down for the tone (Shift: fine), double-click to reset"
        />
      </div>
      <div className="partials-sections">
        <Section label="Pitch">
          {knob('pitch')}
          <ParamField track={track} node={node} param={param('fine')} />
        </Section>
        <Section label="Breath">
          {knob('breath')}
          {knob('air')}
        </Section>
        <Section label="Reed">{knob('bite')}</Section>
        <Section label="Sound">
          {knob('tone')}
          {knob('twang')}
        </Section>
      </div>
    </div>
  );
}
