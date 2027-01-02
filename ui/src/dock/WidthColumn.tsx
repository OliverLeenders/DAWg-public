import { toPosition } from '../graph/params';
import { Grip, GripLabel, type GripState, type Travel } from './Grip';

const percent = (share: number) => `${share * 100}%`;
const SIDES = ['bottom', 'top'] as const;

/** Width goes up and down from the middle. */
export const WIDTH: Travel = { axis: 'y', pixels: (held) => held.getBoundingClientRect().height / 2, mirrored: true, snap: Math.round };

/** So does a shifter's Spread, whose values aren't whole. */
export const SPREAD: Travel = { ...WIDTH, snap: undefined };

/** How far apart the sides are, open from the middle: L at the top, R at the bottom. Two marks show a width to go by: 100 % where it
    goes beyond that, or `mark`. `idle` says why it does nothing now, and dims and locks it. */
export function WidthColumn({ grip, name = 'Width', idle, mark }: { grip: GripState; name?: string; idle?: string; mark?: number }) {
  const { swing } = grip;
  const { max, unit } = grip.param;
  const marked = mark ?? (unit === '%' && max > 100 ? 100 : undefined);
  // How far up from the foot of the column the upper end is.
  const at = (value: number) => 0.5 + toPosition(grip.param, value) / 2;
  return (
    <div className={`width-column ${idle ? 'inactive' : ''}`} inert={!!idle} title={idle}>
      <Grip grip={grip} className="grip-column" bodyClass="grip-track" beside={<GripLabel grip={grip} name={name} />}>
        <span className="grip-fill" style={{ top: percent(1 - at(grip.value)), bottom: percent(1 - at(grip.value)) }} />
        {marked !== undefined && SIDES.map((side) => <span key={side} className="width-mark" style={{ [side]: percent(at(marked)) }} />)}
        {swing &&
          SIDES.map((side) => (
            <span key={side} className="grip-swing" style={{ [side]: percent(at(swing.low)), height: percent(at(swing.high) - at(swing.low)) }} />
          ))}
        {swing?.now !== undefined && SIDES.map((side) => <span key={side} className="grip-now" style={{ [side]: percent(at(swing.now!)) }} />)}
        <span className="width-end left" style={{ bottom: percent(at(grip.value)) }} />
        <span className="width-end right" style={{ top: percent(at(grip.value)) }} />
      </Grip>
    </div>
  );
}
