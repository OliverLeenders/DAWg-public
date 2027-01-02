import type { ReactNode } from 'react';
import { CurvePoint, type NameSide } from './CurvePoint';
import type { GripState, Travel } from './Grip';
import { PointSwing } from './PointSwing';

// What Resonators are named after, as a picture to strike (docs/design/sound-nodes.md, ND4): the point on it is the Position, from the
// edge (0 %) to the middle (50 %), at the very place that the engine's table of the model is worked out for.

/** The box the things are drawn in; the picture scales it to fit. */
const WIDTH = 150;
const HEIGHT = 120;
const MIDDLE = HEIGHT / 2;
const CENTRE = WIDTH / 2;

interface Thing {
  /** Where a strike is, for a position from 0 (the edge) to 0.5 (the middle). */
  at: (position: number) => [x: number, y: number];
  /** Which way the point is dragged. */
  axis: 'x' | 'y';
  /** Where the point's name has room. */
  side: NameSide;
  picture: (strike: [x: number, y: number]) => ReactNode;
}

const STRING_Y = 56;
const string: Thing = {
  at: (p) => [14 + p * (WIDTH - 28), STRING_Y + 20],
  axis: 'x',
  side: 'below-right',
  picture: ([x, y]) => (
    <>
      <path className="struck-rest" d={`M14 ${STRING_Y}H${WIDTH - 14}`} />
      <path className="struck-line" d={`M14 ${STRING_Y}L${x} ${y}L${WIDTH - 14} ${STRING_Y}`} />
      <path className="struck-stand" d={`M14 ${STRING_Y - 10}v20M${WIDTH - 14} ${STRING_Y - 10}v20`} />
    </>
  ),
};

/** Where a bar that is free at both ends stands still when it rings at its lowest, as a share of its length. */
const BAR_REST = 0.224;
const bar: Thing = {
  at: (p) => [12 + p * (WIDTH - 24), MIDDLE - 8],
  axis: 'x',
  side: 'above-right',
  picture: () => (
    <>
      <rect className="struck-body" x={12} y={MIDDLE - 8} width={WIDTH - 24} height={15} />
      {[BAR_REST, 1 - BAR_REST].map((share) => (
        <path key={share} className="struck-support" d={`M${12 + share * (WIDTH - 24)} ${MIDDLE + 8}l-7 14h14z`} />
      ))}
    </>
  ),
};

/** Closed on the left, where it is driven from, and open on the right. */
const tube: Thing = {
  at: (p) => [18 + p * (WIDTH - 34), MIDDLE],
  axis: 'x',
  side: 'right',
  picture: () => (
    <>
      <rect className="struck-inside" x={18} y={MIDDLE - 15} width={WIDTH - 34} height={30} />
      <path className="struck-line" d={`M${WIDTH - 16} ${MIDDLE - 15}H18v30H${WIDTH - 16}`} />
      <path className="struck-stop" d={`M18 ${MIDDLE - 15}v30`} />
    </>
  ),
};

/** The right side of the bell from the lip up, as a cubic curve; the left one mirrors it. */
const BELL = [
  [45, 96],
  [27, 82],
  [30, 52],
  [23, 24],
];
const onBell = (t: number, i: 0 | 1) =>
  (1 - t) ** 3 * BELL[0][i] + 3 * (1 - t) ** 2 * t * BELL[1][i] + 3 * (1 - t) * t * t * BELL[2][i] + t ** 3 * BELL[3][i];
const bell: Thing = {
  at: (p) => [CENTRE + onBell(2 * p, 0), onBell(2 * p, 1)],
  axis: 'y',
  side: 'left',
  picture: () => {
    const [lip, low, high, shoulder] = BELL;
    const right = ([x, y]: number[]) => `${CENTRE + x} ${y}`;
    const left = ([x, y]: number[]) => `${CENTRE - x} ${y}`;
    return (
      <>
        <path
          className="struck-body"
          d={`M${right(lip)}C${right(low)} ${right(high)} ${right(shoulder)}Q${CENTRE} 8 ${left(shoulder)}C${left(high)} ${left(low)} ${left(lip)}Z`}
        />
        <path className="struck-line" d={`M${CENTRE - 5} 16v-6h10v6`} />
        <circle className="struck-support" cx={CENTRE} cy={101} r={5} />
      </>
    );
  },
};

/** Seen from above, held at its rim. */
const SKIN = 50;
const membrane: Thing = {
  at: (p) => [CENTRE - (1 - 2 * p) * SKIN, MIDDLE],
  axis: 'x',
  side: 'below-right',
  picture: () => (
    <>
      <circle className="struck-rim" cx={CENTRE} cy={MIDDLE} r={SKIN + 4} />
      <circle className="struck-body" cx={CENTRE} cy={MIDDLE} r={SKIN} />
      <path className="struck-way" d={`M${CENTRE - SKIN} ${MIDDLE}h${SKIN}`} />
    </>
  ),
};

