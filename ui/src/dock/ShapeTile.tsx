import type { ReactNode } from 'react';
import { toPosition } from '../graph/params';
import { Grip, GripLabel, type GripState } from './Grip';
import { cyclePath } from './WaveCycle';

const percent = (share: number) => `${share * 100}%`;

/** One way the Oscillator shapes its wave, as a picture of the wave with only that done to it: dragged up for more, filled up to its
    value. `foot` goes under its name. */
export function ShapeTile({ grip, name, cycle, foot }: { grip: GripState; name: string; cycle: number[]; foot?: ReactNode }) {
  const at = (value: number) => percent(toPosition(grip.param, value));
  const { swing } = grip;
  return (
    <div className="shape-tile">
      <Grip grip={grip} className="shape-tile-grip" bodyClass="shape-tile-body" beside={<GripLabel grip={grip} name={name} />}>
        <span className="shape-tile-fill" style={{ height: at(grip.value) }} />
        {swing && <span className="grip-swing" style={{ bottom: at(swing.low), height: percent(toPosition(grip.param, swing.high) - toPosition(grip.param, swing.low)) }} />}
        <svg className={grip.value > 0 || swing ? '' : 'idle'} viewBox="0 0 100 30" preserveAspectRatio="none" aria-hidden="true">
          <path d={cyclePath(cycle)} className="wave-cycle-line" />
        </svg>
        {swing?.now !== undefined && <span className="grip-now" style={{ bottom: at(swing.now) }} />}
      </Grip>
      <div className="shape-tile-foot">{foot}</div>
    </div>
  );
}
