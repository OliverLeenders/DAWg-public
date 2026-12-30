import { formatParam } from '../graph/params';
import { Knob } from './Knob';
import type { PanelProps } from './panels';
import { BLACK_KEYS, place, REACH, shiftedNotes, totalShift } from './pitchShifterView';
import { usePlaneDrag } from './planeDrag';
import { Section } from './Section';
import { useParam } from './useParam';

// The Pitch Shifter's panel (docs/design/sound-nodes.md, ND19): four octaves of keys with the note that comes in at the middle, and
// a line where each side's goes, followed by shorter ones for what the Feedback sends round. A drag across is Shift, in whole
// semitones; up is Feedback.

export function PitchShifterPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const shift = useParam(track, node, param('shift'));
  const feedback = useParam(track, node, param('feedback'));
  const bend = useParam(track, node, param('bend')).value;
  const fine = useParam(track, node, param('fine')).value;
  const spread = useParam(track, node, param('spread')).value;
  const drag = usePlaneDrag(
    { edit: shift, param: param('shift'), across: 2 * REACH, whole: true },
    { edit: feedback, param: param('feedback'), across: 100 },
  );
  const notes = (cents: number, className: string) =>
    shiftedNotes(totalShift(shift.value, bend, fine + cents), feedback.value).map(({ x, height }, i) => (
      <line key={`${className}-${i}`} className={className} x1={x} x2={x} y1={100 - height} y2={100} />
    ));

  return (
    <div className="device-panel shifter-panel response-panel dense-controls">
      <div className="response-main">
        <div
          className="response-display"
          title="Where a note at the middle goes, two octaves either way. Drag across for Shift, up for Feedback (Shift key: fine), double-click to reset"
          {...drag}
        >
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="Where a note goes">
            {BLACK_KEYS.map((x) => (
              <rect key={x} className="shifter-key" x={x - 50 / (2 * REACH)} width={100 / (2 * REACH)} y={0} height={100} />
            ))}
            {[-12, 12].map((octave) => (
              <line key={octave} className="shifter-octave" x1={place(octave)} x2={place(octave)} y1={0} y2={100} />
            ))}
            <line className="shifter-before" x1={50} x2={50} y1={0} y2={100} />
            {spread > 0 && notes(-spread, 'shifter-after right')}
            {notes(spread, 'shifter-after')}
          </svg>
          <span className="response-label">
            {formatParam(param('bend'), totalShift(shift.value, bend, fine))}
            {spread > 0 && ` ± ${formatParam(param('spread'), spread)}`}
          </span>
        </div>
      </div>
      <div className="partials-sections">
        <Section label="Pitch">
          {knob('shift')}
          {knob('bend')}
          {knob('fine')}
          {knob('spread')}
        </Section>
        <Section label="Pieces">{knob('sizeMs')}</Section>
        <Section label="Echo">
          {knob('delayMs')}
          {knob('feedback')}
        </Section>
        <Section label="Output">{knob('mix')}</Section>
      </div>
    </div>
  );
}
