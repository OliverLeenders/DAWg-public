import { useRef, useState } from 'react';
import { positionToFrequency } from '../graph/splits';
import { useNodeAnalysis, useNodeDrag } from './analysis';
import { Knob } from './Knob';
import { bandEdges, changeBar, gainToTop, OTT_BANDS, OTT_CROSSOVERS, OTT_RANGE, ottHit } from './ottView';
import type { PanelProps } from './panels';
import { Section } from './Section';

// OTT's panel (docs/design/modern-bass.md, section 3): the three bands side by side, each with a bar for how far it is being
// turned up or down right now and a line for its own level. A band drags up and down, a crossover left and right; a double-click
// resets either.

const REACH_PX = 5;

type Drag = { param: string; band: boolean; y: number; from: number; last: number; fine: boolean };

export function OttPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string) => <Knob track={track} node={node} param={param(id)} />;
  const edit = useNodeDrag(track.id, node.id, node.params);
  const value = (id: string) => edit.values[id] ?? param(id).default;
  const meters = useNodeAnalysis(track.id, node.id)?.meters as Record<string, number> | null | undefined;
  const drag = useRef<Drag | null>(null);
  const [overCrossover, setOverCrossover] = useState(false);
  const edges = bandEdges(value('lowCross'), value('highCross'));

  const hit = (e: React.MouseEvent<HTMLElement>) => {
    const bounds = e.currentTarget.getBoundingClientRect();
    const width = Math.max(1, bounds.width);
    const found = ottHit((e.clientX - bounds.left) / width, edges, REACH_PX / width);
    return 'band' in found ? { param: OTT_BANDS[found.band].id, band: true } : { param: OTT_CROSSOVERS[found.crossover], band: false };
  };
  const within = (id: string, v: number) => Math.min(param(id).max, Math.max(param(id).min, v));

  const start = (e: React.PointerEvent<HTMLElement>) => {
    if (e.button !== 0) return;
    const found = hit(e);
    e.currentTarget.setPointerCapture(e.pointerId);
    drag.current = { ...found, y: e.clientY, from: value(found.param), last: value(found.param), fine: e.shiftKey };
    edit.begin([found.param]);
  };
  const move = (e: React.PointerEvent<HTMLElement>) => {
    const d = drag.current;
    if (!d) {
      setOverCrossover(!hit(e).band);
      return;
    }
    const bounds = e.currentTarget.getBoundingClientRect();
    if (!d.band) {
      edit.drag({ [d.param]: within(d.param, positionToFrequency((e.clientX - bounds.left) / Math.max(1, bounds.width))) });
      return;
    }
    // Pressing or letting go of Shift carries on from where it is.
    if (e.shiftKey !== d.fine) Object.assign(d, { y: e.clientY, from: d.last, fine: e.shiftKey });
    const moved = ((d.y - e.clientY) / Math.max(1, bounds.height)) * 2 * OTT_RANGE;
    d.last = within(d.param, d.from + moved / (d.fine ? 10 : 1));
    edit.drag({ [d.param]: d.last });
  };
  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    edit.end();
  };
  const reset = (e: React.MouseEvent<HTMLElement>) => {
    const { param: id } = hit(e);
    edit.set({ [id]: param(id).default });
  };

  return (
    <div className="device-panel ott-panel response-panel dense-controls">
      <div className="response-main">
        <div
          className={`response-display ott-display ${overCrossover ? 'crossover' : ''}`}
          title="Drag a band up or down for its level (Shift: fine) and an edge across to move it, double-click to reset"
          onPointerDown={start}
          onPointerMove={move}
          onPointerUp={end}
          onPointerCancel={end}
          onLostPointerCapture={end}
          onDoubleClick={reset}
        >
          <svg viewBox="0 0 100 100" preserveAspectRatio="none" role="img" aria-label="What each band is turned up or down by">
            <line className="response-zero" x1={0} x2={100} y1={50} y2={50} />
            {OTT_BANDS.map(({ id, change }, i) => {
              const left = edges[i] * 100;
              const width = (edges[i + 1] - edges[i]) * 100;
              const bar = changeBar(meters?.[change] ?? 0);
              const level = gainToTop(value(id)) * 100;
              return (
                <g key={id} className={`tone-band-${i}`}>
                  <rect className="ott-band" x={left} y={0} width={width} height={100} />
                  <rect className="ott-change" x={left + width * 0.2} y={bar.top * 100} width={width * 0.6} height={bar.height * 100} />
                  <line className="ott-level" x1={left} x2={left + width} y1={level} y2={level} />
                </g>
              );
            })}
            {[1, 2].map((i) => (
              <line key={i} className="band-split-crossover" x1={edges[i] * 100} x2={edges[i] * 100} y1={0} y2={100} />
            ))}
          </svg>
          {OTT_BANDS.map(({ id, name }, i) => (
            <span key={id} className="ott-name" style={{ left: `${edges[i] * 100}%`, width: `${(edges[i + 1] - edges[i]) * 100}%` }}>
              {name}
              {Math.abs(value(id)) >= 0.05 && <span>{`${value(id) > 0 ? '+' : ''}${value(id).toFixed(1)}`}</span>}
            </span>
          ))}
        </div>
      </div>
      <div className="partials-sections">
        <Section label="Amount">
          {knob('depth')}
          {knob('time')}
          {knob('up')}
          {knob('down')}
        </Section>
        <Section label="Bands">
          {knob('low')}
          {knob('mid')}
          {knob('high')}
        </Section>
        <Section label="Crossovers">
          {knob('lowCross')}
          {knob('highCross')}
        </Section>
        <Section label="Gain">
          {knob('input')}
          {knob('output')}
        </Section>
      </div>
    </div>
  );
}
