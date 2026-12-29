import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { ChoiceSlot, Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { PartialsDisplay, SEMITONES_ACROSS } from './PartialsDisplay';
import { Section } from './Section';
import { useParam } from './useParam';

// The Pipe panel (docs/design/sound-nodes.md, ND12): its harmonics, which the engine finds by playing it for a moment. In a voice
// graph, where an envelope blows and Breath is at 0, that is at the usual breath. Dragging across the picture moves the pitch
// (semitones from C4, which Note Expression's pitch drives in a voice graph), up and down the tone. Beside it, in two rows,
// its pitch and the breath, then how the jet meets the edge and what is heard of it.

export function PipePanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const pitch = useParam(track, node, param('pitch'));
  const tone = useParam(track, node, param('tone'));
  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const partials = useResponse(node.type, { ...values, pitch: pitch.value, tone: tone.value });
  return (
    <div className="device-panel pipe-panel response-panel dense-controls">
      <div className="response-main">
        <ChoiceSlot track={track} node={node} param={param('end')} />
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
        <Section label="Jet">
          {knob('overblow')}
          {knob('aim')}
        </Section>
        <Section label="Sound">{knob('tone')}</Section>
      </div>
    </div>
  );
}
