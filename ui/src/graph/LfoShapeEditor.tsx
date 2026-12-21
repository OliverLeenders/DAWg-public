import { Minus, Plus } from 'lucide-react';
import { TICKS_PER_BEAT, type CurvePoint, type GraphNode, type Track } from '../bridge/protocol';
import { dispatch } from '../store/store';
import { Button } from '../ui/controls';
import { CURVE_HINT, CurveEditor } from './CurveEditor';

const cycle = TICKS_PER_BEAT;

/**
 * Sine: four free segments through 0, 1, 0, -1 and 0, each bent as close to a quarter sine as one shared control
 * point allows (within 1.3 %). The same curve as lfoSineShape in engine/include/dawg/Modulation.h, which an LFO with
 * no shape plays.
 */
export const SINE: CurvePoint[] = [
  [0, 0, 3, 0, 0.6005, 0.984],
  [cycle / 4, 1, 3, 0, 0.3995, 0.016],
  [cycle / 2, 0, 3, 0, 0.6005, 0.984],
  [(cycle * 3) / 4, -1, 3, 0, 0.3995, 0.016],
  [cycle, 0, 0, 0],
];

const presets: Record<string, CurvePoint[]> = {
  Sine: SINE,
  Triangle: [[0, 0, 0, 0], [Math.round(cycle * 0.25), 1, 0, 0], [Math.round(cycle * 0.75), -1, 0, 0], [cycle, 0, 0, 0]],
  Saw: [[0, -1, 0, 0], [cycle, 1, 0, 0]],
  Ramp: [[0, 1, 0, 0], [cycle, -1, 0, 0]],
  Square: [[0, 1, 1, 0], [Math.round(cycle * 0.5), -1, 1, 0], [cycle, 1, 0, 0]],
};

/** A straight line from -1 to 1: the Curve utility's identity, which it plays with no curve drawn. */
export const IDENTITY: CurvePoint[] = presets.Saw;

const pointsOf = (node: GraphNode, fallback: CurvePoint[]): CurvePoint[] =>
  node.modulationShape && node.modulationShape.length > 0 ? node.modulationShape : fallback;

/** Polarity positions: negative (top), bipolar (middle), positive (bottom). */
const zeroTitles = ['Negative polarity (zero at the top)', 'Bipolar polarity (zero in the middle)', 'Positive polarity (zero at the bottom)'];
function BipolarIcon() {
  return (
    <span className="lfo-bipolar-icon">
      <Plus size={9} />
      <Minus size={9} />
    </span>
  );
}
const zeroIcons = [Minus, BipolarIcon, Plus];

const zeroOf = (node: GraphNode) =>
  Math.max(0, Math.min(2, Math.round(node.params.zero ?? 1)));

/**
 * One cycle's curve with its presets: an LFO's shape, with its zero position, an oscillator's drawn cycle
 * (docs/design/voice-instrument-roadmap.md, A7) or a Curve utility's remapping (B3), which have none (`polarity`
 * false). `fallback` is what the node plays with no curve: the sine, or the Curve's straight line. The curve itself is
 * the shared CurveEditor.
 */
export function LfoShapeEditor({
  track,
  node,
  polarity = true,
  fallback = SINE,
  diagonal = false,
  sustain,
}: {
  track: Track;
  node: GraphNode;
  polarity?: boolean;
  fallback?: CurvePoint[];
  /** The neutral line is output = input (the Curve utility's remapping), rather than zero. */
  diagonal?: boolean;
  /** An LFO's sustain point in Envelope mode (voice-instrument-roadmap.md, B6), 0..1 across, marked by a line. */
  sustain?: number;
}) {
  const zero = polarity ? zeroOf(node) : 1;
  const commit = (points: CurvePoint[], gesture?: string) =>
    dispatch({ command: 'setModulationShape', args: { trackId: track.id, nodeId: node.id, points } }, gesture);

  return (
    <div className="lfo-shape">
      <div className="lfo-shape-header">
        <span>Shape</span>
        <div className="lfo-presets">
          {Object.entries(presets).map(([name, preset]) => (
            <Button key={name} onClick={() => commit(preset.map((p) => [...p] as CurvePoint))}>
              {name}
            </Button>
          ))}
        </div>
      </div>
      {polarity && (
        <div className="lfo-zero-row">
          <span>Zero</span>
          <div className="lfo-zero-options" role="group" aria-label="Zero position">
            {zeroIcons.map((Icon, position) => (
              <button
                key={position}
                type="button"
                className={zero === position ? 'active' : ''}
                title={zeroTitles[position]}
                aria-label={zeroTitles[position]}
                onClick={() =>
                  dispatch({
                    command: 'setNodeParam',
                    args: { trackId: track.id, nodeId: node.id, param: 'zero', value: position },
                  })
                }
              >
                <Icon size={13} />
              </button>
            ))}
          </div>
        </div>
      )}
      <CurveEditor
        className="lfo-shape-canvas"
        points={pointsOf(node, fallback)}
        sync={[node.id, node.modulationShape]}
        onCommit={commit}
        diagonal={diagonal}
        background={(mapping, size) => {
          const zeroY = mapping.toY(zero === 0 ? 1 : zero === 2 ? -1 : 0);
          const across = (fraction: number, className: string, title?: string) => (
            <line
              key={`${className}-${fraction}`}
              x1={mapping.toX(fraction * cycle)}
              y1={0}
              x2={mapping.toX(fraction * cycle)}
              y2={size.height}
              className={className}
            >
              {title && <title>{title}</title>}
            </line>
          );
          return (
            <>
              {diagonal ? (
                <line x1={mapping.toX(0)} y1={mapping.toY(-1)} x2={mapping.toX(cycle)} y2={mapping.toY(1)} className="lfo-zero" />
              ) : (
                <line x1={0} y1={zeroY} x2={size.width} y2={zeroY} className="lfo-zero" />
              )}
              {[0.25, 0.5, 0.75].map((fraction) => across(fraction, 'lfo-grid'))}
              {sustain !== undefined && across(sustain, 'lfo-sustain', 'Sustain point')}
            </>
          );
        }}
      />
      <div className="lfo-shape-hint" title={CURVE_HINT}>
        {CURVE_HINT}
      </div>
    </div>
  );
}
