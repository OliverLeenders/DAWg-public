import { describe, expect, it } from 'vitest';
import { panToSide, sideToPan } from './UtilityPanel';

describe("the utility's pan on the goniometer's rim", () => {
  it('goes from the left axis over the middle to the right one', () => {
    expect(panToSide(-100)).toBeCloseTo(-Math.SQRT1_2);
    expect(panToSide(0)).toBe(0);
    expect(panToSide(100)).toBeCloseTo(Math.SQRT1_2);
  });

  it('comes back from where it is, and stops at the axes', () => {
    for (const pan of [-100, -37, 0, 12, 100]) expect(sideToPan(panToSide(pan))).toBeCloseTo(pan);
    expect(sideToPan(1)).toBeCloseTo(100);
    expect(sideToPan(-1)).toBeCloseTo(-100);
  });
});
