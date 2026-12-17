import { useRef } from 'react';
import { NODE_TYPES, type GraphNode, type ParamDescriptor, type Track } from '../bridge/protocol';
import { DragNumber } from '../components/DragNumber';
import { useParam } from '../dock/useParam';
import { VoiceLights } from '../dock/VoiceLights';
import { useDawg } from '../store/store';
import { exposedControls } from './nodeInfo';
import { ExposedControl } from './GraphNodeView';

// How many voices the Voice Instrument plays, in the voice graph's header: the place you are
// while you shape its sound, where its own card in the dock isn't shown (the owner, 2026-12-09). The count reads
// "sounding / most", and the most is dragged or typed as on the card. The mode and the rest stay on the card, so
// the header keeps room for the breadcrumb.

/** The Voice Instrument the graph shown belongs to: the nearest one up the path, the shown graph's owner included. */
export function voiceInstrumentOf(path: GraphNode[]): GraphNode | undefined {
  return [...path].reverse().find((node) => node.type === NODE_TYPES.voiceInstrument);
}

export function VoiceHeader({ track, node, params }: { track: Track; node: GraphNode; params: ParamDescriptor[] }) {
  const voices = params.find((p) => p.id === 'voices');
  if (!voices) return null;
  return (
    <div className="graph-voice-header" role="group" aria-label="Voice Instrument voices">
      <VoiceCount track={track} node={node} param={voices} />
      <VoiceLights track={track} node={node} />
    </div>
  );
}

function VoiceCount({ track, node, param }: { track: Track; node: GraphNode; param: ParamDescriptor }) {
  const edit = useParam(track, node, param);
  const dragging = useRef(false);
  const sounding = useDawg((s) => s.telemetry.voices?.[`${track.id}:${node.id}`] ?? 0);
  return (
    <label className="graph-voice-count" title="Voices: sounding now / the most it plays at once">
      <span className="graph-voice-label">Voices</span>
      <span className="graph-voice-sounding">{sounding}</span>
      <span aria-hidden>/</span>
      <DragNumber
        className="number-box"
        value={Math.round(edit.value)}
        min={param.min}
        max={param.max}
        integer
        title="The most voices it plays at once: drag (Shift for fine) or click to type"
        onGestureStart={() => {
          dragging.current = true;
          edit.begin();
        }}
        onGestureEnd={() => {
          dragging.current = false;
          edit.end();
        }}
        onChange={(v) => (dragging.current ? edit.drag(v) : edit.set(v))}
      />
    </label>
  );
}

/** The controls pinned on the component whose inside is shown, in the graph header beside the breadcrumb: the ones its
    node shows from outside, so they stay at hand while you work inside it (docs/ui-review-2026-12-14.md, 2.2). */
export function ComponentHeader({ track, node }: { track: Track; node: GraphNode }) {
  const types = useDawg((s) => s.nodeTypes);
  const statuses = useDawg((s) => s.nodes);
  if (!node.component) return null;
  const controls = exposedControls(track, node.component, types, statuses);
  if (controls.length === 0) return null;
  return (
    <div className="graph-component-header" role="group" aria-label="Component controls">
      {controls.map((control) => (
        <ExposedControl
          key={`${control.exposed.nodeId}:${control.exposed.param}`}
          trackId={track.id}
          node={control.node}
          param={control.param}
          name={control.exposed.name}
        />
      ))}
    </div>
  );
}
