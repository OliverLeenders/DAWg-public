import { Link2 } from 'lucide-react';
import { useMemo, useRef } from 'react';
import { LfoShapeEditor } from '../graph/LfoShapeEditor';
import { formatParam } from '../graph/params';
import { graphOf, ownerOf } from '../graph/voice';
import { layout, useLayout } from '../store/layoutStore';
import { Toggle } from '../ui/controls';
import { PictureSelect } from '../ui/PictureSelect';
import { useEngineTable } from './engineTables';
import { Fader, FADER } from './Fader';
import { Grip, GripValue, useGrip, type GripState, type Travel } from './Grip';
import { ChoiceSlot, ParamField } from './Knob';
import { NodeFileSource } from './NodeFileSource';
import type { PanelProps } from './panels';
import { namedShapeAt, peakText, PHASE_SHAPES, shapedCycle, snapPosition, TABLES, valueAt, waveShapeOf } from './oscillatorWave';
import { phaseModeOf, pitchFromShare, pitchToShare } from './oscillatorView';
import { PositionSlider } from './ParamSlider';
import { PhaseStrip, STRIP_RANGE, STRIP_START } from './PhaseStrip';
import { ShapeTile } from './ShapeTile';
import { FAN_DETUNE, FAN_SPREAD, UnisonFan, VoiceCount } from './UnisonFan';
import { useParam } from './useParam';
import { cycleOf, cyclePath, lineShare, WaveCycle } from './WaveCycle';
import { WavetableLandscape } from './WavetableLandscape';

// The Oscillator's panel (docs/design/phase12-voice-scope.md, V14): a picture of the wave it plays on the left, and beside it
// controls that are pictures of what they do, to be dragged, instead of knobs to be read (Grip.tsx).
//
// The oscillator always plays a wavetable, as Serum's and Vital's do: a built-in one (Basic shapes, morphing from sine
// through triangle and saw to square, Pulse width, Harmonics, Sync), the drawn cycle, or a file loaded or dropped from
// the sound explorer, cut into frames of its frame size (A7). Its source is the row above the picture. Noise is a node of
// its own (NoisePanel.tsx).
//
// The picture (OscillatorWave) shows a built-in table as a landscape (WavetableLandscape.tsx): phase along one side,
// Position along the other, the value as height, so the crossfade between frames shapes the surface; each frame is as
// the engine shapes it, Feedback, Phase distortion and Fold together, and the cycle the Position plays is a line across it; a
// click shows that cycle alone (2D). Dragging across it sets the Position, as the upright slider beside it does
// (ParamSlider.tsx), and on Basic shapes and Analog waves snaps to the shapes that have names. The drawn cycle's picture is its curve in the
// LFO's curve editor.
//
// Under it is where in the cycle a note starts (PhaseStrip.tsx), on a flat copy of the wave, as a landscape's phase runs aslant and
// a file has no picture: Fixed, Random or Free, which the engine's Free phase and Random phase make together.
//
// Beside it a tile each for Feedback, Phase distortion and Fold (ShapeTile.tsx) with the wave as that alone shapes it. Feedback's modulator
// is the oscillator itself (C2), so its wave can be worked out; the FM input's can't, so FM is a fader, which waits for a cable. Then
// the unison voices as a fan (UnisonFan.tsx), and the pitch: a bar that notes and other modulation move, with the Transpose and
// Fine offsets as numbers; the Quality (2x or 4x oversampling, A8); and the Level as a fader after all of it. What doesn't apply
// (Position on the one drawn cycle, the frame size without a file, detune and spread with one voice, the start when it runs
// free) is dimmed and locked in place, so nothing moves when the source changes.

const PERCENT: Travel = { ...FADER, snap: Math.round };
const LEVEL: Travel = { ...FADER, snap: (value) => Math.round(value * 10) / 10 };
/** The points of the small pictures. */
const POINTS = 96;
const sine = (t: number) => Math.sin(2 * Math.PI * t);

