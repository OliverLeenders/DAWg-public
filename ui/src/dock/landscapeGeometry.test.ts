import { describe, expect, it } from 'vitest';
import { facetsOf, fitBox, project } from './landscapeGeometry';

const direction = (a: { x: number; y: number }, b: { x: number; y: number }) => Math.atan2(b.y - a.y, b.x - a.x);

describe('the wavetable landscape', () => {
  it('sees the box corner on, both of its sides receding', () => {
    // Parallel edges of the floor meet in the distance, along the phase and along the Position alike.
    const alongPhase = [direction(project(0, -1, 0), project(1, -1, 0)), direction(project(0, -1, 1), project(1, -1, 1))];
    const alongPosition = [direction(project(0, -1, 0), project(0, -1, 1)), direction(project(1, -1, 0), project(1, -1, 1))];
    expect(Math.abs(alongPhase[0] - alongPhase[1])).toBeGreaterThan(0.01);
    expect(Math.abs(alongPosition[0] - alongPosition[1])).toBeGreaterThan(0.01);
    // The first frame is nearer the eye than the last, and Position runs from the bottom left to the top right.
    expect(project(0.5, 0, 0).depth).toBeLessThan(project(0.5, 0, 1).depth);
    const [first, last] = [project(0, -1, 0), project(0, -1, 1)];
    expect(last.x).toBeGreaterThan(first.x);
    expect(last.y).toBeLessThan(first.y);
    // The eye is above: the surface's top is nearer than its floor.
    expect(project(0.5, 1, 0.5).depth).toBeLessThan(project(0.5, -1, 0.5).depth);
  });

  it('fits the box inside the picture, less its margin', () => {
    const fit = fitBox(200, 150, 6);
    for (const t of [0, 1]) for (const v of [-1, 1]) for (const w of [0, 1]) {
      const p = project(t, v, w);
      const [x, y] = [fit.x + p.x * fit.scale, fit.y + p.y * fit.scale];
      expect(x).toBeGreaterThanOrEqual(6 - 1e-9);
      expect(x).toBeLessThanOrEqual(194 + 1e-9);
      expect(y).toBeGreaterThanOrEqual(6 - 1e-9);
      expect(y).toBeLessThanOrEqual(144 + 1e-9);
    }
  });

  it('paints the furthest facets first', () => {
    const rows = [[0, 1, 0], [0, -1, 0], [1, 0, 1]];
    const facets = facetsOf(rows, (p) => p);
    expect(facets).toHaveLength(4);
    for (let i = 1; i < facets.length; i++) expect(facets[i].depth).toBeLessThanOrEqual(facets[i - 1].depth);
  });
});
