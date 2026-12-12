import { FolderOpen, RotateCcw, Search } from 'lucide-react';
import { useRef, useState } from 'react';
import * as bridge from '../bridge/bridge';
import { PATHS_MIME } from '../arrangement/importAudio';
import { LfoShapeEditor } from '../graph/LfoShapeEditor';
import { formatParam } from '../graph/params';
import { dispatch, projectActions, reportError, useDawg } from '../store/store';
import { IconButton } from '../ui/controls';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import type { PanelProps } from './panels';
import { BUILTIN_FRAMES, frameAt, waveCycle, waveShapeOf, WAVEFORMS } from './oscillatorWave';
import { Section } from './Section';
import { useParam } from './useParam';

// The Oscillator's panel (docs/design/phase12-voice-scope.md), dense the way a synth's oscillator is: a picture of the
// wave it plays on the left, its controls in small knobs and fields beside it.
//
// The picture (OscillatorWave) draws one cycle as the engine shapes it, Fold and Phase distortion included, under the
// waveform's pictures; a wavetable's frames are stacked behind the one its Position plays. Dragging across it sets the
// pulse wave's width or the wavetable's Position, the same parameters as their knobs. The Custom waveform's picture is
// its cycle in the LFO's curve editor; the Wavetable's source (a built-in, or a file loaded or dropped from the sound
// explorer, cut into frames of its frame size, A7) is a row under it.
//
// The controls in sections by what they do: Pitch a knob, since it's what gets modulated, its coarse and fine offsets
// fields to type or drag; the unison voices with their detune and spread; FM amount and Feedback (C2), which set how far
// the FM input and the oscillator's own output move its phase (the FM and Sync inputs themselves are cabled in the
// graph, C2, C3); Fold and Phase distortion (C7); the level and the Quality (2x or 4x oversampling, A8); the start
// phase; the seed of the random phases and the noise, the same for a note on every play unless they're new per play
// (docs/design/voice-instrument-roadmap.md, A3). What doesn't apply (pulse width off the pulse wave, Position off the
// wavetable, detune and spread with one voice, the phase when it runs free) is dimmed and locked in place, so nothing
// moves when the mode changes. The knobs are small and name themselves, showing their value while pointed at; the
// width and Position knobs sit beside the picture they change.

