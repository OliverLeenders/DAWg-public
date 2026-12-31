import { CurvePoint } from './CurvePoint';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type GripState, type Travel } from './Grip';
import type { PanelProps } from './panels';
import { BLACK_KEYS, place, REACH, shiftedNotes, totalShift } from './pitchShifterView';
import { inPlane, SwingAcross } from './PlanePoint';
import { SPREAD, WidthColumn } from './WidthColumn';

// The Pitch Shifter's panel (docs/design/sound-nodes.md, ND19): four octaves of keys with the note that comes in at the middle, and
// a line where each side's goes, followed by shorter ones for what the Feedback sends round. The line has two points: its top
// moves it in whole semitones (Shift), and its middle smoothly (Bend); Fine is a point along the foot. Beside the picture are how
// far Spread parts the sides, and faders for the rest.

/** Across the keys, which are as many as the parameters reach. */
const KEYS: Travel = { axis: 'x', pixels: (held) => held.closest('.response-display')!.getBoundingClientRect().width };
const BEND: Travel = { ...KEYS, snap: (semitones) => Math.round(semitones * 100) / 100 };
const FINE = edgeTravel('foot', Math.round);
const TIME: Travel = { ...FADER, snap: Math.round };

/** How far down the picture the line's two points are. */
const SHIFT_AT = 0;
const BEND_AT = 0.45;

export function PitchShifterPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const useParamGrip = (id: string, travel: Travel) => useGrip(track, node, param(id), travel);
  const shift = useParamGrip('shift', KEYS);
  const bend = useParamGrip('bend', BEND);
  const fine = useParamGrip('fine', FINE);
  const spread = useParamGrip('spread', SPREAD);
  const size = useParamGrip('sizeMs', TIME);
  const delay = useParamGrip('delayMs', TIME);
  const feedback = useParamGrip('feedback', FADER);
  const mix = useParamGrip('mix', FADER);
  const notes = (cents: number, className: string) =>
    shiftedNotes(totalShift(shift.value, bend.value, fine.value + cents), feedback.value).map(({ x, height }, i) => (
      <line key={`${className}-${i}`} className={className} x1={x} x2={x} y1={100 - height} y2={100} />
    ));
  // Both points stand on the line, wherever the two of them and Fine put it.
  const across = place(totalShift(shift.value, bend.value, fine.value)) / 100;
  const points: { grip: GripState; name: string; down: number; line: (value: number) => number }[] = [
    { grip: shift, name: 'Shift', down: SHIFT_AT, line: (value) => totalShift(value, bend.value, fine.value) },
    { grip: bend, name: 'Bend', down: BEND_AT, line: (value) => totalShift(shift.value, value, fine.value) },
  ];

  return (
    <div className="device-panel shifter-panel response-panel picture-panel dense-controls">
      <div className="response-main">
        <div className="response-display edged" title="Where a note at the middle goes, two octaves either way">
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="Where a note goes">
            {BLACK_KEYS.map((x) => (
              <rect key={x} className="shifter-key" x={x - 50 / (2 * REACH)} width={100 / (2 * REACH)} y={0} height={100} />
            ))}
            {[-12, 12].map((octave) => (
              <line key={octave} className="shifter-octave" x1={place(octave)} x2={place(octave)} y1={0} y2={100} />
            ))}
            <line className="shifter-before" x1={50} x2={50} y1={0} y2={100} />
            {spread.value > 0 && notes(-spread.value, 'shifter-after right')}
            {notes(spread.value, 'shifter-after')}
          </svg>
          {points.map(({ grip, down, line }) => (
            <SwingAcross key={grip.param.id} grip={grip} across={(value) => place(line(value)) / 100} down={down} />
          ))}
          <EdgePoint grip={fine} name="Fine" edge="foot" />
          {points.map(({ grip, name, down }) => (
            <CurvePoint key={name} grip={grip} name={name} style={inPlane(across, down)} side={across > 0.6 ? 'left' : 'right'} />
          ))}
        </div>
      </div>
      <WidthColumn grip={spread} name="Spread" />
      <Fader grip={size} name="Size" />
      <Fader grip={delay} name="Delay" />
      <Fader grip={feedback} name="Feedback" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
