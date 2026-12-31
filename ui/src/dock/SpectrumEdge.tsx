import type { ReactNode } from 'react';
import { frequencyToPosition, positionToFrequency } from '../graph/splits';
import { Grip, GripValue, type GripState, type Travel } from './Grip';

// A frequency as an upright line over a spectrum, to drag sideways: OTT's crossovers, the Delay's low and high cut and
// a sidechain's filters. The picture is a `spectrum-graph`, on the EQ's log axis from 20 Hz to 20 kHz.

const percent = (share: number) => `${share * 100}%`;

/** Along the frequency axis of the picture it is in. */
export const EDGE: Travel = {
  axis: 'x',
  pixels: (held) => held.closest('.spectrum-graph')?.getBoundingClientRect().width ?? 0,
  toShare: frequencyToPosition,
  fromShare: positionToFrequency,
};

/** Where the line is drawn: at the picture's ends far enough in to see and to grab. */
const lineAt = (hz: number) => `clamp(4px, ${percent(frequencyToPosition(hz))}, calc(100% - 4px))`;

/** The line, with its value beside it while it is pointed at: to its right, or with `leftwards` to its left. It stands at its value,
    or at the frequency `at` if that is not what the parameter is. */
export function SpectrumEdge({ grip, at, leftwards, name }: { grip: GripState; at?: number; leftwards?: boolean; name?: ReactNode }) {
  return (
    <Grip
      grip={grip}
      className={`grip-edge ${leftwards ? 'leftwards' : ''}`}
      style={{ left: lineAt(at ?? grip.value) }}
      bodyClass="grip-edge-body"
      beside={
        <span className="grip-tag">
          {name} <GripValue grip={grip} />
        </span>
      }
    />
  );
}

/** Where modulation takes a line, drawn over the picture. */
export function EdgeSwing({ grip: { swing } }: { grip: Pick<GripState, 'swing'> }) {
  if (!swing) return null;
  return (
    <>
      <span
        className="grip-swing across"
        style={{ left: percent(frequencyToPosition(swing.low)), right: percent(1 - frequencyToPosition(swing.high)) }}
      />
      {swing.now !== undefined && <span className="grip-now across" style={{ left: percent(frequencyToPosition(swing.now)) }} />}
    </>
  );
}