export function OscillatorPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  const toggle = (id: string, label: string) => <SlotToggle track={track} node={node} param={param(id)} label={label} />;
  const waveform = Math.round(node.params.waveform ?? WAVEFORMS.saw);

  return (
    <div className={`device-panel osc-panel dense-controls ${waveform === WAVEFORMS.wavetable ? 'with-table' : ''}`}>
      <div className="osc-main">
        <ChoiceSlot track={track} node={node} param={param('waveform')} />
        <div className="osc-view">
          {waveform === WAVEFORMS.custom ? (
            <div className="osc-shape">
              <LfoShapeEditor track={track} node={node} polarity={false} />
            </div>
          ) : (
            <OscillatorWave track={track} node={node} info={info} />
          )}
          <div className="osc-wave-knobs">
            {knob('pulseWidth', 'Width')}
            {knob('position')}
          </div>
        </div>
        {waveform === WAVEFORMS.wavetable && <WavetableSource track={track} node={node} info={info} />}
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

// The picture's cycle is this many points across, and a wavetable shows this many of its frames.
const POINTS = 160;
const STACKED_FRAMES = 10;

// A wavetable's frames in perspective, the first in front and the last at the back: a frame at depth z (0..1) is the
// front frame shrunk towards the vanishing point by 1 / (1 + DEPTH z), so later frames recede up and to the right.
// The front frame's cycle spans FRONT_LEFT..FRONT_RIGHT across, around FRONT_ZERO with FRONT_HEIGHT either side.
const DEPTH = 0.3;
const VANISH = { x: 176, y: -90 };
const FRONT_LEFT = 4;
const FRONT_RIGHT = 72;
const FRONT_ZERO = 66;
const FRONT_HEIGHT = 27;

/** Where phase t (0..1) at value v (-1..1) of the frame at depth z lands in the picture (0..100 both ways). */
function project(t: number, v: number, z: number) {
  const scale = 1 / (1 + DEPTH * z);
  const x = FRONT_LEFT + t * (FRONT_RIGHT - FRONT_LEFT);
  const y = FRONT_ZERO - v * FRONT_HEIGHT;
  return { x: VANISH.x + (x - VANISH.x) * scale, y: VANISH.y + (y - VANISH.y) * scale };
}

const pathOf = (points: Array<{ x: number; y: number }>) =>
  points.map((p, i) => `${i ? 'L' : 'M'}${p.x.toFixed(2)} ${p.y.toFixed(2)}`).join('');

/** One cycle of the oscillator's wave, or a wavetable's frames, which a drag across sets the width or Position of. */
function OscillatorWave({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const shape = waveShapeOf(node.params);
  const width = useParam(track, node, param('pulseWidth'));
  const position = useParam(track, node, param('position'));
  const fileTable = shape.waveform === WAVEFORMS.wavetable && !!node.fileId;
  const target = shape.waveform === WAVEFORMS.pulse ? { edit: width, param: param('pulseWidth') }
    : shape.waveform === WAVEFORMS.wavetable ? { edit: position, param: param('position') }
    : undefined;
  const drag = useRef<{ x: number; value: number; fine: boolean; last: number } | null>(null);
  // The values being dragged show at once, before the engine has them.
  const shown = { ...shape, pulseWidth: width.value, position: position.value };
  const wavetable = shown.waveform === WAVEFORMS.wavetable;
  // A plain cycle fills the picture; a wavetable's frame stands at its depth in the stack.
  const toPath = (values: number[], z?: number) =>
    pathOf(
      values.map((v, i) => {
        const t = i / (values.length - 1);
        return z === undefined ? { x: 4 + t * 92, y: 50 - v * 42 } : project(t, v, z);
      }),
    );
  const cycle = (frame?: number) => {
    const values = waveCycle(shown, POINTS, frame);
    // A cycle closes on its first value, as it plays on.
    return [...values, values[0]];
  };
  const playing = frameAt(shown.position);
  // The frame played sits in the stack where its Position puts it.
  const depth = playing / (BUILTIN_FRAMES - 1);
  const rail = (t: number) => pathOf([project(t, 0, 0), project(t, 0, 1)]);
  const label = fileTable
    ? 'File wavetable'
    : target
      ? `${target.param.name} ${formatParam(target.param, target.edit.value)}`
      : (param('waveform').choices[shown.waveform] ?? '');

  return (
    <div
      className={`osc-wave ${target ? 'draggable' : ''}`}
      title={target ? `Drag across to change the ${target.param.name.toLowerCase()} (Shift: fine), double-click to reset` : undefined}
      onPointerDown={(e) => {
        if (!target) return;
        e.currentTarget.setPointerCapture(e.pointerId);
        drag.current = { x: e.clientX, value: target.edit.value, fine: e.shiftKey, last: target.edit.value };
        target.edit.begin();
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d || !target) return;
        if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, value: d.last, fine: e.shiftKey });
        const span = e.currentTarget.getBoundingClientRect().width * (d.fine ? 10 : 1);
        const { min, max } = target.param;
        const next = Math.min(max, Math.max(min, d.value + ((e.clientX - d.x) / Math.max(1, span)) * (max - min)));
        d.last = next;
        target.edit.drag(next);
      }}
      onPointerUp={() => {
        if (!drag.current) return;
        drag.current = null;
        target?.edit.end();
      }}
      onPointerCancel={() => {
        if (!drag.current) return;
        drag.current = null;
        target?.edit.end();
      }}
      onDoubleClick={() => target?.edit.set(target.param.default)}
    >
      <svg viewBox="0 0 100 100" preserveAspectRatio="none">
        {!fileTable && !wavetable && <line x1={0} x2={100} y1={50} y2={50} className="osc-wave-zero" />}
        {wavetable && !fileTable && (
          <>
            {/* The floor the frames stand on: the zero line of the first and last frames, and the rails between. */}
            <path d={`${toPath([0, 0], 0)}${toPath([0, 0], 1)}${rail(0)}${rail(1)}`} className="osc-wave-zero" />
            {Array.from({ length: STACKED_FRAMES + 1 }, (_, i) => (STACKED_FRAMES - i) / STACKED_FRAMES).map((z) => (
              <path
                key={z}
                d={toPath(cycle(Math.round(z * (BUILTIN_FRAMES - 1))), z)}
                className="osc-wave-frame"
                style={{ strokeOpacity: 0.32 - 0.22 * z }}
              />
            ))}
          </>
        )}
        {!fileTable && <path d={toPath(cycle(wavetable ? playing : undefined), wavetable ? depth : undefined)} className="osc-wave-line" />}
      </svg>
      <span className={`osc-wave-label ${wavetable && !fileTable ? 'left' : ''}`}>{label}</span>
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
      <ChoiceSlot track={track} node={node} param={param('frameSize')} label="Frame" />
    </div>
  );
}
