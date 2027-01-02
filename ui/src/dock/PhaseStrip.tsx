import { Dices } from 'lucide-react';
import { useRef } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { MidiLearnable } from '../components/MidiLearn';
import { paramActive } from '../graph/lfo';
import { newGestureId } from '../store/store';
import { Toggle } from '../ui/controls';
import { GripWord, useGripPair, type GripState, type Travel } from './Grip';
import { ParamField } from './Knob';
import { phaseModeParams, startBands, voiceStarts, type PhaseMode } from './oscillatorView';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';
import { useParam } from './useParam';
import { cyclePath } from './WaveCycle';

const percent = (share: number) => `${share * 100}%`;

/** The start goes along the strip; the range of a random one up and down, over further than the strip is high. */
export const STRIP_START: Travel = { axis: 'x', pixels: (held) => held.getBoundingClientRect().width, snap: Math.round };
export const STRIP_RANGE: Travel = { axis: 'y', pixels: () => 120, snap: (value) => Math.max(1, Math.round(value)) };

const MODES: { mode: PhaseMode; name: string; hint: string }[] = [
  { mode: 'fixed', name: 'Fixed', hint: 'every note starts at the marker' },
  { mode: 'random', name: 'Random', hint: 'every note, and each of its unison voices, starts somewhere in the range around the marker' },
  { mode: 'free', name: 'Free', hint: 'notes start anywhere, and the phase runs on between them' },
];

/** Where in its cycle a note starts, on a flat copy of the wave it plays, so that it is the same under every picture: the marker, and
    either the range around it that a random start falls in, every unison voice's own, or a tick for each further voice of a fixed one.
    Below it the three ways to start, of which Random and Free have a seed. */
export function PhaseStrip({
  track,
  node,
  param,
  start,
  range,
  mode,
  voices,
  cycle,
}: {
  track: Track;
  node: GraphNode;
  param: (id: string) => ParamDescriptor;
  start: GripState;
  range: GripState;
  mode: PhaseMode;
  voices: number;
  cycle: number[] | undefined;
}) {
  const pair = useGripPair(start, mode === 'random' ? range : undefined, true);
  const free = useParam(track, node, param('free'));
  const fresh = useParam(track, node, param('newPerPlay'));
  // What Random goes back to after Fixed.
  const lastRange = useRef(100);
  if (range.value > 0) lastRange.current = range.value;
  const pick = (next: PhaseMode) => {
    const gesture = newGestureId();
    const edits: Record<string, { value: number; set: (value: number, gesture: string) => void }> = { free, randomPhase: range.edit };
    for (const [id, value] of Object.entries(phaseModeParams(next, range.value, lastRange.current)))
      if (edits[id].value !== value) edits[id].set(value, gesture);
  };

  const share = (value: number) => value / start.param.max;
  const at = share(start.swing?.now ?? start.value) % 1;
  const running = mode === 'free';
  const bands = running ? [{ from: 0, to: 1 }] : mode === 'random' ? startBands(at, (range.swing?.now ?? range.value) / 100) : [];
  const idle = running ? 'A phase that runs free starts anywhere' : undefined;
  return (
    <div className="osc-phase">
      <div className="phase-line">
        <GripWord grip={start} name="Start" idle={idle} />
        <div
          className={`phase-strip ${mode} ${start.link.classes}`}
          inert={running}
          title={idle ?? `Where a note starts in the wave: drag sideways${mode === 'random' ? ', and up and down for how far its random start ranges' : ''} (Shift: fine), double-click to reset`}
          {...start.link.drop}
          {...(start.link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})}
          {...pair}
        >
          {bands.map((band) => (
            <span key={band.from} className="phase-band" style={{ left: percent(band.from), width: percent(band.to - band.from) }} />
          ))}
          {start.swing && !running && (
            <span className="grip-swing phase-swing" style={{ left: percent(share(start.swing.low)), width: percent(share(start.swing.high) - share(start.swing.low)) }} />
          )}
          {cycle && (
            <svg viewBox="0 0 100 30" preserveAspectRatio="none" aria-hidden="true">
              <path d={cyclePath(cycle)} className="wave-cycle-line" />
            </svg>
          )}
          {mode === 'fixed' && voiceStarts(at, voices).slice(1).map((place) => <span key={place} className="phase-tick" style={{ left: percent(place) }} />)}
          {!running && <span className="phase-marker" style={{ left: percent(at) }} />}
        </div>
        <GripWord grip={range} name="Range" idle={mode === 'random' ? undefined : 'For a random start'} />
      </div>
      <div className="phase-modes">
        <div className="segmented" role="radiogroup" aria-label="How a note's phase starts">
          {MODES.map(({ mode: own, name, hint }) => (
            <MidiLearnable key={own} target={{ trackId: track.id, nodeId: node.id, param: own === 'free' ? 'free' : 'randomPhase' }} contents>
              <button role="radio" aria-checked={mode === own} className={mode === own ? 'active' : ''} title={`${name}: ${hint}`} onClick={() => pick(own)}>
                {name}
              </button>
            </MidiLearnable>
          ))}
        </div>
        <ParamField track={track} node={node} param={param('seed')} />
        <span className={paramActive(node, 'newPerPlay') ? '' : 'inactive'} inert={!paramActive(node, 'newPerPlay')}>
          <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: 'newPerPlay' }} contents>
            <Toggle
              icon
              on={fresh.value >= 0.5}
              aria-label="New per play"
              title={`New per play: ${fresh.value >= 0.5 ? 'other random starts on every play' : 'a note has the same random start on every play, by the seed'} (click to switch)`}
              onChange={(on) => fresh.set(on ? 1 : 0)}
            >
              <Dices size={13} />
            </Toggle>
          </MidiLearnable>
        </span>
      </div>
    </div>
  );
}
