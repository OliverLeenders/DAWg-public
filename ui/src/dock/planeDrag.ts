import { useRef } from 'react';
import type { ParamDescriptor } from '../bridge/protocol';
import { newGestureId } from '../store/store';
import type { useParam } from './useParam';

/** One parameter a picture's drag changes: `across` of its value over the picture's width (x) or height (y), rounded
    to whole steps when `whole`. */
export type DragAxis = { edit: ReturnType<typeof useParam>; param: ParamDescriptor; across: number; whole?: boolean };

/**
 * A drag over a picture that changes two parameters at once, in one undo step: across for `x`, up for `y` (Shift:
 * ten times finer, from wherever it is when Shift goes down or up). Double-click resets both, in one step. Returns the handlers to
 * spread on the picture's element.
 */
export function usePlaneDrag(x: DragAxis, y: DragAxis) {
  const drag = useRef<{ x: number; y: number; from: [number, number]; last: [number, number]; fine: boolean } | null>(null);
  const clamp = (axis: DragAxis, v: number) => {
    const value = Math.min(axis.param.max, Math.max(axis.param.min, v));
    return axis.whole ? Math.round(value) : value;
  };
  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    x.edit.end();
    y.edit.end();
  };
  return {
    onPointerDown: (e: React.PointerEvent<HTMLElement>) => {
      e.currentTarget.setPointerCapture(e.pointerId);
      const from: [number, number] = [x.edit.value, y.edit.value];
      drag.current = { x: e.clientX, y: e.clientY, from, last: from, fine: e.shiftKey };
      const gesture = newGestureId();
      x.edit.begin(gesture);
      y.edit.begin(gesture);
    },
    onPointerMove: (e: React.PointerEvent<HTMLElement>) => {
      const d = drag.current;
      if (!d) return;
      // Pressing or letting go of Shift carries on from where it is.
      if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, y: e.clientY, from: d.last, fine: e.shiftKey });
      const bounds = e.currentTarget.getBoundingClientRect();
      const fine = d.fine ? 10 : 1;
      // Unrounded, so a slow drag still adds up to a whole step.
      const raw: [number, number] = [
        d.from[0] + ((e.clientX - d.x) / Math.max(1, bounds.width * fine)) * x.across,
        d.from[1] - ((e.clientY - d.y) / Math.max(1, bounds.height * fine)) * y.across,
      ];
      d.last = [Math.min(x.param.max, Math.max(x.param.min, raw[0])), Math.min(y.param.max, Math.max(y.param.min, raw[1]))];
      x.edit.drag(clamp(x, raw[0]));
      y.edit.drag(clamp(y, raw[1]));
    },
    onPointerUp: end,
    onPointerCancel: end,
    onLostPointerCapture: end,
    onDoubleClick: () => {
      const gesture = newGestureId();
      x.edit.set(x.param.default, gesture);
      y.edit.set(y.param.default, gesture);
    },
  };
}
