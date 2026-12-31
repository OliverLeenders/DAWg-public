import { Grip, GripValue, type GripState } from './Grip';

const percent = (share: number) => `${share * 100}%`;

/** A level as a line right across a picture, to take hold of anywhere along it and drag up and down: a clipper's and a limiter's
    ceiling. `at` is how far down the picture a value is, 0 to 1. Its name is under it, or over it near the picture's foot. */
export function LevelLine({ grip, name, at }: { grip: GripState; name: string; at: (value: number) => number }) {
  const { swing } = grip;
  const here = at(grip.value);
  return (
    <>
      {swing && <span className="grip-swing" style={{ top: percent(at(swing.high)), height: percent(at(swing.low) - at(swing.high)) }} />}
      {swing?.now !== undefined && <span className="grip-now" style={{ top: percent(at(swing.now)) }} />}
      <Grip
        grip={grip}
        className={`level-line ${here > 0.7 ? 'low' : ''}`}
        style={{ top: `clamp(6px, ${percent(here)}, calc(100% - 6px))` }}
        bodyClass="level-line-body"
        beside={
          <span className="point-name">
            {name} <GripValue grip={grip} />
          </span>
        }
      />
    </>
  );
}
