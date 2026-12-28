import type { ResponseCurve } from '../bridge/protocol';
import { freqToX, MAX_FREQ, MIN_FREQ } from './panelDraw';
import { partialStems } from './partialStems';
import { usePlaneDrag, type DragAxis } from './planeDrag';

const GRID = [50, 100, 200, 500, 1000, 2000, 5000, 10000];

/** The semitones a drag across the whole picture moves, so that a partial stays under the pointer. */
export const SEMITONES_ACROSS = 12 * Math.log2(MAX_FREQ / MIN_FREQ);

/**
 * The partials of something that rings (Resonators, String; docs/design/sound-nodes.md, ND4, ND6), which the engine works
 * out as it does for the sound: each a line at its frequency, as tall as it is loud when struck. The bright part is what is
 * left of it a second later. A drag changes two parameters, as on the other responses.
 */
export function PartialsDisplay({ partials, label, x, y, title }: { partials: ResponseCurve | null; label: string; x: DragAxis; y: DragAxis; title: string }) {
  const handlers = usePlaneDrag(x, y);
  return (
    <div className="response-display" title={title} {...handlers}>
      <svg viewBox="0 0 100 100" preserveAspectRatio="none">
        {GRID.map((f) => {
          const at = freqToX(f, 100);
          return <line key={f} x1={at} x2={at} y1={0} y2={100} className="response-grid" />;
        })}
        {partials &&
          partialStems(partials).map(({ x: at, struck, later }, i) => (
            <g key={i}>
              <line x1={at} x2={at} y1={100 - struck} y2={100} className="partial-struck" />
              {later > 0 && <line x1={at} x2={at} y1={100 - later} y2={100} className="partial-later" />}
            </g>
          ))}
      </svg>
      <span className="response-label">{label}</span>
    </div>
  );
}