export function OscillatorPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const pitchParam = param('pitch');
  const pitchTravel: Travel = {
    axis: 'x',
    pixels: (held) => held.getBoundingClientRect().width,
    toShare: (value) => pitchToShare(value, pitchParam.max),
    fromShare: (share) => pitchFromShare(share, pitchParam.max),
    // Whole semitones, but with Shift.
    snap: (value, fine) => (fine ? Math.round(value * 100) / 100 : Math.round(value)),
  };
  const grips = {
    fm: useGrip(track, node, param('fmAmount'), PERCENT),
    feedback: useGrip(track, node, param('feedback'), PERCENT),
    distortion: useGrip(track, node, param('phaseDistortion'), PERCENT),
    fold: useGrip(track, node, param('fold'), PERCENT),
    detune: useGrip(track, node, param('detune'), FAN_DETUNE),
    spread: useGrip(track, node, param('spread'), FAN_SPREAD),
    start: useGrip(track, node, param('phase'), STRIP_START),
    range: useGrip(track, node, param('randomPhase'), STRIP_RANGE),
    pitch: useGrip(track, node, pitchParam, pitchTravel),
    level: useGrip(track, node, param('level'), LEVEL),
  };
  const follows = useParam(track, node, param('feedbackLevel'));
  const shape = useParam(track, node, param('phaseShape'));

  // What the pictures show, a value being dragged at once.
  const shown = {
    ...node,
    params: {
      ...node.params,
      feedback: grips.feedback.value,
      phaseDistortion: grips.distortion.value,
      fold: grips.fold.value,
      level: grips.level.value,
      feedbackLevel: follows.value,
      phaseShape: shape.value,
    },
  };
  const wave = waveShapeOf(shown.params);
  useEngineTable(node.fileId ? TABLES.basic : wave.table);
  // One way of shaping alone; on a sine for a file, whose frames aren't here.
  const only = (own: { feedback?: number; phaseDistortion?: number; fold?: number }) => {
    const alone = { feedback: 0, phaseDistortion: 0, fold: 0, phaseShape: 'phaseDistortion' in own ? wave.phaseShape : PHASE_SHAPES.saw, ...own };
    return cycleOf(shown, wave.position, POINTS, alone) ?? shapedCycle(sine, alone, POINTS);
  };

  const graph = graphOf(track, ownerOf(track, node.id)?.id);
  const fmCabled = Object.values(graph?.connections ?? {}).some((c) => c.toNode === node.id && info.inputs[c.toPort]?.name === 'FM');
  const voices = Math.round(node.params.unison ?? 1);
  const mode = phaseModeOf(node.params.free ?? 0, grips.range.value, grips.range.swing != null);
  const start = mode === 'free' ? undefined : (grips.start.value / 360) % 1;
  const drawn = !node.fileId && wave.table === TABLES.drawn;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;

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
            <OscillatorWave track={track} node={shown} info={info} start={start} fm={fmCabled && (grips.fm.value > 0 || grips.fm.swing != null)} />
          )}
          <PositionSlider track={track} node={node} param={param('position')} className="wide" />
        </div>
        <PhaseStrip
          track={track}
          node={node}
          param={param}
          start={grips.start}
          range={grips.range}
          mode={mode}
          voices={voices}
          cycle={cycleOf(shown, wave.position, POINTS)}
        />
      </div>
      <div className="osc-side">
        <div className="osc-tiles">
          <Fader grip={grips.fm} name="FM" idle={fmCabled ? undefined : 'FM: for a cable into the FM input, in the graph'} />
          <ShapeTile
            grip={grips.feedback}
            name="Feedback"
            cycle={only({ feedback: wave.feedback })}
            foot={
              <Toggle
                on={follows.value >= 0.5}
                title={`Feedback follows the Level, as an FM synth’s operator does: ${follows.value >= 0.5 ? 'on' : 'off'} (click to switch)`}
                onChange={(on) => follows.set(on ? 1 : 0)}
              >
                <Link2 size={11} /> <span className="toggle-words">Level</span>
              </Toggle>
            }
          />
          <ShapeTile
            grip={grips.distortion}
            name="Distort"
            cycle={only({ phaseDistortion: wave.phaseDistortion })}
            foot={
              <PictureSelect
                label="Distort to"
                choices={param('phaseShape').choices}
                picture={(choice) => <ShapeGlyph shape={param('phaseShape').choices.indexOf(choice)} />}
                value={wave.phaseShape}
                onChange={(value) => shape.set(value)}
              />
            }
          />
          <ShapeTile grip={grips.fold} name="Fold" cycle={only({ fold: wave.fold })} />
        </div>
        <div className="osc-lower">
          <div className="osc-unison">
            <UnisonFan detune={grips.detune} spread={grips.spread} voices={voices} />
            <VoiceCount track={track} node={node} param={param('unison')} />
          </div>
          <div className="osc-pitch">
            <PitchBar grip={grips.pitch} />
            <div className="osc-fields">
              {field('coarse')}
              {field('fine')}
              <ChoiceSlot track={track} node={node} param={param('quality')} />
            </div>
          </div>
        </div>
      </div>
      <Fader grip={grips.level} name="Level" />
    </div>
  );
}

