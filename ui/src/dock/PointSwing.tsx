import type { CSSProperties } from 'react';
import type { GripState } from './Grip';

/** Where modulation takes a point in a picture: up and down, or with `across` sideways. `x` and `y` place a value in the
    picture, as CSS lengths. */
export function PointSwing({ grip: { swing }, across, x, y }: { grip: GripState; across?: boolean; x: (value: number) => string; y: (value: number) => string }) {
  if (!swing) return null;
  // A calc() from one value's place to the other's, whichever way they lie.
  const from = across ? x : y;
  const apart = `max(${from(swing.high)} - ${from(swing.low)}, ${from(swing.low)} - ${from(swing.high)})`;
  const first = `min(${from(swing.high)}, ${from(swing.low)})`;
  const style: CSSProperties = across ? { left: first, width: apart, top: y(swing.low) } : { left: x(swing.low), top: first, height: apart };
  return (
    <>
      <span className={`grip-swing ${across ? 'point-swing-across' : 'point-swing'}`} style={style} />
      {swing.now !== undefined && (
        <span className={`grip-now ${across ? 'point-now-across' : 'point-swing'}`} style={{ left: x(swing.now), top: y(swing.now) }} />
      )}
    </>
  );
}
