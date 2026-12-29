import { describe, expect, it } from 'vitest';
import { CABINET, drumDegrees, hornDegrees, microphones, rpm } from './rotaryView';

describe('the Rotary picture', () => {
  it('puts the microphones in front, left and right, as far apart as Width says', () => {
    const [left, right] = microphones(80, 90);
    expect(left.x).toBeCloseTo(-right.x);
    expect(left.x).toBeLessThan(0);
    expect(left.y).toBeCloseTo(right.y);
    expect(Math.atan2(right.x, right.y)).toBeCloseTo(Math.PI / 4);
    expect(microphones(80, 0)[0].x).toBeCloseTo(0);
    expect(microphones(80, 180)[1].y).toBeCloseTo(0);
  });

  it('draws them outside the cabinet, and farther away the farther they are', () => {
    const away = [30, 80, 200].map((cm) => Math.hypot(...Object.values(microphones(cm, 180)[1])));
    expect(away[0]).toBeGreaterThan(CABINET.side);
    expect(away[1]).toBeGreaterThan(away[0]);
    expect(away[2]).toBeGreaterThan(away[1]);
  });

  it('turns the horn and the drum opposite ways, and reads their speed in turns a minute', () => {
    expect(hornDegrees(0.25)).toBe(90);
    expect(drumDegrees(0.25)).toBe(-90);
    expect(rpm(400 / 60)).toBe('400');
  });
});
