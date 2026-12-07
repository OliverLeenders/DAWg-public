import { Knob } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// Ring Mod's panel (docs/design/voice-instrument-roadmap.md, C4): how much of A times B replaces A. Its inputs are
// cabled in the graph; on a track, B can be another track's key send.

export function RingModPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  return (
    <div className="device-panel ring-mod-panel">
      <div className="panel-sections">
        <Section label="Ring">
          <Knob track={track} node={node} param={param('mix')} />
        </Section>
      </div>
    </div>
  );
}
