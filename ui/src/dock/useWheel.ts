import { useEffect, useRef, type RefObject } from 'react';

/** Takes the wheel over an element, keeping the page and the device strip from scrolling. React's own wheel listeners are
    passive, so this one is added by hand. The strip leaves the wheel to an element marked data-takes-wheel; Shift+wheel
    still scrolls it. */
export function useWheel(ref: RefObject<HTMLElement | null>, onWheel: (event: WheelEvent) => void) {
  const handler = useRef(onWheel);
  handler.current = onWheel;
  useEffect(() => {
    const element = ref.current;
    if (!element) return;
    const listen = (event: WheelEvent) => {
      if (event.shiftKey || event.deltaY === 0) return;
      event.preventDefault();
      handler.current(event);
    };
    element.addEventListener('wheel', listen, { passive: false });
    return () => element.removeEventListener('wheel', listen);
  }, [ref]);
}

/** How long after the last notch a turn of the wheel counts as over: until then it's one undo step. */
const BURST_MS = 400;

/** Changes a parameter by the wheel as one drag per turn, so a turn of many notches is one undo step. */
export function useWheelEdit(edit: { begin: () => void; drag: (value: number) => void; end: () => void }) {
  const latest = useRef(edit);
  latest.current = edit;
  const timer = useRef(0);
  useEffect(
    () => () => {
      if (timer.current) window.clearTimeout(timer.current);
    },
    [],
  );
  return (value: number) => {
    if (timer.current) window.clearTimeout(timer.current);
    else latest.current.begin();
    latest.current.drag(value);
    timer.current = window.setTimeout(() => {
      timer.current = 0;
      latest.current.end();
    }, BURST_MS);
  };
}
