import { toPosition } from '../graph/params';
import { GripWord, useGripPair, type GripState, type Travel } from './Grip';
import { Knob } from './Knob';
import { fanVoices } from './oscillatorView';
import { MOD_DROP_ATTRIBUTE } from './sourceDrop';

/** The room around the outermost voices, in pixels. */
const EDGE = 7;
const round = (value: number) => Math.round(value);

/** Detune and Spread open from the middle, so a voice is pulled outwards on either side of it. */
export const FAN_DETUNE: Travel = { axis: 'y', pixels: (held) => held.getBoundingClientRect().height / 2 - EDGE, mirrored: true, snap: round };
export const FAN_SPREAD: Travel = { axis: 'x', pixels: (held) => held.getBoundingClientRect().width / 2 - EDGE, mirrored: true, snap: round };

const ONE_VOICE = 'For two voices or more';

/** A share from -1 to 1 as a place along the picture. */
const along = (share: number) => `calc(50% + ${share} * (50% - ${EDGE}px))`;

/** The unison voices, each a dot: across the stereo field by Spread, up and down in pitch by Detune. Dragged, it opens both. */
export function UnisonFan({ detune, spread, voices }: { detune: GripState; spread: GripState; voices: number }) {
  const single = voices < 2;
  const pair = useGripPair(spread, detune);
  const share = (grip: GripState, value: number) => toPosition(grip.param, value);
  const idle = single ? ONE_VOICE : undefined;
  const [up, across] = [detune.swing, spread.swing];
  return (
    <div className="unison-fan">
      <div
        className={`fan-graph ${single ? 'single' : ''} ${detune.link.classes}`}
        inert={single}
        title={idle ?? 'The unison voices: drag up and down for Detune, sideways for Spread (Shift: fine), double-click to reset'}
        {...detune.link.drop}
        {...(detune.link.accepts ? { [MOD_DROP_ATTRIBUTE]: '' } : {})}
        {...pair}
      >
        <span className="fan-middle" />
        <span className="fan-side left">L</span>
        <span className="fan-side right">R</span>
        {!single &&
          up &&
          [1, -1].map((way) => (
            <span
              key={way}
              className="grip-swing"
              style={{ [way > 0 ? 'bottom' : 'top']: along(share(detune, up.low)), height: `calc(${share(detune, up.high) - share(detune, up.low)} * (50% - ${EDGE}px))` }}
            />
          ))}
        {!single &&
          across &&
          [1, -1].map((way) => (
            <span
              key={way}
              className="grip-swing fan-across"
              style={{ [way > 0 ? 'left' : 'right']: along(share(spread, across.low)), width: `calc(${share(spread, across.high) - share(spread, across.low)} * (50% - ${EDGE}px))` }}
            />
          ))}
        {fanVoices(voices, share(detune, up?.now ?? detune.value), share(spread, across?.now ?? spread.value)).map((voice, i) => (
          <span key={i} className="fan-voice" style={{ left: along(voice.pan), top: along(-voice.pitch) }} />
        ))}
      </div>
      <div className="fan-words">
        <GripWord grip={detune} name="Detune" idle={idle} />
        <GripWord grip={spread} name="Spread" idle={idle} />
      </div>
    </div>
  );
}

/** How many voices, in the row with their names. */
export function VoiceCount(props: Parameters<typeof Knob>[0]) {
  return (
    <div className="fan-count">
      <Knob {...props} label="Voices" />
    </div>
  );
}
