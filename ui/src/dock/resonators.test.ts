import { describe, expect, it } from 'vitest';
import type { ResonatorSlopes } from '../bridge/protocol';
import { AXIS, keyOf, layout, LEVEL_RANGE, LEVEL_TOP, levelY, ringAt, ringPerOctave, ringY, stretched, stretchFor, toneLineAt } from './resonators';
import { strikeTravel } from './StruckThing';

const slopes: ResonatorSlopes = { toneDb: 9, toneOctaves: 4, dampingHalves: 2, stretchDoubles: 1 };

describe("the Resonators' picture", () => {
  const places = layout(182);

  it('has the levels over the axis and the times under it', () => {
    expect(levelY(places, 0)).toBe(LEVEL_TOP);
    expect(levelY(places, -LEVEL_RANGE)).toBe(places.axis);
    expect(ringY(places, 0.01)).toBeGreaterThan(places.axis + AXIS);
    expect(ringY(places, 60)).toBeLessThan(182);
    expect(ringY(places, 2) - ringY(places, 1)).toBeCloseTo(ringPerOctave(places));
  });

  it('turns the line of Tone about its middle, and keeps it level from four octaves up', () => {
    expect(toneLineAt(slopes, 100, 4) - toneLineAt(slopes, 100, 0)).toBeCloseTo(36);
    expect(toneLineAt(slopes, 100, 6)).toBeCloseTo(toneLineAt(slopes, 100, 4));
    for (const tone of [-100, 0, 60]) expect(toneLineAt(slopes, tone, 2)).toBeCloseTo(-20);
  });

  it('lets the high partials die sooner by Damping, and the low ones later', () => {
    expect(ringAt(slopes, 2000, 50, 1)).toBeCloseTo(1);
    expect(ringAt(slopes, 2000, 100, 2)).toBeCloseTo(0.125);
    expect(ringAt(slopes, 2000, 50, -1)).toBeCloseTo(4);
    expect(ringAt(slopes, 2000, 0, 5)).toBeCloseTo(2);
  });

  it('stretches octaves, and finds the Stretch for it', () => {
    expect(stretched(slopes, 100, 2)).toBeCloseTo(4);
    expect(stretched(slopes, -100, 2)).toBeCloseTo(1);
    for (const value of [-100, -30, 0, 55]) expect(stretchFor(slopes, stretched(slopes, value, 2), 2)).toBeCloseTo(value);
  });

  it('names the key that is heard', () => {
    expect(keyOf(0, 0)).toBe('C4');
    expect(keyOf(-19, 0)).toBe('F2');
    expect(keyOf(0, -14)).toBe('C4 −14 ct');
  });
});

describe('the point where it is struck', () => {
  it('goes from the edge to the middle of each thing, and back to the position it is at', () => {
    for (let model = 0; model < 6; model++) {
      const { toShare, fromShare } = strikeTravel(model);
      expect(toShare!(0)).toBeCloseTo(0);
      expect(toShare!(50)).toBeCloseTo(1);
      for (const position of [3, 20, 41]) expect(fromShare!(toShare!(position))).toBeCloseTo(position, 2);
    }
  });
});
