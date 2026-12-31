import { useRef } from 'react';
import type { ParamDescriptor } from '../bridge/protocol';
import { newGestureId } from '../store/store';
import type { useParam } from './useParam';

/** One of the two parameters a picture's drag changes, rounded to whole steps when `whole`. */
export type DragParam = { edit: ReturnType<typeof useParam>; param: ParamDescriptor; whole?: boolean };

/** One that goes evenly along the picture: `across` of its value over the picture's width (x) or height (y), less the `inset`
    pixels that its way doesn't use. */
export type DragAxis = DragParam & { across: number; inset?: number };

type Pair = [number, number];

/** What the two values become when the pointer has `moved` (in pixels, to the right and down) since they were `from`. `pressed` is
    where in the picture the drag began. */
export type PictureMove = (from: Pair, moved: Pair, picture: { width: number; height: number }, pressed: Pair) => Pair;

/**
 * A drag over a picture that changes two parameters at once, in one undo step (Shift: ten times finer, from wherever it is when
 * Shift goes down or up). Double-click resets both, in one step. Returns the handlers to spread on the picture's element.
 */
export function usePictureDrag(x: DragParam, y: DragParam, move: PictureMove) {
  const drag = useRef<{ x: number; y: number; from: Pair; last: Pair; fine: boolean; pressed: Pair } | null>(null);
  const within = (axis: DragParam, v: number) => Math.min(axis.param.max, Math.max(axis.param.min, v));
  const rounded = (axis: DragParam, v: number) => (axis.whole ? Math.round(v) : v);
  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    x.edit.end();
    y.edit.end();
  };
  return {
    onPointerDown: (e: React.PointerEvent<HTMLElement>) => {
      if (e.button) return;
      e.currentTarget.setPointerCapture(e.pointerId);
      const from: Pair = [x.edit.value, y.edit.value];
      const bounds = e.currentTarget.getBoundingClientRect();
      const pressed: Pair = [e.clientX - bounds.left, e.clientY - bounds.top];
      drag.current = { x: e.clientX, y: e.clientY, from, last: from, fine: e.shiftKey, pressed };
      const gesture = newGestureId();
      x.edit.begin(gesture);
      y.edit.begin(gesture);
    },
    onPointerMove: (e: React.PointerEvent<HTMLElement>) => {
      const d = drag.current;
      if (!d) return;
      // Pressing or letting go of Shift carries on from where it is.
      if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, y: e.clientY, from: d.last, fine: e.shiftKey });
      const fine = d.fine ? 10 : 1;
      // Kept unrounded, so a slow drag still adds up to a whole step.
      const raw = move(d.from, [(e.clientX - d.x) / fine, (e.clientY - d.y) / fine], e.currentTarget.getBoundingClientRect(), d.pressed);
      d.last = [within(x, raw[0]), within(y, raw[1])];
      x.edit.drag(rounded(x, d.last[0]));
      y.edit.drag(rounded(y, d.last[1]));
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

/** Such a drag where one parameter goes evenly across the picture (`x`) and the other up it (`y`). */
export const usePlaneDrag = (x: DragAxis, y: DragAxis) =>
  usePictureDrag(x, y, (from, [right, down], { width, height }) => [
    from[0] + (right / Math.max(1, width - (x.inset ?? 0))) * x.across,
    from[1] - (down / Math.max(1, height - (y.inset ?? 0))) * y.across,
  ]);
