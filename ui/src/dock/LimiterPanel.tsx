import { useLayoutEffect, useRef } from 'react';
import { font, readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { useNodeAnalysis } from './analysis';
import { EdgePoint, edgeTravel } from './EdgePoint';
import { Fader, FADER } from './Fader';
import { useGrip, type Travel } from './Grip';
import { LevelLine } from './LevelLine';
import type { PanelProps } from './panels';

// The limiter's panel (docs/design/sampler-midi-delay-limiter.md, section 2): Gain as a fader, and the gain reduction hanging
// from the top, scrolling right to left, with the ceiling as a line across it (its 0 to -24 dB on the same scale as the
// reduction's 0 to 24) and the release, how slowly the reduction lets go, on its foot (Grip.tsx).

const RANGE_DB = 24; // of gain reduction, top to bottom
const HISTORY = 240; // frames kept

const tenths = (db: number) => Math.round(db * 10) / 10;
const GAIN: Travel = { ...FADER, snap: tenths };
const CEILING: Travel = { axis: 'y', pixels: (held) => held.closest('.limiter-graph')!.getBoundingClientRect().height, snap: tenths };
const RELEASE = edgeTravel('foot', (ms) => Number(ms.toPrecision(2)));

export function LimiterPanel({ track, node, info }: PanelProps) {
  const canvas = useCanvas();
  const analysis = useNodeAnalysis(track.id, node.id);
  const reduction = (analysis?.meters as { reduction?: number } | null | undefined)?.reduction ?? 0;
  const history = useRef<number[]>([]);
  const lastFrame = useRef(analysis);
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const gain = useGrip(track, node, param('gain'), GAIN);
  const ceiling = useGrip(track, node, param('ceiling'), CEILING);
  const release = useGrip(track, node, param('release'), RELEASE);

  if (lastFrame.current !== analysis) {
    lastFrame.current = analysis;
    history.current = [...history.current.slice(1 - HISTORY), reduction];
  }

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const { width, height } = canvas.size;
    const toY = (db: number) => (Math.min(db, RANGE_DB) / RANGE_DB) * height;
    ctx.fillStyle = theme.bg;
    ctx.fillRect(0, 0, width, height);

    ctx.lineWidth = 1;
    ctx.font = font(theme, 'xs');
    for (const db of [6, 12, 18]) {
      const y = Math.round(toY(db)) + 0.5;
      ctx.strokeStyle = theme.border;
      ctx.beginPath();
      ctx.moveTo(0, y);
      ctx.lineTo(width, y);
      ctx.stroke();
      ctx.fillStyle = theme.textDim;
      ctx.fillText(`-${db}`, 4, y - 3);
    }

    const values = history.current;
    const step = width / HISTORY;
    ctx.fillStyle = theme.accent;
    ctx.globalAlpha = 0.6;
    values.forEach((db, i) => {
      if (db > 0) ctx.fillRect(width - (values.length - i) * step, 0, Math.ceil(step), toY(db));
    });
    ctx.globalAlpha = 1;
  });

  return (
    <div className="device-panel shaper-panel dense-controls">
      <Fader grip={gain} name="Gain" />
      <div className="limiter-graph edged" title={`Reduction ${reduction.toFixed(1)} dB`}>
        <canvas ref={canvas.ref} />
        <LevelLine grip={ceiling} name="Ceiling" at={(db) => -db / RANGE_DB} />
        <EdgePoint grip={release} name="Release" edge="foot" />
      </div>
    </div>
  );
}