/** Its sides are as long as the engine's, and the strike moves in from its left, near a corner. */
const PLATE_SIDES = 1.3427;
const PLATE_LONG = 130;
const PLATE_SHORT = PLATE_LONG / PLATE_SIDES;
const plate: Thing = {
  at: (p) => [CENTRE - PLATE_LONG / 2 + p * PLATE_LONG, MIDDLE - PLATE_SHORT / 2 + (0.09 + 0.82 * p) * PLATE_SHORT],
  axis: 'x',
  side: 'below-right',
  picture: () => (
    <>
      <rect className="struck-body" x={CENTRE - PLATE_LONG / 2} y={MIDDLE - PLATE_SHORT / 2} width={PLATE_LONG} height={PLATE_SHORT} />
      <path className="struck-way" d={`M${plate.at(0).join(' ')}L${plate.at(0.5).join(' ')}`} />
    </>
  ),
};

const KEYS = 10;
const KEY = 13;
const KEYS_LEFT = CENTRE - (KEYS * KEY) / 2;
/** The white keys that have a black one at their left edge, from a C. */
const BLACK = [1, 2, 4, 5, 6, 8, 9];
/** Not a thing but the strings of a whole keyboard, each as loud wherever it is struck. */
const semitones: Thing = {
  at: () => [CENTRE, MIDDLE + 18],
  axis: 'x',
  side: 'below-right',
  picture: () => (
    <>
      {Array.from({ length: KEYS }, (_, i) => (
        <rect key={i} className="struck-body" x={KEYS_LEFT + i * KEY} y={MIDDLE - 28} width={KEY} height={56} />
      ))}
      {BLACK.map((i) => (
        <rect key={i} className="struck-key" x={KEYS_LEFT + (i - 0.3) * KEY} y={MIDDLE - 28} width={0.6 * KEY} height={33} />
      ))}
    </>
  ),
};

/** By the value of the Model parameter. */
const THINGS = [string, bar, tube, bell, membrane, plate, semitones];
const thingOf = (model: number) => THINGS[Math.min(THINGS.length - 1, Math.max(0, Math.round(model)))];

/** The Position's travel along the thing it is on, for useGrip. */
export function strikeTravel(model: number): Travel {
  const { at, axis } = thingOf(model);
  const along = axis === 'x' ? 0 : 1;
  return {
    axis,
    pixels: (held) => {
      const way = (axis === 'x' ? 1 : -1) * (at(0.5)[along] - at(0)[along]);
      return Math.max(1, (way / WIDTH) * held.closest('.struck-thing')!.getBoundingClientRect().width);
    },
    // A curved side is not as far up everywhere as along it.
    toShare: (value) => (at(value / 100)[along] - at(0)[along]) / (at(0.5)[along] - at(0)[along] || 1),
    fromShare: (share) => positionAt(share, (p) => (at(p)[along] - at(0)[along]) / (at(0.5)[along] - at(0)[along] || 1)),
    snap: Math.round,
  };
}

/** The position, in percent, whose share of the way is `share`; the way only goes forwards. */
function positionAt(share: number, shareOf: (position: number) => number): number {
  let [low, high] = [0, 0.5];
  for (let i = 0; i < 20; i++) {
    const middle = (low + high) / 2;
    if (shareOf(middle) < share) low = middle;
    else high = middle;
  }
  return 50 * (low + high);
}

/** The thing, with the point where it is struck. `idle` says why that makes no difference now, and dims and locks the point. */
export function StruckThing({ grip, model, idle }: { grip: GripState; model: number; idle?: string }) {
  const thing = thingOf(model);
  const x = (value: number) => `${(thing.at(value / 100)[0] / WIDTH) * 100}%`;
  const y = (value: number) => `${(thing.at(value / 100)[1] / HEIGHT) * 100}%`;
  return (
    <div className="struck-graph" title={idle}>
      <div className="struck-thing">
        <svg viewBox={`0 0 ${WIDTH} ${HEIGHT}`} aria-hidden="true">
          {thing.picture(thing.at(grip.value / 100))}
        </svg>
        <div className={`struck-point ${idle ? 'inactive' : ''}`} inert={!!idle}>
          {!idle && <PointSwing grip={grip} across={thing.axis === 'x'} x={x} y={y} />}
          <CurvePoint grip={grip} name="Position" style={{ left: x(grip.value), top: y(grip.value) }} side={thing.side} />
        </div>
      </div>
    </div>
  );
}
