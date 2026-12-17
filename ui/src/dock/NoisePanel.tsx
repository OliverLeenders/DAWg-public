import { NoiseSpectrum } from '../graph/NodeDisplay';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// Noise's panel (docs/design/voice-instrument-roadmap.md, C1): a picture of its spectrum, so the colour reads at a
// glance; its colour, level and whether each side plays its own noise; and the seed that makes a note's noise the same
// on every play unless it's new per play (A3).

export function NoisePanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  return (
    <div className="device-panel noise-panel dense-controls">
      <div className="panel-sections">
        <Section label="Spectrum">
          <NoiseSpectrum node={node} info={info} />
        </Section>
        <Section label="Noise">
          <ChoiceSlot track={track} node={node} param={param('colour')} />
          <Knob track={track} node={node} param={param('level')} />
          <SlotToggle track={track} node={node} param={param('stereo')} label="Stereo" />
        </Section>
        <Section label="Random">
          <ParamField track={track} node={node} param={param('seed')} />
          <SlotToggle track={track} node={node} param={param('newPerPlay')} label="New" />
        </Section>
      </div>
    </div>
  );
}
