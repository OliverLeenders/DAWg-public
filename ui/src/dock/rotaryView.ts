// Where things are in the Rotary's picture (docs/design/sound-nodes.md, ND9): the cabinet from above with its front at the
// bottom, in centimetres from the axis, except that the microphones' distance is drawn shorter the farther away they are.

/** The cabinet's back wall and sides, as far as the engine has them from the axis, and the radius of what turns in it. */
export const CABINET = { back: 26, front: 26, side: 37 };
export const HORN_RADIUS = 19;
export const DRUM_RADIUS = 15;

/** The distances the parameter has, and how far from the axis they are drawn. */
const NEAREST = { cm: 30, drawn: 38 };
const FARTHEST = { cm: 200, drawn: 80 };

/** How the picture turns a rotor at `turns` from the front (0 to 1), in degrees. The drum goes the other way round. */
export const hornDegrees = (turns: number) => turns * 360;
export const drumDegrees = (turns: number) => -turns * 360;

/** The two microphones, the left one on the left of whoever stands in front of the cabinet. */
export function microphones(distanceCm: number, widthDegrees: number): [{ x: number; y: number }, { x: number; y: number }] {
  const share = Math.log(distanceCm / NEAREST.cm) / Math.log(FARTHEST.cm / NEAREST.cm);
  const radius = NEAREST.drawn + Math.min(1, Math.max(0, share)) * (FARTHEST.drawn - NEAREST.drawn);
  const angle = (widthDegrees / 360) * Math.PI;
  const x = radius * Math.sin(angle);
  const y = radius * Math.cos(angle);
  return [
    { x: -x, y },
    { x, y },
  ];
}

/** The parameters that put a microphone where it is drawn at `x`, `y`: the way back from microphones(), for the right one. */
export function microphoneAt(x: number, y: number): { distance: number; width: number } {
  const share = (Math.hypot(x, y) - NEAREST.drawn) / (FARTHEST.drawn - NEAREST.drawn);
  return {
    distance: NEAREST.cm * Math.pow(FARTHEST.cm / NEAREST.cm, Math.min(1, Math.max(0, share))),
    width: (Math.min(Math.PI / 2, Math.max(0, Math.atan2(x, y))) / Math.PI) * 360,
  };
}

/** The part of the plane the picture shows, and where a place in it is as shares of its width and height. */
export const VIEW = { x: -86, y: -30, width: 172, height: 116 };
export const inView = ({ x, y }: { x: number; y: number }) => ({ across: (x - VIEW.x) / VIEW.width, down: (y - VIEW.y) / VIEW.height });

/** What a rotor's speed reads as. */
export const rpm = (hz: number) => `${Math.round(hz * 60)}`;
