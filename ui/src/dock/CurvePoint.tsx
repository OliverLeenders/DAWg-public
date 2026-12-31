import type { CSSProperties } from 'react';
import { Grip, GripValue, type GripState } from './Grip';

/** Where a point's name has room. */
export type NameSide = 'left' | 'right' | 'below-left' | 'below-right' | 'above-left' | 'above-right';

/** A point on a curve to take hold of, a ring with its name beside it, which gives way to its value while it is pointed at: a
    compressor's threshold and ratio, a gate's thresholds and range. `text` is shown for the value where it has a name of its own. */
export function CurvePoint({ grip, name, style, side, text }: {
  grip: GripState;
  name: string;
  style: CSSProperties;
  side: NameSide;
  text?: string;
}) {
  return (
    <Grip
      grip={grip}
      className={`curve-point ${side}`}
      style={style}
      bodyClass={`curve-point-body ${grip.axis}`}
      beside={
        <span className="point-name">
          <span className="point-title">{name}</span>
          <GripValue grip={grip} shown={text} />
        </span>
      }
    />
  );
}