/** What a phase shape makes of a sine, as its picture in the menu. */
function ShapeGlyph({ shape }: { shape: number }) {
  const path = useMemo(() => cyclePath(shapedCycle(sine, { phaseShape: shape, phaseDistortion: 55, fold: 0, feedback: 0 }, 48)), [shape]);
  return (
    <svg className="glyph" width={22} height={12} viewBox="0 0 100 30" preserveAspectRatio="none" aria-hidden="true">
      <path d={path} fill="none" stroke="currentColor" strokeWidth={1.3} vectorEffect="non-scaling-stroke" />
    </svg>
  );
}

/** The pitch, from its middle: where a note's pitch and other modulation land, and so where they take it. */
function PitchBar({ grip }: { grip: GripState }) {
  const at = (value: number) => `${pitchToShare(value, grip.param.max) * 100}%`;
  const between = (from: number, to: number) => ({
    left: at(Math.min(from, to)),
    width: `${Math.abs(pitchToShare(to, grip.param.max) - pitchToShare(from, grip.param.max)) * 100}%`,
  });
  return (
    <Grip
      grip={grip}
      className="pitch-bar"
      bodyClass="pitch-bar-body"
      beside={
        <span className="pitch-bar-label">
          Pitch <GripValue grip={grip} />
        </span>
      }
    >
      <span className="pitch-bar-middle" />
      <span className="pitch-bar-fill" style={between(0, grip.value)} />
      {grip.swing && <span className="pitch-bar-swing" style={between(grip.swing.low, grip.swing.high)} />}
      {grip.swing?.now !== undefined && <span className="pitch-bar-now" style={{ left: at(grip.swing.now) }} />}
      <span className="pitch-bar-thumb" style={{ left: at(grip.value) }} />
    </Grip>
  );
}

/** A built-in table as a landscape with the cycle its Position plays across it (3D), or that cycle alone (2D): a drag
    across sets the Position, and a click switches between the two. `start` is the phase a note starts at, a dot on the
    played cycle; `fm` says that an FM input moves it, which the picture leaves out. */
function OscillatorWave({ track, node, info, start, fm }: PanelProps & { start?: number; fm: boolean }) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const shape = waveShapeOf(node.params);
  const positionParam = param('position');
  const position = useParam(track, node, positionParam);
  const fileTable = !!node.fileId;
  const drag = useRef<{ x: number; value: number; fine: boolean; last: number; moved: boolean } | null>(null);
  const landscape = useLayout((s) => s.oscillatorPanel3d);
  // The value being dragged shows at once, before the engine has it.
  const shown = { ...shape, position: position.value };
  const named = namedShapeAt(shown.table, shown.position);
  const source = fileTable
    ? `File wavetable · ${formatParam(positionParam, shown.position)}`
    : (named?.name ?? `${positionParam.name} ${formatParam(positionParam, shown.position)}`);
  const peak = peakText(shown);
  const label = [source, peak && `peak at ${peak}`, fm && !fileTable && 'without FM'].filter(Boolean).join(' · ');
  const cycle = start === undefined || landscape ? undefined : cycleOf(node, shown.position);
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
      {!fileTable && (landscape ? <WavetableLandscape shape={shown} start={start} /> : <WaveCycle node={node} position={shown.position} className="osc-wave-cycle" />)}
      {cycle && start !== undefined && (
        <span className="osc-wave-start">
          <span style={{ left: `${start * 100}%`, top: `${lineShare(valueAt(cycle, start)) * 100}%` }} />
        </span>
      )}
      <span className={`osc-wave-label ${fileTable ? '' : 'left'}`}>{label}</span>
    </div>
  );
}

/** The wavetable's source: a built-in table or the drawn cycle, or a file with its frame size. */
function WavetableSource({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  return (
    <NodeFileSource
      track={track}
      node={node}
      builtin={<ChoiceSlot track={track} node={node} param={param('table')} />}
      extra={<ChoiceSlot track={track} node={node} param={param('frameSize')} label="Frame" />}
      drop="oscillator.importTable"
      dialog="oscillator.importTableDialog"
      titles={{
        drop: 'Drop a wavetable or a recording of one held note here',
        load: 'Load a wavetable',
        back: 'Back to the built-in tables and the drawn cycle',
      }}
    />
  );
}
