import { describe, expect, it, vi } from 'vitest';
import type { Clip, CurvePoint } from '../bridge/protocol';
import type { Theme } from '../canvas/theme';

vi.mock('../store/store', () => ({ dispatch: vi.fn() }));
import { drawControllerLane, MOD_WHEEL } from './controllers';
import type { View } from './geometry';

describe('controller lanes', () => {
  it("draws a bent segment's handle at its tension point, where it is grabbed, not on the curve", () => {
    const arcs: Array<[number, number]> = [];
    const ctx = new Proxy({} as Record<string, unknown>, {
      get: (target, key: string) => (key === 'arc' ? (x: number, y: number) => arcs.push([x, y]) : (target[key] ?? (() => {}))),
    }) as unknown as CanvasRenderingContext2D;
    const clip = { id: 1, start: 0, length: 100, offset: 0, loopStart: 0, loopLength: 0 } as Clip;
    const view = { startTick: 0, pxPerTick: 1 } as View;
    const points: CurvePoint[] = [[0, 0, 3, 0, 0.25, 0.9], [100, 1, 0, 0]];

    drawControllerLane(ctx, { width: 100, height: 112 }, view, {} as Theme, clip, MOD_WHEEL, points, '#fff', new Set());

    // 100 px of value range below a 6 px margin: 0.9 is 10 px down.
    expect(arcs).toHaveLength(1);
    expect(arcs[0][0]).toBeCloseTo(25);
    expect(arcs[0][1]).toBeCloseTo(16);
  });
});
