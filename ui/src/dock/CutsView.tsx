import { useLayoutEffect } from 'react';
import { readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import type { GripState } from './Grip';
import { drawFrequencyGrid, drawSpectrum, xToFreq } from './panelDraw';
import { EdgeSwing, SpectrumEdge } from './SpectrumEdge';

/** The dB from the curve's top to the picture's foot, and the pixels above it. */
const RANGE = 48;
const TOP = 7;

/** An effect's low and high cut as two lines to drag over the spectrum that comes out, with the curve they leave; what they take
    is dimmed. Both grips travel along the axis (EDGE). */
export function CutsView({ lowCut, highCut, response, spectrum, title }: {
  lowCut: GripState;
  highCut: GripState;
  /** What the cuts leave of a frequency, in dB. */
  response: (hz: number) => number;
  spectrum: number[] | null;
  title: string;
}) {
  const canvas = useCanvas();
  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width, height } = canvas.size;
    if (!ctx || width < 16 || height < 16) return;
    const theme = readTheme();
    drawFrequencyGrid(ctx, canvas.size, theme, RANGE / 2, RANGE);
    drawSpectrum(ctx, canvas.size, theme, spectrum);
    ctx.beginPath();
    for (let x = 0; x <= width; x += 2) {
      const y = TOP + (-response(xToFreq(x, width)) / RANGE) * height;
      if (x === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.strokeStyle = theme.accent;
    ctx.lineWidth = 1.5;
    ctx.stroke();
    ctx.lineTo(width, 0);
    ctx.lineTo(0, 0);
    ctx.closePath();
    ctx.fillStyle = theme.panel;
    ctx.globalAlpha = 0.6;
    ctx.fill();
    ctx.globalAlpha = 1;
  });

  return (
    <div className="cuts-view spectrum-graph" title={title}>
      <canvas ref={canvas.ref} />
      <EdgeSwing grip={lowCut} />
      <EdgeSwing grip={highCut} />
      <SpectrumEdge grip={lowCut} name="Low cut" />
      <SpectrumEdge grip={highCut} name="High cut" leftwards />
    </div>
  );
}
