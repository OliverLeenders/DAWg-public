import { FolderOpen, RotateCcw, Search } from 'lucide-react';
import { useState } from 'react';
import * as bridge from '../bridge/bridge';
import { PATHS_MIME } from '../arrangement/importAudio';
import { LfoShapeEditor } from '../graph/LfoShapeEditor';
import { dispatch, projectActions, reportError, useDawg } from '../store/store';
import { IconButton } from '../ui/controls';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The Oscillator's panel (docs/design/phase12-voice-scope.md): its controls in sections by what they do, as the other
// devices have them. The waveform as pictures; Pitch a knob, since it's what gets modulated, and its coarse and fine
// offsets fields to type or drag; the level and the Quality (2x or 4x oversampling, A8); the unison voices with their
// detune and spread; the start phase. What doesn't apply (pulse width off the pulse wave, Position off the wavetable,
// detune and spread with one voice, the phase when it runs free) is dimmed in place, so nothing moves when the mode
// changes. The random phases and the noise come from the seed, the same for a note on every play unless they're new per
// play (docs/design/voice-instrument-roadmap.md, A3). FM amount and Feedback (C2) set how far the FM input and the
// oscillator's own output move its phase; the FM and Sync inputs themselves are cabled in the graph (C2, C3). Fold
// and Phase distortion (C7) shape the wave: a sine wavefolder, and a bent phase that leans a sine towards a saw.
//
// Under the sections, the Custom waveform's cycle in the LFO's curve editor, or the Wavetable's table: a built-in, or a
// file loaded or dropped from the sound explorer, cut into frames of its frame size (A7).

const CUSTOM = 5;
const WAVETABLE = 6;

export function OscillatorPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  const waveform = Math.round(node.params.waveform ?? 2);

  return (
    <div className="device-panel osc-panel">
      <div className="panel-sections osc-sections">
        <Section label="Wave">
          <ChoiceSlot track={track} node={node} param={param('waveform')} />
          {knob('pulseWidth', 'Width')}
          {knob('position')}
        </Section>
        <Section label="Pitch">
          {knob('pitch')}
          <div className="osc-fields">
            {field('coarse')}
            {field('fine')}
          </div>
        </Section>
        <Section label="Output">
          {knob('level')}
          <ChoiceSlot track={track} node={node} param={param('quality')} />
        </Section>
        <Section label="FM">
          {knob('fmAmount', 'Amount')}
          {knob('feedback')}
        </Section>
        <Section label="Shape">
          {knob('fold')}
          {knob('phaseDistortion', 'Phase dist.')}
        </Section>
        <Section label="Unison">
          <div className="osc-fields">{field('unison', 'Voices')}</div>
          {knob('detune')}
          {knob('spread')}
        </Section>
        <Section label="Phase">
          {knob('phase', 'Start')}
          {knob('randomPhase', 'Random')}
          <SlotToggle track={track} node={node} param={param('free')} label="Free" />
        </Section>
        <Section label="Random">
          <div className="osc-fields">{field('seed')}</div>
          <SlotToggle track={track} node={node} param={param('newPerPlay')} label="New per play" />
        </Section>
      </div>
      {waveform === CUSTOM && (
        <div className="osc-shape">
          <LfoShapeEditor track={track} node={node} polarity={false} />
        </div>
      )}
      {waveform === WAVETABLE && <WavetableSource track={track} node={node} info={info} />}
    </div>
  );
}

/** The wavetable's source: a built-in table, or a file with its frame size, which a dropped sound replaces. */
function WavetableSource({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const files = useDawg((s) => s.project?.audioFiles);
  const [dropping, setDropping] = useState(false);
  const target = { trackId: track.id, nodeId: node.id };
  const fileId = node.fileId ?? 0;
  const file = fileId ? files?.[String(fileId)] : undefined;

  const drop = {
    onDragOver: (e: React.DragEvent) => {
      if (!e.dataTransfer.types.includes(PATHS_MIME)) return;
      e.preventDefault();
      e.stopPropagation();
      setDropping(true);
    },
    onDragLeave: () => setDropping(false),
    onDrop: (e: React.DragEvent) => {
      setDropping(false);
      const paths = e.dataTransfer.getData(PATHS_MIME);
      if (!paths) return;
      e.preventDefault();
      e.stopPropagation();
      bridge.call('oscillator.importTable', { ...target, paths: JSON.parse(paths) as string[] }).catch(reportError);
    },
  };

  return (
    <div className={`osc-table ${dropping ? 'dropping' : ''}`} {...drop} title="Drop a sound here to use it as the wavetable">
      {fileId === 0 ? (
        <ChoiceSlot track={track} node={node} param={param('table')} />
      ) : (
        <span className={`osc-table-name ${file === undefined ? 'missing' : ''}`} title={file?.path}>
          {file?.name ?? 'Missing file'}
        </span>
      )}
      {fileId !== 0 && file === undefined && (
        <IconButton title="Locate the missing file" onClick={() => projectActions.locateAudio(fileId)}>
          <Search size={12} />
        </IconButton>
      )}
      <IconButton title="Load a wavetable" onClick={() => bridge.call('oscillator.importTableDialog', target).catch(reportError)}>
        <FolderOpen size={12} />
      </IconButton>
      {fileId !== 0 && (
        <IconButton
          title="Back to the built-in tables"
          onClick={() => dispatch({ command: 'setNodeFile', args: { ...target, fileId: 0 } })}
        >
          <RotateCcw size={12} />
        </IconButton>
      )}
      <ChoiceSlot track={track} node={node} param={param('frameSize')} />
    </div>
  );
}
