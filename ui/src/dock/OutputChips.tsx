import type { GraphNode, Track } from '../bridge/protocol';
import { useDawg } from '../store/store';
import { modulationUi, sourceDrag } from './modulationStore';

/** A source's outputs as chips, each dragged onto a knob on its own: Note Expression's and Voice Info's. */
export function OutputChips({ track, node }: { track: Track; node: GraphNode }) {
  const outputs = useDawg((s) => s.nodeTypes[node.type]?.outputs ?? []);
  return (
    <div className="mod-chips">
      {outputs.map((output, port) => (
        <button
          key={port}
          className="mod-chip"
          draggable
          onDragStart={(event) => sourceDrag.start(event, { trackId: track.id, nodeId: node.id, knob: port, port })}
          onDragEnd={sourceDrag.end}
          onPointerEnter={() => modulationUi.hover({ trackId: track.id, nodeId: node.id, knob: port })}
          onPointerLeave={() => modulationUi.hover(null)}
        >
          {output.name}
        </button>
      ))}
    </div>
  );
}
