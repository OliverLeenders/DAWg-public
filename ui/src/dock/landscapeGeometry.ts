// A wavetable as a landscape (OscillatorPanel's picture): phase runs along one side of a box, Position along the other,
// and the value is the height, so the crossfade between frames is the surface's shape. The box is seen corner on from
// above, so both of its sides recede: two vanishing points.

/** The surface's height either side of zero, as a share of the box's sides. */
export const AMPLITUDE = 0.11;
/** How far round the box is turned (radians): its phase side runs across and a little down to the right, Position
    from the bottom left up to the top right. */
const YAW = 0.62;
/** How far down the eye looks (radians). */
const PITCH = 0.72;
/** How far the eye is from the box's middle, in box sides: nearer is stronger perspective. */
const DISTANCE = 2.3;
/** The Position side is this long, against the phase side's 1. */
const DEPTH = 0.9;

export interface Point2 {
  x: number;
  y: number;
}

export interface Projected extends Point2 {
  /** How far from the eye: larger is further. */
  depth: number;
}

/** Where phase t (0..1) at value v (-1..1) of the table at Position w (0..1) is seen, before fitting. */
export function project(t: number, v: number, w: number): Projected {
  const [x0, y0, z0] = [t - 0.5, v * AMPLITUDE, (w - 0.5) * DEPTH];
  // Turned about the upright, then seen from above: what is further away is higher, and what is higher is nearer.
  const x1 = x0 * Math.cos(YAW) + z0 * Math.sin(YAW);
  const z1 = -x0 * Math.sin(YAW) + z0 * Math.cos(YAW);
  const y2 = y0 * Math.cos(PITCH) + z1 * Math.sin(PITCH);
  const z2 = -y0 * Math.sin(PITCH) + z1 * Math.cos(PITCH) + DISTANCE;
  return { x: x1 / z2, y: -y2 / z2, depth: z2 };
}

/** The box's eight corners, the surface's highest and lowest reach. */
export function boxCorners(): Projected[] {
  const corners: Projected[] = [];
  for (const t of [0, 1]) for (const v of [-1, 1]) for (const w of [0, 1]) corners.push(project(t, v, w));
  return corners;
}

/** The scale and offset that fit the box into width by height, less a margin, keeping its proportions. */
export function fitBox(width: number, height: number, margin: number) {
  const corners = boxCorners();
  const xs = corners.map((c) => c.x);
  const ys = corners.map((c) => c.y);
  const [left, right, top, bottom] = [Math.min(...xs), Math.max(...xs), Math.min(...ys), Math.max(...ys)];
  const scale = Math.min((width - 2 * margin) / (right - left), (height - 2 * margin) / (bottom - top));
  return {
    scale,
    x: (width - (right - left) * scale) / 2 - left * scale,
    y: (height - (bottom - top) * scale) / 2 - top * scale,
  };
}

export interface Facet {
  corners: Point2[];
  depth: number;
  /** The facet's mean value, -1..1. */
  height: number;
  /** How steeply it rises along the phase, in value per cycle: what lights it. */
  slope: number;
}

/**
 * The surface as facets, furthest first, for painting over one another: `rows` is the table's values along Position
 * (each row one cycle, the first at Position 0, the last at 100 %), read as a grid.
 */
export function facetsOf(rows: number[][], place: (p: Projected) => Point2): Facet[] {
  const facets: Facet[] = [];
  const last = rows.length - 1;
  for (let r = 0; r < last; r++) {
    const count = rows[r].length - 1;
    for (let c = 0; c < count; c++) {
      const corners = [
        [c, r],
        [c + 1, r],
        [c + 1, r + 1],
        [c, r + 1],
      ].map(([i, j]) => project(i / count, rows[j][i], j / last));
      facets.push({
        corners: corners.map(place),
        depth: corners.reduce((sum, p) => sum + p.depth, 0) / 4,
        height: (rows[r][c] + rows[r][c + 1] + rows[r + 1][c] + rows[r + 1][c + 1]) / 4,
        slope: ((rows[r][c + 1] - rows[r][c] + rows[r + 1][c + 1] - rows[r + 1][c]) / 2) * count,
      });
    }
  }
  return facets.sort((a, b) => b.depth - a.depth);
}
