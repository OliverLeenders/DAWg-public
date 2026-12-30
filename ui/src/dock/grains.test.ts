import { describe, expect, it } from 'vitest';
import { grainsPerSecond, sprayShare } from './grains';

describe('Grains', () => {
  it('counts the grains that start each second', () => {
    expect(grainsPerSecond(120, 6)).toBe('50');
    expect(grainsPerSecond(1000, 0.25)).toBe('0.3');
    expect(grainsPerSecond(5, 32)).toBe('6400');
  });

  it('knows how much of the recording the spray covers', () => {
    expect(sprayShare(500, 10)).toBeCloseTo(0.05);
    expect(sprayShare(5000, 2)).toBe(1);
    expect(sprayShare(100, 0)).toBe(0);
  });
});
