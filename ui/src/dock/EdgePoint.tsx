import type { CSSProperties } from 'react';
import { toPosition } from '../graph/params';
import { CurvePoint, type NameSide } from './CurvePoint';
import type { GripState, Travel } from './Grip';

// A point on the edge of a picture, for what bends the picture without being a place in it: a shaper's Bias along the foot of
// its curve, the Bit Crusher's depth up the side of its staircase and its rate along the foot of the held wave. The picture is
// an `edged` element, and the edge goes from the parameter's lowest value to its highest.

export type Edge = 'foot' | 'left' | 'right';

/** How far from the picture's edges a point stays, in pixels; one on a side also stays clear of the points along the foot. */
const INSET = 9;
const OVER_FOOT = 29;

/** How much of the edge the points don't use, in pixels. */
const unused = (edge: Edge) => (edge === 'foot' ? 2 * INSET : INSET + OVER_FOOT);

const alongEdge = (edge: Edge, share: number): CSSProperties =>
  edge === 'foot'
    ? { left: `calc(${INSET}px + ${share} * (100% - ${2 * INSET}px))`, top: `calc(100% - ${INSET}px)` }
    : { left: edge === 'left' ? INSET : `calc(100% - ${INSET}px)`, top: `calc(${INSET}px + ${1 - share} * (100% - ${unused(edge)}px))` };

/** The travel of a point on an edge, for useGrip. */
export const edgeTravel = (edge: Edge, snap?: Travel['snap']): Travel => ({
  axis: edge === 'foot' ? 'x' : 'y',
  pixels: (held) => {
    const box = held.closest('.edged')!.getBoundingClientRect();
    return Math.max(20, (edge === 'foot' ? box.width : box.height) - unused(edge));
  },
  snap,
});

/** `text` is shown for the value where it says more than the number. */
export function EdgePoint({ grip, name, edge, text }: { grip: GripState; name: string; edge: Edge; text?: string }) {
  const at = (value: number) => toPosition(grip.param, value);
  const share = at(grip.value);
  const { swing } = grip;
  const side: NameSide = edge === 'left' || (edge === 'foot' && share < 0.6) ? 'right' : 'left';
  const across = edge === 'foot';
  return (
    <>
      {swing && (
        <span
          className={`grip-swing ${across ? 'point-swing-across' : 'point-swing'}`}
          style={{
            ...alongEdge(edge, across ? at(swing.low) : at(swing.high)),
            [across ? 'width' : 'height']: `calc(${at(swing.high) - at(swing.low)} * (100% - ${unused(edge)}px))`,
          }}
        />
      )}
      {swing?.now !== undefined && <span className={`grip-now ${across ? 'point-now-across' : 'point-swing'}`} style={alongEdge(edge, at(swing.now))} />}
      <CurvePoint grip={grip} name={name} style={alongEdge(edge, share)} side={side} text={text} />
    </>
  );
}
