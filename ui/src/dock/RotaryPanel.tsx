import { formatParam } from '../graph/params';
import { useNodeAnalysis, useNodeDrag } from './analysis';
import { Knob } from './Knob';
import type { PanelProps } from './panels';
import { usePlaneDrag } from './planeDrag';
import { CABINET, DRUM_RADIUS, drumDegrees, HORN_RADIUS, hornDegrees, microphones, rpm } from './rotaryView';
import { Section } from './Section';
import { useParam } from './useParam';

// The Rotary panel (docs/design/sound-nodes.md, ND9): the cabinet from above, its front at the bottom, with the horn and the
// drum turning as they do in the sound and the two microphones before it. A drag moves the microphones: across for how far
// apart they are, down for how far away. Above it the switch every such cabinet has. Speed itself is a knob too, since the mod
// wheel or a lane can hold it anywhere between slow and fast.

const SPEEDS = [
  { name: 'Stop', title: 'Brake: both come to rest facing the front', set: { brake: 1 } },
  { name: 'Slow', title: 'Slow (chorale)', set: { brake: 0, speed: 0 } },
  { name: 'Fast', title: 'Fast (tremolo)', set: { brake: 0, speed: 100 } },
];

export function RotaryPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const edit = useNodeDrag(track.id, node.id, node.params);
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const distance = useParam(track, node, param('distance'));
  const width = useParam(track, node, param('width'));
  const drag = usePlaneDrag({ edit: width, param: param('width'), across: 270 }, { edit: distance, param: param('distance'), across: -300 });
  const meters = useNodeAnalysis(track.id, node.id)?.meters as { horn?: number; drum?: number; hornHz?: number; drumHz?: number } | null | undefined;
  const stopped = value('brake') >= 0.5;
  const chosen = stopped ? 0 : value('speed') <= 0 ? 1 : value('speed') >= 100 ? 2 : -1;
  const [left, right] = microphones(distance.value, width.value);

  const choose = (set: Record<string, number>) => {
    edit.begin(Object.keys(set));
    edit.set(set);
    edit.end();
  };

  return (
    <div className="device-panel rotary-panel response-panel dense-controls">
      <div className="response-main">
        <div className="segmented" role="radiogroup" aria-label="Rotor speed">
          {SPEEDS.map(({ name, title, set }, i) => (
            <button key={name} role="radio" aria-checked={chosen === i} className={chosen === i ? 'active' : ''} title={title} onClick={() => choose(set as Record<string, number>)}>
              {name}
            </button>
          ))}
        </div>
        <div className="response-display" title="Drag across to move the microphones apart, down to move them away (Shift: fine), double-click to reset" {...drag}>
          <svg viewBox="-86 -30 172 116" preserveAspectRatio="xMidYMid meet">
            <rect className="rotary-cabinet" x={-CABINET.side} y={-CABINET.back} width={2 * CABINET.side} height={CABINET.back + CABINET.front} rx={2} />
            <g className="rotary-drum" transform={`rotate(${drumDegrees(meters?.drum ?? 0)})`}>
              <circle r={DRUM_RADIUS} />
              <path d={`M ${-DRUM_RADIUS * 0.8} ${DRUM_RADIUS * 0.6} A ${DRUM_RADIUS} ${DRUM_RADIUS} 0 0 0 ${DRUM_RADIUS * 0.8} ${DRUM_RADIUS * 0.6}`} />
            </g>
            {/* One mouth sounds; the other horn is there for balance. */}
            <g className="rotary-horn" transform={`rotate(${hornDegrees(meters?.horn ?? 0)})`}>
              <path className="rotary-dummy" d={`M -1.5 0 L -4 ${-HORN_RADIUS} L 4 ${-HORN_RADIUS} L 1.5 0 Z`} />
              <path d={`M -1.5 0 L -5.5 ${HORN_RADIUS} L 5.5 ${HORN_RADIUS} L 1.5 0 Z`} />
              <circle r={3} />
            </g>
            <circle className="rotary-mic left" cx={left.x} cy={left.y} r={3.5} />
            <circle className="rotary-mic right" cx={right.x} cy={right.y} r={3.5} />
          </svg>
          <span className="response-label">{`${formatParam(param('distance'), distance.value)} · ${formatParam(param('width'), width.value)}`}</span>
          {meters?.hornHz !== undefined && meters.drumHz !== undefined && (
            <span className="response-label rotary-speeds" title="Turns a minute: horn and drum">{`${rpm(meters.hornHz)} · ${rpm(meters.drumHz)} rpm`}</span>
          )}
        </div>
      </div>
      <div className="partials-sections">
        <Section label="Rotors">
          {knob('speed')}
          {knob('runUp')}
          {knob('horn')}
          {knob('drum')}
        </Section>
        <Section label="Microphones">
          {knob('distance')}
          {knob('width')}
        </Section>
        <Section label="Output">
          {knob('drive')}
          {knob('mix')}
        </Section>
      </div>
    </div>
  );
}
