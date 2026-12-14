import type { GraphNode, Track } from '../bridge/protocol';
import { BandSplitView } from '../graph/BandSplitView';
import { BAND_NAMES, bandCount, isLeftRight } from '../graph/splits';
import { ownerOf } from '../graph/voice';
import { MidiLearnable } from '../components/MidiLearn';
import { dispatch } from '../store/store';
import { Segmented } from '../ui/controls';
import { ChoiceSlot, Knob } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { useParam } from './useParam';

// The split nodes' panels (docs/design/split-nodes.md, section 6). Their band count and stereo mode change the node's
// ports, so they are commands of their own rather than parameters; they used to be set only in the inspector, which no
// longer shows a device's settings.

/** The graph scope a nested node's commands need: the component or voice graph that holds it. */
function scopeOf(track: Track, node: GraphNode): { voiceNodeId?: number } {
  const owner = ownerOf(track, node.id);
  return owner ? { voiceNodeId: owner.id } : {};
}

/** Solo as a menu of the bands' names for the current count (Low, Mid, High), not the parameter's generic "Band 2". */
function SoloSlot({ track, node, info, count }: PanelProps & { count: number }) {
  const param = info.params.find((p) => p.id === 'solo')!;
  const edit = useParam(track, node, param);
  const names = ['Off', ...(BAND_NAMES[count] ?? [])];
  const solo = Math.round(edit.value);

  return (
    <div className="knob" title="Only one band plays, to hear it while setting the crossovers">
      <select className="choice-slot" value={solo} aria-label="Solo" onChange={(e) => edit.set(Number(e.target.value))}>
        {names.map((name, i) => (
          <option key={name} value={i}>
            {name}
          </option>
        ))}
      </select>
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }}>
        <span className="knob-label">Solo</span>
      </MidiLearnable>
    </div>
  );
}

export function BandSplitPanel({ track, node, info }: PanelProps) {
  const count = bandCount(node);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const crossovers = Array.from({ length: count - 1 }, (_, i) => param(`crossover${i + 1}`)).filter(Boolean);

  return (
    <div className="device-panel band-split-panel">
      <BandSplitView trackId={track.id} node={node} info={info} />
      <div className="panel-sections">
        <Section label="Bands">
          <div className="knob">
            <Segmented
              label="Bands"
              value={count}
              onChange={(bands) => dispatch({ command: 'setBandCount', args: { trackId: track.id, ...scopeOf(track, node), nodeId: node.id, bands } })}
              options={[2, 3, 4].map((bands) => ({ value: bands, label: bands }))}
            />
            <span className="knob-label">Count</span>
          </div>
          {crossovers.map((p) => (
            <Knob key={p.id} track={track} node={node} param={p} />
          ))}
        </Section>
        <Section label="Listen">
          <SoloSlot track={track} node={node} info={info} count={count} />
          <ChoiceSlot track={track} node={node} param={param('phase')} />
        </Section>
      </div>
    </div>
  );
}

export function StereoSplitPanel({ track, node }: PanelProps) {
  return (
    <div className="device-panel stereo-split-panel">
      <div className="panel-sections">
        <Section label="Channels">
          <div className="knob">
            <Segmented
              label="Mode"
              value={isLeftRight(node) ? 'leftRight' : 'midSide'}
              onChange={(mode) => dispatch({ command: 'setStereoMode', args: { trackId: track.id, ...scopeOf(track, node), nodeId: node.id, mode } })}
              options={[
                { value: 'midSide' as const, label: 'Mid/side' },
                { value: 'leftRight' as const, label: 'Left/right' },
              ]}
            />
            <span className="knob-label">Mode</span>
          </div>
        </Section>
      </div>
    </div>
  );
}
