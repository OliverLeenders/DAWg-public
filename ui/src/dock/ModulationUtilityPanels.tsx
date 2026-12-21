import { IDENTITY, LfoShapeEditor } from '../graph/LfoShapeEditor';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import { OutputChips } from './OutputChips';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The panels of the Random source, the modulation utilities, Voice Info and the Envelope Follower
// (docs/design/voice-instrument-roadmap.md, B1 to B3, B5, B8).
// What a mode doesn't use is dimmed in place (graph/lfo.ts), so nothing moves when the mode changes.

const paramOf = ({ info }: PanelProps) => (id: string) => info.params.find((p) => p.id === id)!;

/** Random: its mode, the rate or synced cycle of the stepped modes, the steps, smoothing and zero position of the output,
    and the seed it repeats from. */
export function RandomPanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);
  const synced = (node.params.sync ?? 0) >= 0.5;

  return (
    <div className="device-panel random-panel">
      <div className="panel-sections">
        <Section label="Mode">
          <ChoiceSlot track={track} node={node} param={param('mode')} />
        </Section>
        <Section label="Timing">
          <SlotToggle track={track} node={node} param={param('sync')} label="Sync" />
          {synced ? (
            <ChoiceSlot track={track} node={node} param={param('cycle')} />
          ) : (
            <Knob track={track} node={node} param={param('rateMs')} />
          )}
        </Section>
        <Section label="Output">
          <ChoiceSlot track={track} node={node} param={param('steps')} />
          <Knob track={track} node={node} param={param('smoothMs')} label="Smooth" />
          <ChoiceSlot track={track} node={node} param={param('zero')} />
        </Section>
        <Section label="Random">
          <div className="osc-fields">
            <ParamField track={track} node={node} param={param('seed')} />
          </div>
          <SlotToggle track={track} node={node} param={param('newPerPlay')} label="New per play" />
        </Section>
      </div>
    </div>
  );
}

/** Math: In scaled, offset and inverted, then combined with B. */
export function MathPanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);

  return (
    <div className="device-panel math-panel">
      <div className="panel-sections">
        <Section label="In">
          <SlotToggle track={track} node={node} param={param('invert')} />
          <Knob track={track} node={node} param={param('scale')} />
          <Knob track={track} node={node} param={param('offset')} />
        </Section>
        <Section label="B">
          <ChoiceSlot track={track} node={node} param={param('combine')} />
        </Section>
      </div>
    </div>
  );
}

/** Curve: the input from -1 to 1 across, the output up the side; a straight line until one is drawn. */
export function CurvePanel({ track, node }: PanelProps) {
  return (
    <div className="device-panel lfo-panel">
      <div className="panel-main">
        <LfoShapeEditor track={track} node={node} polarity={false} fallback={IDENTITY} diagonal />
      </div>
    </div>
  );
}

/** Quantise: steps per unit, or the keys of a scale for a pitch signal. */
export function QuantisePanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);

  return (
    <div className="device-panel quantise-panel">
      <div className="panel-sections">
        <Section label="Mode">
          <ChoiceSlot track={track} node={node} param={param('mode')} />
          <div className="osc-fields">
            <ParamField track={track} node={node} param={param('steps')} />
          </div>
        </Section>
        <Section label="Scale">
          <ChoiceSlot track={track} node={node} param={param('root')} />
          <ChoiceSlot track={track} node={node} param={param('scale')} />
        </Section>
      </div>
    </div>
  );
}

/** Slew: how long a whole swing up and down takes. */
export function SlewPanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);

  return (
    <div className="device-panel slew-panel">
      <div className="panel-sections">
        <Section label="Times">
          <Knob track={track} node={node} param={param('riseMs')} />
          <Knob track={track} node={node} param={param('fallMs')} />
        </Section>
      </div>
    </div>
  );
}

/** Voice Info: its three outputs to drag onto knobs, their range, and how many notes the round robin counts. */
export function VoiceInfoPanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);

  return (
    <div className="device-panel voice-info-panel">
      <div className="panel-sections">
        <Section label="Outputs">
          <OutputChips track={track} node={node} />
        </Section>
        <Section label="Range">
          <ChoiceSlot track={track} node={node} param={param('range')} />
          <div className="osc-fields">
            <ParamField track={track} node={node} param={param('cycle')} />
          </div>
        </Section>
      </div>
    </div>
  );
}

/** Envelope Follower: how fast it follows its input's level up and down, and the gain on that level. Its In is wired
    in the graph; the header's Sidechain picks a track whose key send it follows as well, the louder of the two. */
export function FollowerPanel(props: PanelProps) {
  const { track, node } = props;
  const param = paramOf(props);

  return (
    <div className="device-panel follower-panel">
      <div className="panel-sections">
        <Section label="Follow">
          <Knob track={track} node={node} param={param('attackMs')} />
          <Knob track={track} node={node} param={param('releaseMs')} />
          <Knob track={track} node={node} param={param('gainDb')} />
        </Section>
      </div>
    </div>
  );
}
