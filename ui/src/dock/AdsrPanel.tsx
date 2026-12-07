import { AdsrEditor } from '../graph/AdsrEditor';
import { Knob, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The ADSR's panel (docs/design/modulation.md, M3): its envelope as an editable graph, with the knobs for its times and
// sustain level underneath. The segments' curves are edited only in the graph. Delay, Hold and Loop
// (docs/design/voice-instrument-roadmap.md, B6) are knobs and a toggle beside them.

export function AdsrPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;

  return (
    <div className="device-panel adsr-panel">
      <div className="panel-main">
        <AdsrEditor track={track} node={node} info={info} />
        <div className="adsr-knobs">
          <Section label="Envelope">
            {['attackMs', 'decayMs', 'sustain', 'releaseMs'].map((id) => (
              <Knob key={id} track={track} node={node} param={param(id)} />
            ))}
          </Section>
          <Section label="Stages">
            <Knob track={track} node={node} param={param('delayMs')} />
            <Knob track={track} node={node} param={param('holdMs')} />
            <SlotToggle track={track} node={node} param={param('loop')} />
          </Section>
        </div>
      </div>
    </div>
  );
}
