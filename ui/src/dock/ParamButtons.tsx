import type { ReactNode } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { allHaveGlyphs, glyphFor } from '../components/Glyphs';
import { MidiLearnable } from '../components/MidiLearn';
import { Segmented } from '../ui/controls';
import { useParam } from './useParam';

// A panel's switches and choices for the row over its picture, which a MIDI controller can be learned to like a knob.

interface Props {
  track: Track;
  node: GraphNode;
  param: ParamDescriptor;
}

/** An on/off parameter as a lit button: a word or a picture, and what it does in its tooltip. */
export function ParamToggle({ track, node, param, label, hint, children }: Props & { label: string; hint: string; children?: ReactNode }) {
  const edit = useParam(track, node, param);
  const on = edit.value >= 0.5;
  return (
    <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
      <div className="segmented toggles">
        <button className={on ? 'active' : ''} aria-pressed={on} aria-label={label} title={`${label}: ${hint}`} onClick={() => edit.set(on ? 0 : 1)}>
          {children ?? label}
        </button>
      </div>
    </MidiLearnable>
  );
}

/** A choice: pictures side by side where every option has one, and a menu of words otherwise. */
export function ParamChoice({ track, node, param, label }: Props & { label: string }) {
  const edit = useParam(track, node, param);
  const pictures = allHaveGlyphs(param.choices);
  return (
    <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
      <Segmented
        label={label}
        value={Math.round(edit.value)}
        onChange={(i) => edit.set(i)}
        options={param.choices.map((name, i) => ({ value: i, label: pictures ? glyphFor(name) : name, title: name }))}
      />
    </MidiLearnable>
  );
}

export const OVERSAMPLING = 'Oversampling: less aliasing and brighter highs, more latency and CPU';
