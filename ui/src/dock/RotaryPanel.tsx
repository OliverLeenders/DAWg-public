import { useNodeAnalysis, useNodeDrag } from './analysis';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import type { PanelProps } from './panels';
import { usePictureDrag, type PictureMove } from './planeDrag';
import { Plane, PlanePoint } from './PlanePoint';
import { CABINET, DRUM_RADIUS, drumDegrees, HORN_RADIUS, hornDegrees, inView, microphoneAt, microphones, rpm, VIEW } from './rotaryView';

// The Rotary panel (docs/design/sound-nodes.md, ND9), left to right as the sound goes: Drive; the cabinet from above, its front
// at the bottom, with the horn and the drum turning as they do in the sound and the two microphones before it; what turns the
// rotors; and Mix. The microphones are dragged to where they stand, either of them, and the other goes with it. Over the
// picture is the switch every such cabinet has. Speed itself is a fader too, since the mod wheel or a lane can hold it anywhere
// between slow and fast.

const SPEEDS = [
  { name: 'Stop', title: 'Brake: both come to rest facing the front', set: { brake: 1 } },
  { name: 'Slow', title: 'Slow (chorale)', set: { brake: 0, speed: 0 } },
  { name: 'Fast', title: 'Fast (tremolo)', set: { brake: 0, speed: 100 } },
];

const PERCENT: Travel = { ...FADER, snap: Math.round };
/** The microphones' parameters by themselves: in the picture the two go together. */
const MICROPHONE: Travel = { axis: 'x', pixels: () => 200 };

/** The microphone on the side that was pressed goes with the pointer. */
const move: PictureMove = ([distance, width], [right, down], picture, [pressed]) => {
  const scale = VIEW.width / Math.max(1, picture.width);
  const side = pressed < picture.width / 2 ? -1 : 1;
  const from = microphones(distance, width)[1];
  const to = microphoneAt(from.x + side * right * scale, from.y + down * scale);
  return [to.distance, to.width];
};

export function RotaryPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const useParamGrip = (id: string, travel: Travel) => useGrip(track, node, param(id), travel);
  const edit = useNodeDrag(track.id, node.id, node.params);
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const drive = useParamGrip('drive', FADER);
  const distance = useParamGrip('distance', MICROPHONE);
  const width = useParamGrip('width', MICROPHONE);
  const speed = useParamGrip('speed', PERCENT);
  const runUp = useParamGrip('runUp', FADER);
  const horn = useParamGrip('horn', PERCENT);
  const drum = useParamGrip('drum', PERCENT);
  const mix = useParamGrip('mix', FADER);
  const handlers = usePictureDrag({ edit: distance.edit, param: distance.param, whole: true }, { edit: width.edit, param: width.param, whole: true }, move);
  const meters = useNodeAnalysis(track.id, node.id)?.meters as { horn?: number; drum?: number; hornHz?: number; drumHz?: number } | null | undefined;
  const stopped = value('brake') >= 0.5;
  const chosen = stopped ? 0 : value('speed') <= 0 ? 1 : value('speed') >= 100 ? 2 : -1;
  const [left, right] = microphones(distance.value, width.value);
  const { across, down } = inView(right);
  // Where modulation has the microphones now.
  const moving = distance.swing?.now !== undefined || width.swing?.now !== undefined;
  const ghosts = moving ? microphones(distance.swing?.now ?? distance.value, width.swing?.now ?? width.value) : [];

  const choose = (set: Record<string, number>) => {
    edit.begin(Object.keys(set));
    edit.set(set);
    edit.end();
  };

  return (
    <div className="device-panel rotary-panel response-panel picture-panel dense-controls">
      <Fader grip={drive} name="Drive" />
      <div className="response-main">
        <div className="shaper-header">
          <div className="segmented" role="radiogroup" aria-label="Rotor speed">
            {SPEEDS.map(({ name, title, set }, i) => (
              <button key={name} role="radio" aria-checked={chosen === i} className={chosen === i ? 'active' : ''} title={title} onClick={() => choose(set as Record<string, number>)}>
                {name}
              </button>
            ))}
          </div>
        </div>
        <div className="response-display">
          <Plane className="rotary-scene" title="Drag the microphones to where they stand (Shift: fine), double-click to reset" handlers={handlers}>
            {(held) => (
              <>
                <svg viewBox={`${VIEW.x} ${VIEW.y} ${VIEW.width} ${VIEW.height}`}>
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
                  <circle className="rotary-mic" cx={left.x} cy={left.y} r={3.5} />
                  {ghosts.map(({ x, y }, i) => (
                    <circle key={i} className="rotary-ghost" cx={x} cy={y} r={2} />
                  ))}
                </svg>
                <PlanePoint
                  x={{ grip: distance, name: 'Distance' }}
                  y={{ grip: width, name: 'Width' }}
                  style={{ left: `${across * 100}%`, top: `${down * 100}%` }}
                  side={down > 0.6 ? 'above-left' : across > 0.8 ? 'below-left' : 'below-right'}
                  held={held}
                />
              </>
            )}
          </Plane>
          {meters?.hornHz !== undefined && meters.drumHz !== undefined && (
            <span className="response-label rotary-speeds" title="Turns a minute: horn and drum">{`${rpm(meters.hornHz)} · ${rpm(meters.drumHz)} rpm`}</span>
          )}
        </div>
      </div>
      <Fader grip={speed} name="Speed" />
      <Fader grip={runUp} name="Run-up" />
      <Fader grip={horn} name="Horn" />
      <Fader grip={drum} name="Drum" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
