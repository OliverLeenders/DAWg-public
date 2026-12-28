import { StagesEditor } from '../graph/StagesEditor';
import { ChoiceSlot, Knob, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The Stages panel (docs/design/sound-nodes.md, ND1 to ND3): the envelope as an editable graph, with a knob for each time and
// level underneath, and what applies to all four stages beside them.

export function StagesPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;

  return (
    <div className="device-panel adsr-panel stages-panel">
      <div className="panel-main">
        <StagesEditor track={track} node={node} info={info} />
        <div className="adsr-knobs">
          <Section label="Times">
            {[1, 2, 3, 4].map((stage) => (
              <Knob key={stage} track={track} node={node} param={param(`time${stage}Ms`)} label={`T${stage}`} />
            ))}
          </Section>
          <Section label="Levels">
            {[1, 2, 3, 4].map((stage) => (
              <Knob key={stage} track={track} node={node} param={param(`level${stage}`)} label={`L${stage}`} />
            ))}
          </Section>
          <Section label="All">
            <Knob track={track} node={node} param={param('speed')} />
            <ChoiceSlot track={track} node={node} param={param('curve')} />
            <SlotToggle
              track={track}
              node={node}
              param={param('constantRate')}
              label="Rate"
              hint="Constant rate: a time is that of the whole way from 0 to 100 %, so a shorter way ends sooner"
            />
            <SlotToggle track={track} node={node} param={param('loop')} />
          </Section>
        </div>
      </div>
    </div>
  );
}
