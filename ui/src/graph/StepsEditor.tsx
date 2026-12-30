import { useEffect, useRef, useState, type PointerEvent as ReactPointerEvent } from 'react';
import type { GraphNode, NodeTypeInfo, Track } from '../bridge/protocol';
import { useParam } from '../dock/useParam';
import { newGestureId } from '../store/store';
import { MAX_STEPS, stepAt, stepLine, stepsOf, stepStarts, toTwelfth } from './stepShape';

// The Steps source's sequence as bars around zero, each as wide as its step is long (docs/design/sound-nodes.md, ND17).
// Dragging across them draws their values, Alt+drag a step's glide, and the end of a step its length.

/** Keep the bars clear of the canvas edges, in px. */
const PAD = 6;
/** How near a step's end, in px, a press takes hold of it. */
const EDGE = 4;

const HINT =
  'Drag across the steps to draw their values (Shift for twelfths: semitones when the way up is an octave); drag a step’s end to change its length; Alt+drag to set how much of the step glides; double-click for zero';

type Drag =
  /** Drawing values: the step the last move was in. */
  | { kind: 'value'; gesture: string; last: number; touched: Set<number> }
  | { kind: 'glide'; step: number }
  /** A step's end: the px a unit of length took when it was taken hold of, as the picture rescales meanwhile. */
  | { kind: 'length'; step: number; x: number; from: number; unit: number };

