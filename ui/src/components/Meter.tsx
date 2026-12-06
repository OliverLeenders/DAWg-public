import { useEffect, useRef } from 'react';

const toDb = (gain: number) => (gain > 0 ? 20 * Math.log10(gain) : -Infinity);
const toFraction = (gain: number) => Math.min(1, Math.max(0, (toDb(gain) + 60) / 60));

interface Props {
  /** Linear peak gains (0..1+). */
  left: number;
  right: number;
  /** Shows a clip indicator at the right end, lit while true (docs/design/mixing-basics.md, M3). */
  clipped?: boolean;
  onResetClip?: () => void;
  title?: string;
  className?: string;
  /** Bars rising from the bottom (the dock's fader), with the clip indicator on top. */
  vertical?: boolean;
  /** Laid over the lanes, such as a volume knob that uses them as its track. */
  overlay?: React.ReactNode;
}

/** Below this a bar is empty (a hundredth of a percent of the scale). */
const SILENT = 0.0001;

/** Stereo peak meter with smooth falloff, -60 to 0 dBFS. Animates on requestAnimationFrame while a bar is falling, so
    it keeps decaying while the input stays at 0, and stops once both are empty: an idle meter costs no frames. */
export function Meter({ left, right, clipped, onResetClip, title = 'Output peak', className, vertical = false, overlay }: Props) {
  const target = useRef({ l: 0, r: 0 });
  const leftBar = useRef<HTMLDivElement>(null);
  const rightBar = useRef<HTMLDivElement>(null);
  const animation = useRef({ frame: 0, last: 0, shownL: '', shownR: '' });

  target.current.l = Math.max(target.current.l, toFraction(left));
  target.current.r = Math.max(target.current.r, toFraction(right));

  // A change of direction draws the bars again (before the effect below, which then starts the animation).
  useEffect(() => {
    animation.current.shownL = '';
    animation.current.shownR = '';
  }, [vertical]);

  // Starts the animation when a level arrives and it isn't running: after every render, as the levels come as props.
  useEffect(() => {
    const a = animation.current;
    const t = target.current;
    if (a.frame !== 0 || (t.l === 0 && t.r === 0 && a.shownL !== '' && a.shownR !== '')) return;

    // The bar uncovers a gradient fixed to the scale, so a colour always means the same level.
    const clip = (level: number) => {
      const hidden = `${((1 - level) * 100).toFixed(2)}%`;
      return vertical ? `inset(${hidden} 0 0 0)` : `inset(0 ${hidden} 0 0)`;
    };
    const empty = clip(0);
    const tick = (now: number) => {
      const falloff = Math.pow(0.05, (now - a.last) / 1000); // ~-26 dB per second
      a.last = now;
      // Only what changed is written: each write repaints the bar.
      const l = clip(t.l);
      const r = clip(t.r);
      if (l !== a.shownL && leftBar.current) leftBar.current.style.clipPath = a.shownL = l;
      if (r !== a.shownR && rightBar.current) rightBar.current.style.clipPath = a.shownR = r;
      t.l = t.l * falloff < SILENT ? 0 : t.l * falloff;
      t.r = t.r * falloff < SILENT ? 0 : t.r * falloff;
      a.frame = t.l === 0 && t.r === 0 && l === empty && r === empty ? 0 : requestAnimationFrame(tick);
    };
    a.last = performance.now();
    a.frame = requestAnimationFrame(tick);
  });

  useEffect(() => {
    const a = animation.current;
    return () => {
      cancelAnimationFrame(a.frame);
      a.frame = 0;
    };
  }, []);

  return (
    <div className={`meter ${vertical ? 'vertical' : ''} ${onResetClip ? 'with-clip' : ''} ${className ?? ''}`} title={title}>
      <div className="meter-lanes">
        <div className="meter-lane">
          <div ref={leftBar} className="meter-fill" />
        </div>
        <div className="meter-lane">
          <div ref={rightBar} className="meter-fill" />
        </div>
        {overlay}
      </div>
      {onResetClip && (
        <button
          className={`meter-clip ${clipped ? 'on' : ''}`}
          title={clipped ? 'Clipped: the level reached 0 dBFS (click to reset)' : 'Clip indicator'}
          onPointerDown={(e) => e.stopPropagation()}
          onClick={(e) => {
            e.stopPropagation();
            onResetClip();
          }}
        />
      )}
    </div>
  );
}
