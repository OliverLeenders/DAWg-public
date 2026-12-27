import { FolderOpen, RotateCcw, Search } from 'lucide-react';
import { useRef, useState } from 'react';
import * as bridge from '../bridge/bridge';
import { PATHS_MIME } from '../arrangement/importAudio';
import { LfoShapeEditor } from '../graph/LfoShapeEditor';
import { formatParam } from '../graph/params';
import { layout, useLayout } from '../store/layoutStore';
import { dispatch, projectActions, reportError, useDawg } from '../store/store';
import { IconButton } from '../ui/controls';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { basicShapeAt, snapPosition, TABLES, waveShapeOf } from './oscillatorWave';
import { PositionSlider } from './ParamSlider';
import { Section } from './Section';
import { useParam } from './useParam';
import { WaveCycle } from './WaveCycle';
import { WavetableLandscape } from './WavetableLandscape';

// The Oscillator's panel (docs/design/phase12-voice-scope.md), dense the way a synth's oscillator is: a picture of the
// wave it plays on the left, its controls in small knobs and fields beside it.
//
// The oscillator always plays a wavetable, as Serum's and Vital's do: a built-in one (Basic shapes, morphing from sine
// through triangle and saw to square, Pulse width, Harmonics, Sync), the drawn cycle, or a file loaded or dropped from
// the sound explorer, cut into frames of its frame size (A7). Its source is the row above the picture. Noise is a node of
// its own (NoisePanel.tsx).
//
// The picture (OscillatorWave) shows a built-in table as a landscape (WavetableLandscape.tsx): phase along one side,
// Position along the other, the value as height, so the crossfade between frames shapes the surface; each frame is as
// the engine shapes it, Fold and Phase distortion included, and the cycle the Position plays is a line across it; a
// click shows that cycle alone (2D). Dragging across it sets the Position, as the upright slider beside it does
// (ParamSlider.tsx), and on Basic shapes snaps to the four pure shapes. The drawn cycle's picture is its curve in the
// LFO's curve editor.
//
// The controls in sections by what they do: Pitch a knob, where the note's pitch and other modulation land, then the
// Transpose and Fine offsets as fields to type or drag; the unison voices with their detune and spread; FM amount and Feedback (C2), which set how far
// the FM input and the oscillator's own output move its phase, Follow making the Feedback fall with the Level (the FM and Sync inputs themselves are cabled in the
// graph, C2, C3); Fold and Phase distortion (C7); the level and the Quality (2x or 4x oversampling, A8); the start
// phase; the seed of the random phases, the same for a note on every play unless they're new per play
// (docs/design/voice-instrument-roadmap.md, A3). What doesn't apply (Position on the one drawn cycle, the frame size
// without a file, detune and spread with one voice, the phase when it runs free) is dimmed and locked in place, so
// nothing moves when the source changes. The knobs are small and name themselves, showing their value while pointed at.

export function OscillatorPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  const toggle = (id: string, label: string) => <SlotToggle track={track} node={node} param={param(id)} label={label} />;
  const drawn = !node.fileId && Math.round(node.params.table ?? TABLES.basic) === TABLES.drawn;

  return (
    <div className="device-panel osc-panel dense-controls">
      <div className="osc-main">
        <WavetableSource track={track} node={node} info={info} />
        <div className="osc-view">
          {drawn ? (
            <div className="osc-shape">
              <LfoShapeEditor track={track} node={node} polarity={false} />
            </div>
          ) : (
            <OscillatorWave track={track} node={node} info={info} />
          )}
          <PositionSlider track={track} node={node} param={param('position')} className="wide" />
        </div>
      </div>
      <div className="panel-sections osc-sections">
        <Section label="Pitch">
          {knob('pitch')}
          {field('coarse')}
          {field('fine')}
        </Section>
        <Section label="Unison">
          {field('unison', 'Voices')}
          {knob('detune')}
          {knob('spread')}
        </Section>
        <Section label="Output">
          {knob('level')}
          <ChoiceSlot track={track} node={node} param={param('quality')} />
        </Section>
        <Section label="FM · Shape">
          {knob('fmAmount', 'FM')}
          {knob('feedback')}
          <SlotToggle
            track={track}
            node={node}
            param={param('feedbackLevel')}
            label="Follow"
            hint="Feedback follows the Level, as an FM synth’s operator does"
          />
          {knob('fold')}
          {knob('phaseDistortion', 'Distort')}
        </Section>
        <Section label="Phase">
          {knob('phase', 'Start')}
          {knob('randomPhase', 'Random')}
          {toggle('free', 'Free')}
        </Section>
        <Section label="Random">
          {field('seed')}
          {toggle('newPerPlay', 'New')}
        </Section>
      </div>
    </div>
  );
}

/** A built-in table as a landscape with the cycle its Position plays across it (3D), or that cycle alone (2D): a drag
    across sets the Position, and a click switches between the two. */
function OscillatorWave({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const shape = waveShapeOf(node.params);
  const positionParam = param('position');
  const position = useParam(track, node, positionParam);
  const fileTable = !!node.fileId;
  const drag = useRef<{ x: number; value: number; fine: boolean; last: number; moved: boolean } | null>(null);
  const landscape = useLayout((s) => s.oscillatorPanel3d);
  // The value being dragged shows at once, before the engine has it.
  const shown = { ...shape, position: position.value };
  const pure = shown.table === TABLES.basic ? basicShapeAt(shown.position) : undefined;
  const label = fileTable
    ? `File wavetable · ${formatParam(positionParam, shown.position)}`
    : (pure?.name ?? `${positionParam.name} ${formatParam(positionParam, shown.position)}`);
  const end = (released: boolean) => {
    const d = drag.current;
    if (!d) return;
    drag.current = null;
    position.end();
    // A press let go where it was is a click.
    if (released && !d.moved) layout.toggleOscillator3d('oscillatorPanel3d');
  };

  return (
    <div
      className="osc-wave draggable"
      title={`Drag across to change the Position (Shift: fine); click for ${landscape ? 'the cycle it plays (2D)' : 'its table as a landscape (3D)'}`}
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture(e.pointerId);
        drag.current = { x: e.clientX, value: position.value, fine: e.shiftKey, last: position.value, moved: false };
        position.begin();
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d) return;
        if (!d.moved && Math.abs(e.clientX - d.x) < 3) return;
        d.moved = true;
        if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, value: d.last, fine: e.shiftKey });
        const span = e.currentTarget.getBoundingClientRect().width * (d.fine ? 10 : 1);
        const { min, max } = positionParam;
        const next = Math.min(max, Math.max(min, d.value + ((e.clientX - d.x) / Math.max(1, span)) * (max - min)));
        d.last = next;
        position.drag(fileTable ? next : snapPosition(shown.table, next));
      }}
      onPointerUp={() => end(true)}
      onPointerCancel={() => end(false)}
      onLostPointerCapture={() => end(false)}
    >
      {!fileTable && (landscape ? <WavetableLandscape shape={shown} /> : <WaveCycle node={node} position={shown.position} className="osc-wave-cycle" />)}
      <span className={`osc-wave-label ${fileTable ? '' : 'left'}`}>{label}</span>
    </div>
  );
}

/** The wavetable's source: a built-in table or the drawn cycle, or a file with its frame size, which a dropped sound
    replaces. */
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
          title="Back to the built-in tables and the drawn cycle"
          onClick={() => dispatch({ command: 'setNodeFile', args: { ...target, fileId: 0 } })}
        >
          <RotateCcw size={12} />
        </IconButton>
      )}
      <ChoiceSlot track={track} node={node} param={param('frameSize')} label="Frame" />
    </div>
  );
}