export function StepsEditor({
  track,
  node,
  info,
  selected,
  onSelect,
}: {
  track: Track;
  node: GraphNode;
  info: NodeTypeInfo;
  selected: number;
  onSelect: (step: number) => void;
}) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  // The same number of hooks whatever the count is, so all sixteen steps have theirs.
  const each = (name: string) => Array.from({ length: MAX_STEPS }, (_, i) => useParam(track, node, param(`${name}${i + 1}`)));
  const values = each('value');
  const lengths = each('length');
  const glides = each('glide');
  const count = useParam(track, node, param('steps')).value;

  const [size, setSize] = useState({ width: 0, height: 0 });
  const [overEdge, setOverEdge] = useState(false);
  const svg = useRef<SVGSVGElement>(null);
  const drag = useRef<Drag | null>(null);

  useEffect(() => {
    const element = svg.current;
    if (!element) return;
    const update = () => {
      const bounds = element.getBoundingClientRect();
      setSize({ width: bounds.width, height: bounds.height });
    };
    update();
    const observer = new ResizeObserver(update);
    observer.observe(element);
    return () => observer.disconnect();
  }, []);

  const steps = stepsOf((id) => {
    if (id === 'steps') return count;
    const [, name, number] = /^([a-z]+)(\d+)$/.exec(id)!;
    return { value: values, length: lengths, glide: glides }[name]![Number(number) - 1].value;
  });
  const starts = stepStarts(steps);
  const units = steps.reduce((sum, step) => sum + step.length, 0);
  const plot = Math.max(1, size.width - 2 * PAD);
  const height = Math.max(1, size.height - 2 * PAD);
  const toX = (share: number) => PAD + share * plot;
  const toY = (value: number) => PAD + ((1 - value) / 2) * height;
  const line = stepLine(steps).map(([x, y]) => `${toX(x)} ${toY(y)}`);

  const position = (e: { clientX: number; clientY: number }) => {
    const rect = svg.current?.getBoundingClientRect();
    return rect ? { x: e.clientX - rect.left, y: e.clientY - rect.top } : { x: 0, y: 0 };
  };
  const stepUnder = (x: number) => stepAt(starts, (x - PAD) / plot);
  const edgeUnder = (x: number) => starts.findIndex((start, i) => i > 0 && Math.abs(toX(start) - x) <= EDGE) - 1;
  const valueAt = (y: number, snap: boolean) => {
    const value = Math.max(-1, Math.min(1, 1 - (2 * (y - PAD)) / height));
    return (snap ? toTwelfth(value) : value) * 100;
  };
  const glideAt = (step: number, x: number) =>
    Math.max(0, Math.min(1, ((x - PAD) / plot - starts[step]) / (starts[step + 1] - starts[step]))) * 100;

  // A drawn value goes to every step between the last move's and this one's, all in one gesture: one undo step.
  const draw = (current: Extract<Drag, { kind: 'value' }>, step: number, value: number) => {
    for (let i = Math.min(current.last, step); i <= Math.max(current.last, step); i++) {
      if (i === current.last && i !== step) continue;
      if (!current.touched.has(i)) {
        current.touched.add(i);
        values[i].begin(current.gesture);
      }
      values[i].drag(value);
    }
    current.last = step;
  };

  const start = (e: ReactPointerEvent<SVGSVGElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    const at = position(e);
    const edge = edgeUnder(at.x);
    const step = edge >= 0 && !e.altKey ? edge : stepUnder(at.x);
    onSelect(step);
    svg.current?.setPointerCapture(e.pointerId);
    if (e.altKey) {
      drag.current = { kind: 'glide', step };
      glides[step].begin();
      glides[step].drag(glideAt(step, at.x));
    } else if (edge >= 0) {
      drag.current = { kind: 'length', step, x: at.x, from: steps[step].length, unit: plot / units };
      lengths[step].begin();
    } else {
      const current = { kind: 'value' as const, gesture: newGestureId(), last: step, touched: new Set<number>() };
      drag.current = current;
      draw(current, step, valueAt(at.y, e.shiftKey));
    }
  };

  const move = (e: ReactPointerEvent<SVGSVGElement>) => {
    const at = position(e);
    const current = drag.current;
    if (!current) {
      setOverEdge(!e.altKey && edgeUnder(at.x) >= 0);
      return;
    }
    if (current.kind === 'glide') glides[current.step].drag(glideAt(current.step, at.x));
    else if (current.kind === 'length') {
      const length = Math.round(current.from + (at.x - current.x) / current.unit);
      lengths[current.step].drag(Math.max(1, Math.min(param('length1').max, length)));
    } else {
      const step = stepUnder(at.x);
      draw(current, step, valueAt(at.y, e.shiftKey));
      if (step !== selected) onSelect(step);
    }
  };

  const finish = () => {
    const current = drag.current;
    if (!current) return;
    drag.current = null;
    if (current.kind === 'glide') glides[current.step].end();
    else if (current.kind === 'length') lengths[current.step].end();
    else current.touched.forEach((step) => values[step].end());
  };

  const clear = (e: { clientX: number; clientY: number }) => {
    const step = stepUnder(position(e).x);
    values[step].begin();
    values[step].drag(0);
    values[step].end();
  };

  return (
    <div className="adsr-editor">
      <svg
        ref={svg}
        className={`adsr-canvas steps-canvas ${overEdge ? 'over-edge' : ''}`}
        viewBox={`0 0 ${Math.max(1, size.width)} ${Math.max(1, size.height)}`}
        onPointerDown={start}
        onPointerMove={move}
        onPointerUp={finish}
        onPointerCancel={finish}
        onLostPointerCapture={finish}
        onDoubleClick={clear}
      >
        <title>{HINT}</title>
        <rect
          x={toX(starts[selected] ?? 0)}
          y={PAD}
          width={Math.max(0, toX(starts[selected + 1] ?? 0) - toX(starts[selected] ?? 0))}
          height={height}
          className="steps-selected"
        />
        {starts.map((at, i) => (
          <line key={i} x1={toX(at)} y1={PAD} x2={toX(at)} y2={PAD + height} className="adsr-grid" />
        ))}
        <path d={`M ${toX(0)} ${toY(0)} L ${line.join(' L ')} L ${toX(1)} ${toY(0)} Z`} className="adsr-fill" />
        <line x1={PAD} y1={toY(0)} x2={PAD + plot} y2={toY(0)} className="steps-zero" />
        <path d={`M ${line.join(' L ')}`} className="adsr-curve" />
      </svg>
    </div>
  );
}
