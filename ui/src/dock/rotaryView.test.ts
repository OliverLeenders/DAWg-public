import { describe, expect, it } from 'vitest';
import { CABINET, drumDegrees, hornDegrees, inView, microphoneAt, microphones, rpm } from './rotaryView';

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

  it('finds what puts a microphone where it is dragged to', () => {
    for (const [distance, width] of [[30, 20], [80, 100], [200, 180]]) {
      const [, right] = microphones(distance, width);
      expect(microphoneAt(right.x, right.y).distance).toBeCloseTo(distance);
      expect(microphoneAt(right.x, right.y).width).toBeCloseTo(width);
    }
    // Past the front's middle, behind it, or into the cabinet it stays at the nearest place there is.
    expect(microphoneAt(-20, 40).width).toBe(0);
    expect(microphoneAt(60, -20).width).toBe(180);
    expect(microphoneAt(5, 5).distance).toBe(30);
  });

  it('has the whole way of the microphones in the picture', () => {
    for (const width of [0, 90, 180]) {
      for (const place of microphones(200, width).map(inView)) {
        expect(place.across).toBeGreaterThan(0);
        expect(place.across).toBeLessThan(1);
        expect(place.down).toBeLessThan(1);
      }
    }
  });
});
