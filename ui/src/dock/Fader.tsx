import { toPosition } from '../graph/params';
import { Grip, GripLabel, type GripState, type Travel } from './Grip';
import { meterFill } from './ottView';

const percent = (share: number) => `${share * 100}%`;

/** A fader's way is its own height. */
export const FADER: Travel = { axis: 'y', pixels: (held) => held.getBoundingClientRect().height };

/** An upright fader over its name: with a level (dB) it has a meter in it, and without one it is filled up to its value, from 0
    where it goes both ways. `idle` says why it does nothing now, and dims and locks it. */
export function Fader({ grip, name, level, idle }: { grip: GripState; name: string; level?: number; idle?: string }) {
  const at = (value: number) => percent(toPosition(grip.param, value));
  const zero = toPosition(grip.param, Math.max(0, grip.param.min));
  const here = toPosition(grip.param, grip.value);
  const fader = (
    <Grip grip={grip} className="grip-column" bodyClass="grip-track" beside={<GripLabel grip={grip} name={name} />}>
      {level === undefined ? (
        <span className="grip-fill" style={{ bottom: percent(Math.min(zero, here)), height: percent(Math.abs(here - zero)) }} />
      ) : (
        <span className={`grip-meter ${level > -6 ? 'hot' : ''}`} style={{ height: percent(meterFill(level)) }} />
      )}
      {grip.swing && (
        <span className="grip-swing" style={{ bottom: at(grip.swing.low), top: percent(1 - toPosition(grip.param, grip.swing.high)) }} />
      )}
      {grip.swing?.now !== undefined && <span className="grip-now" style={{ bottom: at(grip.swing.now) }} />}
      <span className="grip-thumb" style={{ bottom: at(grip.value) }} />
    </Grip>
  );
  return idle ? (
    <div className="grip-idle" inert title={idle}>
      {fader}
    </div>
  ) : (
    fader
  );
}

/** A linear level in dB for a fader's meter; silence where there is none yet. */
export const levelDb = (level: number | undefined) => (level && level > 1e-6 ? 20 * Math.log10(level) : -120);
