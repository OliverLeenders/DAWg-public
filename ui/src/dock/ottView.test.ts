import { describe, expect, it } from 'vitest';
import { bandEdges, changeBar, gainToTop, ottHit } from './ottView';

describe("OTT's picture", () => {
  it('puts the bands on a log frequency axis from 20 Hz to 20 kHz', () => {
    const edges = bandEdges(200, 2000);
    expect(edges[0]).toBe(0);
    expect(edges[1]).toBeCloseTo(1 / 3);
    expect(edges[2]).toBeCloseTo(2 / 3);
    expect(edges[3]).toBe(1);
  });

  it('draws what is turned up above the middle and what is turned down below it', () => {
    expect(changeBar(0)).toEqual({ top: 0.5, height: 0 });
    expect(changeBar(18)).toEqual({ top: 0.25, height: 0.25 });
    expect(changeBar(-18)).toEqual({ top: 0.5, height: 0.25 });
    expect(changeBar(-90)).toEqual({ top: 0.5, height: 0.5 });
    expect(gainToTop(36)).toBe(0);
  });

  it('takes hold of a crossover near it and of a band elsewhere', () => {
    const edges = [0, 0.3, 0.7, 1];
    expect(ottHit(0.31, edges, 0.02)).toEqual({ crossover: 0 });
    expect(ottHit(0.69, edges, 0.02)).toEqual({ crossover: 1 });
    expect(ottHit(0.1, edges, 0.02)).toEqual({ band: 0 });
    expect(ottHit(0.5, edges, 0.02)).toEqual({ band: 1 });
    expect(ottHit(0.9, edges, 0.02)).toEqual({ band: 2 });
  });
});
