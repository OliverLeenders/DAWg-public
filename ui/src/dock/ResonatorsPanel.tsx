import { formatParam } from '../graph/params';
import { useResponse } from './analysis';
import { ChoiceSlot, Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { PartialsDisplay, SEMITONES_ACROSS } from './PartialsDisplay';
import { Section } from './Section';
import { useParam } from './useParam';

// The Resonators panel (docs/design/sound-nodes.md, ND4): what is struck over a picture of its partials
// (PartialsDisplay.tsx). Dragging across the picture moves the pitch (semitones from C4, which
// Note Expression's pitch drives in a voice graph), up and down the tone. Beside it, in two rows, where the partials lie
// and how it is struck, then how long they ring, and what comes out.

export function ResonatorsPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const pitch = useParam(track, node, param('pitch'));
  const tone = useParam(track, node, param('tone'));
  const values = Object.fromEntries(info.params.map((p) => [p.id, node.params[p.id] ?? p.default]));
  const partials = useResponse(node.type, { ...values, pitch: pitch.value, tone: tone.value });
  return (
    <div className="device-panel resonators-panel response-panel dense-controls">
      <div className="response-main">
        <ChoiceSlot track={track} node={node} param={param('model')} />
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
          {knob('stretch')}
          <ParamField track={track} node={node} param={param('partials')} />
        </Section>
        <Section label="Strike">
          {knob('position')}
          {knob('tone')}
        </Section>
        <Section label="Ring">
          {knob('decayMs')}
          {knob('damping')}
        </Section>
        <Section label="Output">
          {knob('width')}
          {knob('level')}
          {knob('mix')}
        </Section>
      </div>
    </div>
  );
}
