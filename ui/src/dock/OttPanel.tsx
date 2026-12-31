import { useLayoutEffect } from 'react';
import { readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { toPosition } from '../graph/params';
import { frequencyToPosition, positionToFrequency } from '../graph/splits';
import { useNodeAnalysis } from './analysis';
import { Grip, GripLabel, GripValue, useGrip, type GripState, type Travel } from './Grip';
import { Knob } from './Knob';
import { bandEdges, changeBar, dipPath, gainToTop, inputLevel, meterFill, OTT_BANDS, OTT_RANGE } from './ottView';
import { drawFrequencyGrid, drawSpectrum } from './panelDraw';
import type { PanelProps } from './panels';

// OTT's panel (docs/design/modern-bass.md, section 3), in the order the sound goes through it: Input as a fader with its meter;
// a slider with two ends for how far the bands may be turned up and down; the three bands over the spectrum that comes out, each
// with a bar for how far it is being turned up or down right now and a line for its own level; Output; and Depth and Time.
// Everything in the picture is taken hold of where it is (Grip.tsx), so Depth is the only knob.

const percent = (share: number) => `${share * 100}%`;
const graphOf = (held: HTMLElement) => held.closest('.ott-graph')?.getBoundingClientRect();

/** A band's level, on the picture's dB scale. */
const LEVEL: Travel = { axis: 'y', pixels: (held) => ((graphOf(held)?.height ?? 0) * 48) / (2 * OTT_RANGE) };
/** A crossover, along the frequency axis. */
const EDGE: Travel = {
  axis: 'x',
  pixels: (held) => graphOf(held)?.width ?? 0,
  toShare: frequencyToPosition,
  fromShare: positionToFrequency,
};
/** The two halves of the slider: up from the middle, and down from it. */
const UP: Travel = { axis: 'y', pixels: (held) => held.getBoundingClientRect().height };
const DOWN: Travel = { axis: 'y', pixels: (held) => -held.getBoundingClientRect().height };
const FADER: Travel = { axis: 'y', pixels: (held) => held.getBoundingClientRect().height };
/** Time has 60 px of drag for each time ten. */
const TIME: Travel = {
  axis: 'x',
  pixels: () => 120,
  toShare: (value) => Math.log10(value / 10) / 2,
  fromShare: (share) => 10 * 100 ** share,
};

/** A fader with a level meter in it. */
function Fader({ grip, name, level }: { grip: GripState; name: string; level: number }) {
  const at = (value: number) => percent(toPosition(grip.param, value));
  return (
    <Grip
      grip={grip}
      className="ott-column"
      bodyClass="ott-track ott-fader"
      beside={<GripLabel grip={grip} name={name} />}
    >
      <span className={`ott-meter ${level > -6 ? 'hot' : ''}`} style={{ height: percent(meterFill(level)) }} />
      {grip.swing && (
        <span className="ott-swing" style={{ bottom: at(grip.swing.low), top: percent(1 - toPosition(grip.param, grip.swing.high)) }} />
      )}
      {grip.swing?.now !== undefined && <span className="ott-now" style={{ bottom: at(grip.swing.now) }} />}
      <span className="ott-thumb" style={{ bottom: at(grip.value) }} />
    </Grip>
  );
}

/** One half of the slider for Upward and Downward. What Depth leaves of it is bright. */
function Reach({ grip, name, depth }: { grip: GripState; name: 'Up' | 'Down'; depth: number }) {
  const side = name === 'Up' ? 'bottom' : 'top';
  const share = grip.value / 100;
  return (
    <Grip grip={grip} className={`ott-reach ${name.toLowerCase()}`} bodyClass="ott-track" beside={<GripLabel grip={grip} name={name} />}>
      <span className="ott-reach-fill" style={{ [side]: 0, height: percent(share) }} />
      <span className="ott-reach-fill bright" style={{ [side]: 0, height: percent((share * depth) / 100) }} />
      {grip.swing && (
        <span className="ott-swing" style={{ [side]: percent(grip.swing.low / 100), height: percent((grip.swing.high - grip.swing.low) / 100) }} />
      )}
      {grip.swing?.now !== undefined && <span className="ott-now" style={{ [side]: percent(grip.swing.now / 100) }} />}
      <svg className="ott-end" style={{ [side]: percent(share) }} viewBox="0 0 18 8" aria-hidden>
        <path d={name === 'Up' ? 'M0 8 H18 L9 0 Z' : 'M0 0 H18 L9 8 Z'} />
      </svg>
    </Grip>
  );
}

export function OttPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const useParamGrip = (id: string, travel: Travel) => useGrip(track, node, param(id), travel);
  const input = useParamGrip('input', FADER);
  const output = useParamGrip('output', FADER);
  const up = useParamGrip('up', UP);
  const down = useParamGrip('down', DOWN);
  const time = useParamGrip('time', TIME);
  const bands = [useParamGrip('low', LEVEL), useParamGrip('mid', LEVEL), useParamGrip('high', LEVEL)];
  const crossovers = [useParamGrip('lowCross', EDGE), useParamGrip('highCross', EDGE)];

  const analysis = useNodeAnalysis(track.id, node.id);
  const meters = analysis?.meters as Record<string, number> | null | undefined;
  const spectrum = analysis?.spectrum ?? null;
  const depth = analysis?.live?.depth ?? node.params.depth ?? param('depth').default;
  const edges = bandEdges(crossovers[0].value, crossovers[1].value);

  const canvas = useCanvas();
  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    drawFrequencyGrid(ctx, canvas.size, theme, OTT_RANGE, 12);
    drawSpectrum(ctx, canvas.size, theme, spectrum);
  });

  return (
    <div className="device-panel ott-panel dense-controls">
      <Fader grip={input} name="In" level={inputLevel(meters)} />
      <div className="ott-column">
        <Reach grip={up} name="Up" depth={depth} />
        <Reach grip={down} name="Down" depth={depth} />
      </div>
      <div className="ott-graph">
        <canvas ref={canvas.ref} />
        {OTT_BANDS.map(({ id, change, name }, i) => {
          const grip = bands[i];
          const bar = changeBar(meters?.[change] ?? 0);
          return (
            <Grip
              key={id}
              grip={grip}
              className={`ott-band tone-band-${i}`}
              style={{ left: percent(edges[i]), width: percent(edges[i + 1] - edges[i]) }}
              bodyClass="ott-band-body"
              beside={
                <span className={`ott-name ${Math.abs(grip.value) >= 0.05 ? 'set' : ''}`}>
                  {name} <GripValue grip={grip} />
                </span>
              }
            >
              <span className="ott-change" style={{ top: percent(bar.top), height: percent(bar.height) }} />
              {grip.swing && (
                <span
                  className="ott-swing"
                  style={{ top: percent(gainToTop(grip.swing.high)), bottom: percent(1 - gainToTop(grip.swing.low)) }}
                />
              )}
              {grip.swing?.now !== undefined && <span className="ott-now" style={{ top: percent(gainToTop(grip.swing.now)) }} />}
              <span className="ott-level" style={{ top: percent(gainToTop(grip.value)) }} />
            </Grip>
          );
        })}
        {crossovers.map((grip, i) => (
          <Grip
            key={grip.param.id}
            grip={grip}
            className={`ott-edge ${i === 1 ? 'leftwards' : ''}`}
            style={{ left: percent(edges[i + 1]) }}
            bodyClass="ott-edge-body"
            beside={
              <span className="ott-tag">
                <GripValue grip={grip} />
              </span>
            }
          />
        ))}
        {crossovers.map(({ swing, param: { id } }) =>
          swing ? (
            <span
              key={id}
              className="ott-swing across"
              style={{ left: percent(frequencyToPosition(swing.low)), right: percent(1 - frequencyToPosition(swing.high)) }}
            />
          ) : null,
        )}
        {crossovers.map(({ swing, param: { id } }) =>
          swing?.now !== undefined ? <span key={id} className="ott-now across" style={{ left: percent(frequencyToPosition(swing.now)) }} /> : null,
        )}
      </div>
      <Fader grip={output} name="Out" level={analysis ? Math.max(...analysis.level) : -120} />
      <div className="ott-amount">
        <Knob track={track} node={node} param={param('depth')} />
        <Grip grip={time} className="ott-time" bodyClass="ott-time-body" beside={<GripLabel grip={time} name="Time" />}>
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" aria-hidden>
            {time.swing?.now !== undefined && <path className="ott-dip live" d={dipPath(time.swing.now)} />}
            <path className="ott-dip" d={dipPath(time.value)} />
          </svg>
        </Grip>
      </div>
    </div>
  );
}
