import { useState, type CSSProperties, type ReactNode } from 'react';
import { MidiLearnable } from '../components/MidiLearn';
import type { NameSide } from './CurvePoint';
import { Grip, GripValue, type GripState } from './Grip';
import type { usePictureDrag } from './planeDrag';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';

// A point that is two parameters at once, one sideways and one up and down: the Filter's cutoff and resonance, the Comb's pitch
// and amount, the Formant's shift and vowel, the Rotary's microphones. It is held as the rest of its picture is, by the picture's own
// handlers, and shows both values while it is pointed at, to type into.

/** How far such a point stays from the picture's edges, in pixels. */
export const POINT_INSET = 9;

/** One of the point's two parameters: `text` is shown for the value where it says more than the number. */
interface Side {
  grip: GripState;
  name: string;
  text?: string;
}

export function PlanePoint({ x, y, style, side, held, onReset }: {
  x: Side;
  y: Side;
  style: CSSProperties;
  side: NameSide;
  /** The picture is being held, wherever the pointer is. */
  held: boolean;
  /** What a double-click does, if not the picture's own. */
  onReset?: () => void;
}) {
  // A press goes on to the picture; with Alt it is the sideways parameter's alone, whose modulation depth that sets.
  const handlers: GripState['handlers'] = {
    ...x.grip.handlers,
    onPointerDown: (e) => {
      if (e.altKey && x.grip.link.depthLink) x.grip.handlers.onPointerDown(e);
    },
    onDoubleClick: () => onReset?.(),
  };
  const title = `${x.grip.param.name} and ${y.grip.param.name}: drag, double-click to reset`;
  return (
    <Grip
      grip={{ ...x.grip, held: held || x.grip.held, title, handlers }}
      className={`curve-point ${side}`}
      style={style}
      bodyClass="curve-point-body plane-point"
      beside={
        // A press on a value is to type into it, not to move the point there.
        <span className="point-name plane-values" onPointerDown={(e) => e.stopPropagation()} onDoubleClick={(e) => e.stopPropagation()}>
          <span>
            <span className="point-title">{x.name}</span>
            <GripValue grip={x.grip} shown={x.text} />
          </span>
          <SecondValue {...y} />
        </span>
      }
    />
  );
}

/** The second parameter's name and value, which take a modulation source and a MIDI controller as the point itself does for
    the first. */
function SecondValue({ grip, name, text }: Side) {
  const { link, marks } = grip;
  return (
    <span className={`${link.classes} ${marks.classes}`} {...link.drop} {...(link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})} {...marks.events}>
      <MidiLearnable target={{ trackId: grip.track.id, nodeId: grip.node.id, param: grip.param.id }}>
        <span className="point-title">{name}</span>
        <GripValue grip={grip} shown={text} />
      </MidiLearnable>
    </span>
  );
}

/** Where a point goes in a picture, given shares of its width and height (0 to 1 from the left and the top): across, held in from
    the edges; down, the inset at both ends is not part of the way. */
export const inPlane = (across: number, down: number): CSSProperties => ({
  left: `clamp(${POINT_INSET}px, ${across * 100}%, calc(100% - ${POINT_INSET}px))`,
  top: `calc(${POINT_INSET}px + ${down} * (100% - ${2 * POINT_INSET}px))`,
});

/** A picture that `handlers` (planeDrag.ts) make something to hold anywhere. `children` learn whether it is held. */
export function Plane({ className, title, handlers, children }: {
  className: string;
  title: string;
  handlers: ReturnType<typeof usePictureDrag>;
  children: (held: boolean) => ReactNode;
}) {
  const [held, setHeld] = useState(false);
  const end = () => {
    handlers.onPointerUp();
    setHeld(false);
  };
  return (
    <div
      className={`${className} plane`}
      title={title}
      {...handlers}
      onPointerDown={(e) => {
        handlers.onPointerDown(e);
        if (!e.button) setHeld(true);
      }}
      onPointerUp={end}
      onPointerCancel={end}
      onLostPointerCapture={end}
    >
      {children(held)}
    </div>
  );
}

/** Where modulation takes a point sideways: a bar through it, and a dot where it is now. `across` gives a value's share of the
    picture's width, and `down` is how far down the point is. */
export function SwingAcross({ grip: { swing }, across, down }: { grip: GripState; across: (value: number) => number; down: number }) {
  if (!swing) return null;
  const inside = (value: number) => Math.min(1, Math.max(0, across(value)));
  return (
    <>
      <span
        className="grip-swing point-swing-across"
        style={{ ...inPlane(inside(swing.low), down), width: `${(inside(swing.high) - inside(swing.low)) * 100}%` }}
      />
      {swing.now !== undefined && <span className="plane-now" style={inPlane(across(swing.now), down)} />}
    </>
  );
}

/** The same up and down: `down` gives a value's share of the way from the picture's top, and `across` is where the point is. */
export function SwingUp({ grip: { swing }, across, down }: { grip: GripState; across: number; down: (value: number) => number }) {
  if (!swing) return null;
  return (
    <>
      <span
        className="grip-swing point-swing"
        style={{ ...inPlane(across, down(swing.high)), height: `calc(${down(swing.low) - down(swing.high)} * (100% - ${2 * POINT_INSET}px))` }}
      />
      {swing.now !== undefined && <span className="plane-now" style={inPlane(across, down(swing.now))} />}
    </>
  );
}
