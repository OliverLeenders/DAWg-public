import type { Clip } from '../bridge/protocol';
import type { TempoMap } from '../time/tempoMap';

// Where the edited clip is in the song, for the piano roll's title (docs/ui-review-2026-12-14.md, 2.2): the bar it
// starts on, how long it is, and how long its loop is when it loops, all in bars as the arrangement counts them.

/** A count of bars: whole ones plainly, a fraction to two places ("4 bars", "1 bar", "2.5 bars"). */
export function formatBars(bars: number) {
  const rounded = Math.round(bars * 100) / 100;
  return `${rounded} ${rounded === 1 ? 'bar' : 'bars'}`;
}

export function clipContext(clip: Clip, map: TempoMap) {
  const from = map.barsAt(clip.start);
  return {
    /** 1-based, as the ruler shows it. */
    bar: map.barAt(clip.start).bar + 1,
    length: formatBars(map.barsAt(clip.start + clip.length) - from),
    loop: clip.loopLength > 0 ? formatBars(map.barsAt(clip.start + clip.loopLength) - from) : null,
  };
}
