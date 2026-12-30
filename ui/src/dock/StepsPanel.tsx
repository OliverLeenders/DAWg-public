import { useState } from 'react';
import { lfoSynced } from '../graph/lfo';
import { stepParam } from '../graph/stepShape';
import { StepsEditor } from '../graph/StepsEditor';
import { ChoiceSlot, Knob, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The Steps panel (docs/design/sound-nodes.md, ND17): the sequence as bars to draw in, with the chosen step's value, length and
// glide underneath, beside what applies to all of them.

export function StepsPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const count = Math.round(stepParam(node.params, 'steps'));
  const [chosen, setChosen] = useState(0);
  const selected = Math.min(chosen, count - 1);
  const number = selected + 1;

  return (
    <div className="device-panel adsr-panel steps-panel">
      <div className="panel-main">
        <StepsEditor track={track} node={node} info={info} selected={selected} onSelect={setChosen} />
        <div className="adsr-knobs">
          <Section label={`Step ${number}`}>
            <Knob key={`value${number}`} track={track} node={node} param={param(`value${number}`)} label="Value" />
            <Knob key={`length${number}`} track={track} node={node} param={param(`length${number}`)} label="Length" />
            <Knob key={`glide${number}`} track={track} node={node} param={param(`glide${number}`)} label="Glide" />
          </Section>
          <Section label="Sequence">
            <Knob track={track} node={node} param={param('steps')} />
            <SlotToggle track={track} node={node} param={param('sync')} label="Sync" />
            <Knob track={track} node={node} param={param(lfoSynced(node) ? 'cycle' : 'rateMs')} label="Each" />
          </Section>
          <Section label="Start">
            <SlotToggle
              track={track}
              node={node}
              param={param('retrigger')}
              hint="On, the sequence starts with every note; off, it runs with the song"
            />
            <ChoiceSlot track={track} node={node} param={param('mode')} />
          </Section>
        </div>
      </div>
    </div>
  );
}
