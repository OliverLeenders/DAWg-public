import { describe, expect, it } from 'vitest';
import { amountAt, amountShare, amountText, amountTravel, BAND, fullShare, layout, snapAmount, timeText, yOf } from './feedbackView';

describe("the Feedback panel's picture", () => {
  const places = layout(160);

  it('has its axis in the middle, and as much room above it as below', () => {
    expect(places.foot - places.top).toBe(BAND);
    expect(places.middle - yOf(places, 1, false)).toBe(yOf(places, 1, true) - places.middle);
  });

  it('finds the amount that is as far up as it was put', () => {
    for (const resonant of [false, true])
      for (const above of [false, true])
        for (const amount of [1, 50, 97, 99.5, ...(above ? [120, 150] : [])])
          expect(amountAt(amountShare(amount, resonant, above), resonant, above)).toBeCloseTo(amount, 3);
  });

  it('gives the last percent of a string room', () => {
    expect(amountShare(50, true, false)).toBeCloseTo(0.1, 2);
    expect(amountShare(99.9, true, false) - amountShare(99, true, false)).toBeCloseTo(1 / 3);
    expect(amountShare(100, true, false)).toBe(1);
    expect(amountShare(100, true, true)).toBe(fullShare(true));
    expect(amountShare(150, true, true)).toBeCloseTo(1);
  });

  it('is dragged over the axis to turn the sound upside down', () => {
    for (const resonant of [false, true]) {
      const { toShare, fromShare, pixels } = amountTravel(places, resonant, false);
      expect(fromShare!(0)).toBe(-100);
      expect(fromShare!(0.5)).toBeCloseTo(0);
      expect(fromShare!(1)).toBe(100);
      for (const amount of [-99, -40, 30, 95]) expect(fromShare!(toShare!(amount))).toBeCloseTo(amount, 3);
      // As many pixels apart as the point goes.
      const apart = (toShare!(70) - toShare!(-70)) * pixels(null!);
      expect(apart).toBeCloseTo(yOf(places, amountShare(70, resonant, false), true) - yOf(places, amountShare(70, resonant, false), false));
    }
  });

  it('takes finer steps near 100 %', () => {
    expect(snapAmount(64.4, false)).toBe(64);
    expect(snapAmount(64.44, true)).toBe(64.4);
    expect(snapAmount(96.54, false)).toBe(96.5);
    expect(snapAmount(-99.678, false)).toBe(-99.68);
  });

  it('says how long the loop rings', () => {
    expect(amountText(99.68, 1000, 0.004)).toBe('99.68 % · rings 4.0 s');
    expect(amountText(100, null, 0.1)).toBe('100 % · rings on');
    expect(amountText(0, 0, 0.1)).toBe('0 %');
    expect([0.0042, 0.375, 3.31, 42].map(timeText)).toEqual(['4.2 ms', '375 ms', '3.3 s', '42 s']);
  });
});
