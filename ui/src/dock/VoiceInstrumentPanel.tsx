import { Layers } from 'lucide-react';
import { ui, useUi } from '../store/uiStore';
import { Button } from '../ui/controls';
import { ChoiceSlot, Knob, ParamField, ParamSlot } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { VoiceLights } from './VoiceLights';

// The Voice Instrument's panel (docs/design/voice-instrument-roadmap.md, A6): how many voices it plays and how notes
// take them, the glide between notes, and the unison voices each note starts. Its sound is in its voice graph, which
// Open shows (left out inside that graph, where the card comes first in the strip). What doesn't apply (the steal policy in Mono and Legato, detune and spread with one voice, the glide mode
// without a glide) is dimmed in place. A light per voice shows which play (docs/ui-review-2026-12-14.md, 1.3).

export function VoiceInstrumentPanel({ track, node, info }: PanelProps) {
  const inside = useUi((s) => s.centre === 'graph' && s.graphScope?.nodeId === node.id);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  const choice = (id: string, label?: string) => <ChoiceSlot track={track} node={node} param={param(id)} label={label} />;

  return (
    <div className="device-panel voice-panel dense-controls">
      <div className="panel-sections">
        <Section label="Voices">
          <div className="osc-fields">{field('voices', 'Voices')}</div>
          <VoiceLights track={track} node={node} />
          {choice('mode')}
          {choice('steal')}
          <ParamSlot track={track} node={node} param={param('oneShot')} />
        </Section>
        <Section label="Glide">
          {knob('glideMs', 'Time')}
          {choice('glideMode', 'Glides')}
        </Section>
        <Section label="Unison">
          <div className="osc-fields">{field('unison', 'Count')}</div>
          {knob('unisonDetune')}
          {knob('unisonSpread')}
        </Section>
        {!inside && (
          <Section label="Sound">
            <Button title="Plays its voice graph once per note: open it" onClick={() => ui.enterGraph(track.id, node.id)}>
              <Layers size={12} /> Open
            </Button>
          </Section>
        )}
      </div>
    </div>
  );
}
