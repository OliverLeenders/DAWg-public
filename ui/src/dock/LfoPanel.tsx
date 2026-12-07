import { LfoShapeEditor } from '../graph/LfoShapeEditor';
import { lfoEnvelope, lfoSynced } from '../graph/lfo';
import { ChoiceSlot, Knob, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The LFO's panel (docs/design/modulation.md, M4): its one-cycle shape with the presets and the zero position,
// then its timing. A tempo-synced LFO picks its cycle as a note length; a free one has a rate in ms. In Envelope mode
// (docs/design/voice-instrument-roadmap.md, B6) it plays the shape once from each note, holding at Sustain, which the
// editor marks. Delay and Fade (B7) bring it in after each note.

export function LfoPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const synced = lfoSynced(node);
  const envelope = lfoEnvelope(node);

  return (
    <div className="device-panel lfo-panel">
      <div className="panel-main">
        <LfoShapeEditor track={track} node={node} sustain={envelope ? (node.params.sustain ?? 100) / 100 : undefined} />
      </div>
      <div className="panel-sections">
        <Section label="Mode">
          <ChoiceSlot track={track} node={node} param={param('mode')} />
          <Knob track={track} node={node} param={param('sustain')} />
        </Section>
        <Section label="Timing">
          <SlotToggle track={track} node={node} param={param('sync')} label="Sync" />
          {synced ? (
            <ChoiceSlot track={track} node={node} param={param('cycle')} />
          ) : (
            <Knob track={track} node={node} param={param('rateMs')} />
          )}
        </Section>
        <Section label="Start">
          <SlotToggle track={track} node={node} param={param('retrigger')} />
          <Knob track={track} node={node} param={param('phase')} />
        </Section>
        <Section label="Fade in">
          <Knob track={track} node={node} param={param('delayMs')} />
          <Knob track={track} node={node} param={param('fadeMs')} />
        </Section>
      </div>
    </div>
  );
}
