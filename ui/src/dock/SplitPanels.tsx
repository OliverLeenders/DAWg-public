import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { BAND_NAMES, bandCount, bandLevel, isLeftRight, orderCrossovers, playedCrossovers } from '../graph/splits';
import { ownerOf } from '../graph/voice';
import { MidiLearnable } from '../components/MidiLearn';
import { dispatch } from '../store/store';
import { Segmented, TrackSwitch } from '../ui/controls';
import { useGrip } from './Grip';
import { freqToX } from './panelDraw';
import { ParamChoice } from './ParamButtons';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { EDGE, EdgeSwing, SpectrumEdge } from './SpectrumEdge';
import { useParam } from './useParam';
import { logFrequencies } from './voiceFilters';

// The split nodes' panels (docs/design/split-nodes.md, section 6). Their band count and stereo mode change the node's
// ports, so they are commands of their own rather than parameters; they used to be set only in the inspector, which no
// longer shows a device's settings.

/** The graph scope a nested node's commands need: the component or voice graph that holds it. */
function scopeOf(track: Track, node: GraphNode): { voiceNodeId?: number } {
  const owner = ownerOf(track, node.id);
  return owner ? { voiceNodeId: owner.id } : {};
}

const FREQUENCIES = logFrequencies(200);
const GRID = [50, 100, 200, 500, 1000, 2000, 5000, 10000];
const TOP_DB = 6;
const FLOOR_DB = -36;
const toY = (db: number) => ((TOP_DB - Math.max(FLOOR_DB, db)) / (TOP_DB - FLOOR_DB)) * 100;
const percent = (share: number) => `${share * 100}%`;

/** A crossover, which pushes the others along when it is dragged past them (SP2), all in one undo step. */
function useCrossover(track: Track, node: GraphNode, params: ParamDescriptor[], count: number, index: number) {
  const values = params.slice(0, count - 1).map((p) => node.params[p.id] ?? p.default);
  const ordered = (value: number) => orderCrossovers(values, index, value);
  return useGrip(track, node, params[index], {
    ...EDGE,
    snap: (value) => ordered(value)[index],
    along: (value, gesture) =>
      ordered(value).forEach((other, i) => {
        if (i !== index && Math.abs(other - values[i]) > 1e-6)
          dispatch({ command: 'setNodeParam', args: { trackId: track.id, nodeId: node.id, param: params[i].id, value: other } }, gesture);
      }),
  });
}

/** The Band Split's: each band's response in its port's colour, with its name and a solo button, and the crossovers as lines to
    drag. */
export function BandSplitPanel({ track, node, info }: PanelProps) {
  const count = bandCount(node);
  const names = BAND_NAMES[count] ?? BAND_NAMES[3];
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const params = [1, 2, 3].map((i) => param(`crossover${i}`));
  const crossovers = [
    useCrossover(track, node, params, count, 0),
    useCrossover(track, node, params, count, 1),
    useCrossover(track, node, params, count, 2),
  ].slice(0, count - 1);
  const solo = useParam(track, node, param('solo'));
  const soloed = Math.round(solo.value);
  const played = playedCrossovers(crossovers.map((grip) => grip.value));
  const edges = [0, ...played.map((hz) => freqToX(hz, 1)), 1];

  return (
    <div className="device-panel band-split-panel dense-controls">
      <div className="shaper-header">
        <Segmented
          label="How many bands"
          value={count}
          onChange={(bands) => dispatch({ command: 'setBandCount', args: { trackId: track.id, ...scopeOf(track, node), nodeId: node.id, bands } })}
          options={[2, 3, 4].map((bands) => ({ value: bands, label: `${bands} bands` }))}
        />
        <ParamChoice track={track} node={node} param={param('phase')} label="Phase: Linear keeps the bands in step with each other, for some latency" />
      </div>
      <div className="band-graph spectrum-graph">
        <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="Bands">
          {GRID.map((hz) => (
            <line key={hz} x1={freqToX(hz, 100)} x2={freqToX(hz, 100)} y1={0} y2={100} className="response-grid" />
          ))}
          <line x1={0} x2={100} y1={toY(0)} y2={toY(0)} className="response-zero" />
          {names.map((name, band) => {
            const path = FREQUENCIES.map((hz, i) => `${i ? 'L' : 'M'}${freqToX(hz, 100).toFixed(2)} ${toY(bandLevel(played, band, hz)).toFixed(2)}`).join('');
            return (
              <g key={name} className={`tone-band-${band} ${soloed > 0 && soloed <= count && soloed !== band + 1 ? 'silent' : ''}`}>
                <path d={`${path}L100 100L0 100Z`} className="band-fill" />
                <path d={path} className="band-curve" />
              </g>
            );
          })}
        </svg>
        {crossovers.map((grip) => (
          <EdgeSwing key={grip.param.id} grip={grip} />
        ))}
        {names.map((name, band) => (
          <div key={name} className="band-name" style={{ left: percent(edges[band]), width: percent(edges[band + 1] - edges[band]) }}>
            <MidiLearnable target={{ trackId: track.id, nodeId: node.id, param: 'solo' }} contents>
              <TrackSwitch
                kind="solo"
                on={soloed === band + 1}
                title={`Solo ${name}: only this band plays, to hear it while setting the crossovers`}
                onClick={() => solo.set(soloed === band + 1 ? 0 : band + 1)}
              >
                S
              </TrackSwitch>
            </MidiLearnable>
            <span>{name}</span>
          </div>
        ))}
        {crossovers.map((grip) => (
          <SpectrumEdge key={grip.param.id} grip={grip} leftwards={freqToX(grip.value, 1) > 0.7} />
        ))}
      </div>
    </div>
  );
}

export function StereoSplitPanel({ track, node }: PanelProps) {
  return (
    <div className="device-panel stereo-split-panel">
      <div className="panel-sections">
        <Section label="Channels">
          <div className="knob">
            <Segmented
              label="Mode"
              value={isLeftRight(node) ? 'leftRight' : 'midSide'}
              onChange={(mode) => dispatch({ command: 'setStereoMode', args: { trackId: track.id, ...scopeOf(track, node), nodeId: node.id, mode } })}
              options={[
                { value: 'midSide' as const, label: 'Mid/side' },
                { value: 'leftRight' as const, label: 'Left/right' },
              ]}
            />
            <span className="knob-label">Mode</span>
          </div>
        </Section>
      </div>
    </div>
  );
}
