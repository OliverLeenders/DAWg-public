import type { CSSProperties } from 'react';
import { Grip, GripValue, type GripState } from './Grip';

/** Where a point's name has room. */
export type NameSide = 'left' | 'right' | 'below-left' | 'below-right' | 'above-left' | 'above-right';

/** A point on a curve to take hold of, a ring with its name beside it, which gives way to its value while it is pointed at: a
    compressor's threshold and ratio, a gate's thresholds and range. `text` is shown for the value where it has a name of its own, and
    `typing` is what its field then opens with, where the value has more digits than are usual. `warn` says what is wrong with the value. */
export function CurvePoint({ grip, name, style, side, text, typing, warn }: {
  grip: GripState;
  name: string;
  style: CSSProperties;
  side: NameSide;
  text?: string;
  typing?: string;
  warn?: string;
}) {
  return (
    <Grip
      grip={grip}
      className={`curve-point ${side} ${warn ? 'warned' : ''}`}
      style={style}
      bodyClass={`curve-point-body ${grip.axis}`}
      beside={
        <span className="point-name" title={warn}>
          <span className="point-title">{name}</span>
          <GripValue grip={grip} shown={text} typing={typing} />
        </span>
      }
    />
  );
}
