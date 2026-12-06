import { ChoiceSlot, Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The Controller source's panel (docs/design/voice-instrument-roadmap.md, A4): which controller it follows (the CC
// number is dimmed for pitch bend and channel pressure), and how much it smooths the steps of a 7-bit CC.

export function ControllerPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  return (
    <div className="device-panel controller-panel">
      <div className="panel-sections">
        <Section label="Follows">
          <ChoiceSlot track={track} node={node} param={param('kind')} />
          <div className="osc-fields">
            <ParamField track={track} node={node} param={param('cc')} />
          </div>
        </Section>
        <Section label="Output">
          <Knob track={track} node={node} param={param('smoothMs')} label="Smooth" />
        </Section>
      </div>
    </div>
  );
}
