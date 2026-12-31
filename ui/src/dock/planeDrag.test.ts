import { describe, expect, it, vi } from 'vitest';
import type { ParamDescriptor } from '../bridge/protocol';
import { usePlaneDrag, type DragAxis } from './planeDrag';

vi.mock('react', async (original) => ({ ...(await original<typeof import('react')>()), useRef: (current: unknown) => ({ current }) }));

const axis = () => {
  const edit = { value: 50, begin: vi.fn(), drag: vi.fn(), end: vi.fn(), set: vi.fn() };
  const param = { min: 0, max: 100, default: 25 } as ParamDescriptor;
  return { edit, axis: { edit, param, across: 100 } as unknown as DragAxis };
};

const pointer = (x: number, y: number) =>
  ({
    clientX: x,
    clientY: y,
    shiftKey: false,
    pointerId: 1,
    currentTarget: { setPointerCapture: () => {}, getBoundingClientRect: () => ({ width: 100, height: 100 }) },
  }) as unknown as React.PointerEvent<HTMLElement>;

describe('a drag over a picture', () => {
  it('changes both parameters in one gesture, a new one for each drag', () => {
    const x = axis();
    const y = axis();
    const handlers = usePlaneDrag(x.axis, y.axis);

    handlers.onPointerDown(pointer(0, 0));
    handlers.onPointerMove(pointer(10, 20));
    handlers.onPointerUp();
    handlers.onPointerDown(pointer(0, 0));

    expect(x.edit.drag).toHaveBeenCalledWith(60);
    expect(y.edit.drag).toHaveBeenCalledWith(30);
    const [first, second] = x.edit.begin.mock.calls.map(([gesture]) => gesture as string);
    expect(first).toBeTruthy();
    expect(second).not.toBe(first);
    expect(y.edit.begin.mock.calls).toEqual([[first], [second]]);
  });

  it('resets both in one gesture', () => {
    const x = axis();
    const y = axis();
    usePlaneDrag(x.axis, y.axis).onDoubleClick();

    const gesture = x.edit.set.mock.calls[0][1] as string;
    expect(gesture).toBeTruthy();
    expect(x.edit.set).toHaveBeenCalledWith(25, gesture);
    expect(y.edit.set).toHaveBeenCalledWith(25, gesture);
  });

  it('goes by the way there is where the edges are not part of it', () => {
    const x = axis();
    const y = axis();
    const handlers = usePlaneDrag(x.axis, { ...y.axis, inset: 20 });

    handlers.onPointerDown(pointer(0, 0));
    handlers.onPointerMove(pointer(0, -8));

    expect(y.edit.drag).toHaveBeenCalledWith(60);
  });
});
