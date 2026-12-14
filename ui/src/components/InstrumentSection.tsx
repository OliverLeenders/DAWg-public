import { AppWindow, ExternalLink } from 'lucide-react';
import { NODE_TYPES, type GraphNode, type Track } from '../bridge/protocol';
import { MacroKnobs } from '../dock/ModulationColumn';
import { macrosOf } from '../dock/macros';
import { hasPresetsFor } from '../dock/presets';
import { PresetSelector } from '../dock/PresetSelector';
import { infoOf } from '../graph/nodeInfo';
import { useDawg } from '../store/store';
import { openInstrument } from './instrumentWindow';
import { Button } from '../ui/controls';

// The instrument in the inspector (docs/design/macros-and-modulation-column.md, MC14): its preset and the way to its full
// editor, which opens in a window of its own. Its controls are on its card in the device dock, not repeated here
// (docs/ui-review-2026-12-14.md, 1.1). The macros follow (MC11).

export function InstrumentSection({ track, node }: { track: Track; node: GraphNode }) {
  const types = useDawg((s) => s.nodeTypes);
  const statuses = useDawg((s) => s.nodes);
  const status = statuses[`${track.id}:${node.id}`];
  const info = infoOf(track.id, node, types, statuses);
  const isPluginInstrument = node.type === NODE_TYPES.pluginInstrument;

  return (
    <div className="inspector-instrument">
      <div className="inspector-instrument-row">
        {info && hasPresetsFor(node.type) && <PresetSelector key={`${track.id}:${node.id}`} track={track} node={node} info={info} compact />}
        <Button
          className={`${isPluginInstrument && status?.editorOpen ? 'active' : ''}`}
          title={isPluginInstrument ? "The plugin's own window" : 'Open the full editor in its own window'}
          disabled={isPluginInstrument && status?.status !== 'ready'}
          onClick={() => openInstrument(track, node)}
        >
          {isPluginInstrument ? <ExternalLink size={12} /> : <AppWindow size={12} />} {isPluginInstrument && status?.editorOpen ? 'Close' : 'Edit'}
        </Button>
      </div>
    </div>
  );
}

/** The track's macro knobs in the inspector, when it has a Macros device (MC11). */
export function InspectorMacros({ track }: { track: Track }) {
  const macros = macrosOf(track);
  if (!macros) return null;
  return (
    <>
      <div className="inspector-label">Macros</div>
      <div className="inspector-macros">
        <MacroKnobs track={track} macros={macros} />
      </div>
    </>
  );
}
