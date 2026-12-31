import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { MidiLearnable } from '../components/MidiLearn';
import { paramActive } from '../graph/lfo';
import { toPosition } from '../graph/params';
import { useGrip } from './Grip';
import { snapPosition, TABLES } from './oscillatorWave';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';

// A parameter as an upright slider, for one that runs along an axis drawn beside it: the Oscillator's Position beside
// its wave (on its graph node and in its panel), a limiter's or clipper's ceiling beside its meter. Drag it up and down
// (Shift: fine), double-click to reset; the travel follows the parameter's taper, as a knob's does. Like a knob it takes
// a modulation source dropped on it, shows the swing its sources give it, sets the newest one's depth on an Alt-drag,
// learns a MIDI controller and shows its links. A parameter that does nothing now is dimmed and locked.

export interface ParamSliderProps {
  track: Track;
  node: GraphNode;
  param: ParamDescriptor;
  className?: string;
  style?: React.CSSProperties;
  /** Where a dragged value lands, if it snaps to some. */
  snap?: (value: number) => number;
  /** Why it is locked, when it is. */
  lockedTitle?: string;
}

export function ParamSlider({ track, node, param, className, style, snap, lockedTitle }: ParamSliderProps) {
  const grip = useGrip(track, node, param, { axis: 'y', pixels: (held) => held.getBoundingClientRect().height, snap });
  const applies = paramActive(node, param.id);
  const { link, marks } = grip;
  const swing = link.swing;

  return (
    <div
      className={`upright-slider nodrag nowheel ${applies ? '' : 'disabled'} ${link.classes} ${marks.classes} ${className ?? ''}`}
      inert={!applies}
      style={style}
      role="slider"
      aria-label={param.name}
      aria-valuemin={param.min}
      aria-valuemax={param.max}
      aria-valuenow={grip.value}
      aria-disabled={!applies}
      title={applies ? grip.title : (lockedTitle ?? `${param.name} does nothing now`)}
      {...link.drop}
      {...(link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})}
      {...marks.events}
    >
      <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: param.id }} contents>
        <div className="upright-slider-track" {...grip.handlers}>
          <span className="upright-slider-fill" style={{ height: `${toPosition(param, grip.value) * 100}%` }} />
          {swing && (
            <span
              className="upright-slider-swing"
              style={{ bottom: `${Math.min(swing.low, swing.high) * 100}%`, height: `${Math.abs(swing.high - swing.low) * 100}%` }}
            />
          )}
          {swing?.now !== undefined && <span className="upright-slider-now" style={{ bottom: `${swing.now * 100}%` }} />}
        </div>
      </MidiLearnable>
    </div>
  );
}

/** The Oscillator's Position beside its wave: on Basic shapes and Analog waves it snaps to the shapes that have names; on the drawn cycle, which has
    one frame, it is locked. */
export function PositionSlider({ track, node, param, className }: { track: Track; node: GraphNode; param: ParamDescriptor; className?: string }) {
  const table = Math.round(node.params.table ?? TABLES.basic);
  return (
    <ParamSlider
      track={track}
      node={node}
      param={param}
      className={className}
      snap={node.fileId ? undefined : (value) => snapPosition(table, value)}
      lockedTitle="The drawn cycle has one frame: Position does nothing"
    />
  );
}
