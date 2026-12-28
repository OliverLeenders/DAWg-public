import { useEffect, useRef, useState, type PointerEvent as ReactPointerEvent } from 'react';
import type { GraphNode, NodeTypeInfo, Track } from '../bridge/protocol';
import { useParam } from '../dock/useParam';
import { newGestureId } from '../store/store';
import { stagesLine, stagesPoints, STAGE_SLOT } from './modShapes';
import { fromPosition, toPosition } from './params';

// The Stages envelope as an editable graph (docs/design/sound-nodes.md, ND1, ND3). Each of the four stages has a slot of the
// width that it fills along its Time knob's travel, as the ADSR's do, with a fixed plateau for the hold at Level 3. A corner
// sets its stage's time and level at once. In Decibels the height is on the scale the envelope works on, 96 dB from top to
// bottom, so its falls are straight and its rises bent, as it plays them.

/** Keep the curve and its markers clear of the canvas edges, in px. */
const PAD = 8;

const HINT = 'Drag a corner to change its stage’s time and level; drag the end of the plateau to change the level a held note stays at';

/** What a drag moves: the corner at the end of a stage (0 to 3), or the end of the plateau. */
type Grip = 0 | 1 | 2 | 3 | 'hold';

export function StagesEditor({ track, node, info }: { track: Track; node: GraphNode; info: NodeTypeInfo }) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const timeParams = [param('time1Ms'), param('time2Ms'), param('time3Ms'), param('time4Ms')];
  const times = [
    useParam(track, node, timeParams[0]),
    useParam(track, node, timeParams[1]),
    useParam(track, node, timeParams[2]),
    useParam(track, node, timeParams[3]),
  ];
  const levels = [
    useParam(track, node, param('level1')),
    useParam(track, node, param('level2')),
    useParam(track, node, param('level3')),
    useParam(track, node, param('level4')),
  ];
  const decibels = useParam(track, node, param('curve')).value >= 0.5;

  const [size, setSize] = useState({ width: 0, height: 0 });
  const svg = useRef<SVGSVGElement>(null);
  const drag = useRef<{ grip: Grip; grab: { x: number; y: number } } | null>(null);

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

  const plot = Math.max(1, size.width - 2 * PAD);
  const height = Math.max(1, size.height - 2 * PAD);
  const toX = (fraction: number) => PAD + fraction * plot;
  const toY = (level: number) => PAD + (1 - level) * height;
  const fromY = (y: number) => Math.max(0, Math.min(1, 1 - (y - PAD) / height));

  const heights = levels.map((level) => Math.max(0, Math.min(1, level.value / 100)));
  const points = stagesPoints(times.map((time, i) => toPosition(timeParams[i], time.value)));
  const line = stagesLine(points, heights, decibels);
  const path = `M ${line.map(([x, y]) => `${toX(x)} ${toY(y)}`).join(' L ')}`;
  const fill = `${path} L ${toX(points.ends[3])} ${toY(0)} L ${PAD} ${toY(0)} Z`;
  const grips: Array<{ grip: Grip; x: number; y: number }> = [
    { grip: 'hold', x: toX(points.hold), y: toY(heights[2]) },
    ...points.ends.map((end, i) => ({ grip: i as Grip, x: toX(end), y: toY(heights[i]) })),
  ];

  const position = (e: { clientX: number; clientY: number }) => {
    const rect = svg.current?.getBoundingClientRect();
    return rect ? { x: e.clientX - rect.left, y: e.clientY - rect.top } : { x: 0, y: 0 };
  };

  // The parameters a drag changes, all in one gesture, so the drag is one undo step.
  const editsOf = (grip: Grip) => (grip === 'hold' ? [levels[2]] : [times[grip], levels[grip]]);

  const start = (e: ReactPointerEvent<SVGElement>, grip: Grip, at: { x: number; y: number }) => {
    e.stopPropagation();
    e.preventDefault();
    const pointer = position(e);
    drag.current = { grip, grab: { x: pointer.x - at.x, y: pointer.y - at.y } };
    const gesture = newGestureId();
    editsOf(grip).forEach((edit) => edit.begin(gesture));
    svg.current?.setPointerCapture(e.pointerId);
  };

  const finish = () => {
    const current = drag.current;
    if (!current) return;
    drag.current = null;
    editsOf(current.grip).forEach((edit) => edit.end());
  };

  const move = (e: ReactPointerEvent<SVGSVGElement>) => {
    const current = drag.current;
    if (!current) return;
    const at = position(e);
    const level = fromY(at.y - current.grab.y) * 100;
    if (current.grip === 'hold') {
      levels[2].drag(level);
      return;
    }
    const { grip } = current;
    const from = toX(points.starts[grip]);
    times[grip].drag(fromPosition(timeParams[grip], (at.x - current.grab.x - from) / (STAGE_SLOT * plot)));
    levels[grip].drag(level);
  };

  return (
    <div className="adsr-editor">
      <svg
        ref={svg}
        className="adsr-canvas"
        viewBox={`0 0 ${Math.max(1, size.width)} ${Math.max(1, size.height)}`}
        onPointerMove={move}
        onPointerUp={finish}
        onPointerCancel={finish}
        onLostPointerCapture={finish}
      >
        <title>{decibels ? `${HINT}. The height is 96 dB` : HINT}</title>
        <line x1={PAD} y1={toY(0)} x2={PAD + plot} y2={toY(0)} className="adsr-grid" />
        {[points.ends[0], points.ends[1], points.ends[2], points.hold].map((x, index) => (
          <line key={index} x1={toX(x)} y1={PAD} x2={toX(x)} y2={toY(0)} className="adsr-grid" />
        ))}
        <path d={fill} className="adsr-fill" />
        <path d={path} className="adsr-curve" />
        <circle cx={PAD} cy={toY(heights[3])} r={3} className="adsr-point fixed" />
        {grips.map((at) => (
          <g key={at.grip} className={`adsr-corner ${at.grip === 'hold' ? 'sustain' : 'decay'}`} onPointerDown={(e) => start(e, at.grip, at)}>
            <circle cx={at.x} cy={at.y} r={8} className="adsr-hit" />
            <circle cx={at.x} cy={at.y} r={4} className="adsr-point" />
          </g>
        ))}
      </svg>
    </div>
  );
}
