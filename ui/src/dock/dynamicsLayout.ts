import { useContext, useLayoutEffect, useRef, useState } from 'react';
import { PanelMinWidth } from './panelMinWidth';

// The dynamics panels' layout (the Compressor, Gate and Expander; docs/design/gate-expander.md, N14): a square
// transfer curve, a level history beside it, a gain-reduction meter, the timing knobs and the Sidechain column.

// The layout is measured, since the curve's size follows the dock's height (useCurveLayout). From wide to narrow: the
// curve at full height with the level history beside it (when it has MIN_HISTORY to itself); a gain-reduction meter
// in the history's place; the curve getting smaller, down to MIN_CURVE. The card can't get narrower than that, so
// the controls never cover the curve. Only where nothing limits the width (no card around the panel) does the
// Sidechain column go at last. When the body is too short for the curve's least side with the readouts under it,
// the readouts go beside the curve instead, and the curve takes the body's height.
export const MIN_HISTORY = 160;
export const MIN_CURVE = 120;
export const GR_WIDTH = 24;
export const PANEL_GAP = 16;
/** The gap between the curve and the readout under it. */
export const READOUT_GAP = 4;
/** The gap between the curve and the readouts beside it. */
export const BESIDE_GAP = 8;

export interface Fit {
  mode: 'full' | 'meter' | 'compact';
  /** The curve's side, in px. */
  curve: number;
  /** The readouts are beside the curve rather than under it. */
  beside: boolean;
}

export function useCurveLayout(panel: React.RefObject<HTMLDivElement | null>): Fit {
  const [fit, setFit] = useState<Fit>({ mode: 'full', curve: MIN_CURVE, beside: false });
  const reportMin = useContext(PanelMinWidth);
  // The Sidechain column's width when last shown: hidden, it measures 0.
  const keyWidth = useRef(0);

  useLayoutEffect(() => {
    const root = panel.current;
    if (!root) return;
    const update = () => {
      const timing = root.querySelector<HTMLElement>('.panel-sections:not(.key-sections)')?.offsetWidth ?? 0;
      const key = root.querySelector<HTMLElement>('.key-sections')?.offsetWidth ?? 0;
      if (key > 0) keyWidth.current = key;
      const others = timing + keyWidth.current + 3 * PANEL_GAP;
      const width = root.clientWidth;
      // The readouts (the curve's column's last child) keep their own width, under the curve or beside it.
      const readouts = root.querySelector<HTMLElement>('.panel-main')?.lastElementChild as HTMLElement | null;
      const readoutHeight = readouts?.offsetHeight ?? 16;
      const beside = root.clientHeight - readoutHeight - READOUT_GAP < MIN_CURVE;
      const tall = beside ? root.clientHeight : root.clientHeight - readoutHeight - READOUT_GAP;
      const least = Math.min(MIN_CURVE, tall);
      // Beside the curve, the readouts' width counts with the controls'.
      const besideWidth = beside ? (readouts?.offsetWidth ?? 0) + BESIDE_GAP : 0;
      const rest = others + besideWidth;
      reportMin(least + GR_WIDTH + rest);

      const next: Fit =
        width >= tall + MIN_HISTORY + rest
          ? { mode: 'full', curve: tall, beside }
          : width >= least + GR_WIDTH + rest
            ? { mode: 'meter', curve: Math.min(tall, width - GR_WIDTH - rest), beside }
            : {
                mode: 'compact',
                curve: Math.max(least, Math.min(tall, width - GR_WIDTH - besideWidth - timing - 2 * PANEL_GAP)),
                beside,
              };
      setFit((current) =>
        current.mode === next.mode && current.curve === next.curve && current.beside === next.beside ? current : next,
      );
    };
    const observer = new ResizeObserver(update);
    observer.observe(root);
    root.querySelectorAll('.panel-sections, .panel-main > :last-child').forEach((element) => observer.observe(element));
    update();
    return () => observer.disconnect();
  }, [panel, reportMin]);

  return fit;
}

