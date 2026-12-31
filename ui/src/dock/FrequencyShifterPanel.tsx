import type { ParamDescriptor } from '../bridge/protocol';
import { CurvePoint } from './CurvePoint';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import type { PanelProps } from './panels';
import { inPlane, SwingAcross } from './PlanePoint';
import { HELD_TOP, heldAt, NOTE_HZ, overtones, TOP_HZ, type Overtone } from './shifterView';
import { SPREAD, WidthColumn } from './WidthColumn';

// The Frequency Shifter's panel (docs/design/modern-bass.md, MB7): the overtones of a note as faint lines, and over them where
// the shift puts each, the two sides in two colours once Spread parts them. Shift is a point on the overtone at the middle, which
// follows the pointer along the frequency axis, and Fine one along the foot. Beside the picture are how far Spread parts the
// sides, Feedback and Mix.

/** Along the picture's frequency axis, which shows only a part of the shifts there are. */
const alongHertz = ({ min, max }: ParamDescriptor): Travel => ({
  axis: 'x',
  pixels: (held) => (held.closest('.response-display')!.getBoundingClientRect().width * (max - min)) / TOP_HZ,
});
const FINE = edgeTravel('foot', (hz) => Math.round(hz * 100) / 100);

const lines = (stems: Overtone[], className: string) =>
  stems.map(({ x, height }, i) => <line key={`${className}-${i}`} className={className} x1={x} x2={x} y1={100 - height} y2={100} />);

export function FrequencyShifterPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const shift = useGrip(track, node, param('shift'), alongHertz(param('shift')));
  const fine = useGrip(track, node, param('fine'), FINE);
  const spread = useGrip(track, node, param('spread'), SPREAD);
  const feedback = useGrip(track, node, param('feedback'), FADER);
  const mix = useGrip(track, node, param('mix'), FADER);
  const centre = shift.value + fine.value;
  const across = (hz: number) => heldAt(hz + fine.value);

  return (
    <div className="device-panel shifter-panel response-panel picture-panel dense-controls">
      <div className="response-main">
        <div className="response-display edged" title={`A ${NOTE_HZ} Hz note's overtones, and where they go`}>
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="Where the overtones of a note go">
            {lines(overtones(0), 'shifter-before')}
            {spread.value > 0 && lines(overtones(centre - spread.value), 'shifter-after right')}
            {lines(overtones(centre + spread.value), 'shifter-after')}
          </svg>
          <SwingAcross grip={shift} across={across} down={HELD_TOP} />
          <EdgePoint grip={fine} name="Fine" edge="foot" />
          <CurvePoint grip={shift} name="Shift" style={inPlane(across(shift.value), HELD_TOP)} side={across(shift.value) > 0.6 ? 'left' : 'right'} />
        </div>
      </div>
      <WidthColumn grip={spread} name="Spread" />
      <Fader grip={feedback} name="Feedback" />
      <Fader grip={mix} name="Mix" />
    </div>
  );
}
