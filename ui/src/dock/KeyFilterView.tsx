import { useLayoutEffect } from 'react';
import type { GraphNode, ParamDescriptor, Track } from '../bridge/protocol';
import { readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { keyFilterDb } from './dynamicsCurves';
import { useGrip } from './Grip';
import { drawFrequencyGrid, xToFreq } from './panelDraw';
import { EDGE, EdgeSwing, SpectrumEdge } from './SpectrumEdge';

/** The dB from the picture's top to its foot. */
const RANGE = 24;

/** What a dynamics effect's detector hears of its key: the high-pass and the low-pass as lines to drag sideways, each there
    while its filter is on, over the response they leave. */
export function KeyFilterView({ track, node, param, highPass, lowPass }: {
  track: Track;
  node: GraphNode;
  param: (id: string) => ParamDescriptor;
  highPass: boolean;
  lowPass: boolean;
}) {
  const canvas = useCanvas();
  const high = useGrip(track, node, param('keyHpFreq'), EDGE);
  const low = useGrip(track, node, param('keyLpFreq'), EDGE);

  useLayoutEffect(() => {
    const ctx = canvas.context();
    if (!ctx || canvas.size.width < 16 || canvas.size.height < 16) return;
    const theme = readTheme();
    const { width, height } = canvas.size;
    drawFrequencyGrid(ctx, canvas.size, theme, RANGE, RANGE * 2);
    ctx.beginPath();
    for (let x = 0; x <= width; x += 2) {
      const db = keyFilterDb(xToFreq(x, width), highPass ? high.value : null, lowPass ? low.value : null);
      const y = 4 + (-db / RANGE) * (height - 4);
      if (x === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.strokeStyle = theme.signalKey;
    ctx.lineWidth = 1.5;
    ctx.stroke();
  });

  return (
    <div className="key-filter spectrum-graph">
      <canvas ref={canvas.ref} />
      {highPass && <EdgeSwing grip={high} />}
      {lowPass && <EdgeSwing grip={low} />}
      {highPass && <SpectrumEdge grip={high} name="HP" leftwards={high.value > 600} />}
      {lowPass && <SpectrumEdge grip={low} name="LP" leftwards={low.value > 600} />}
    </div>
  );
}
