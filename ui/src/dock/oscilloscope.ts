import type { SampleRing } from './samples';

// The Oscilloscope's trigger (docs/design/oscilloscope.md, O3): which samples the panel shows, so that a tone stands
// still and a drum hit stays on screen. The engine sends every sample; this finds where the sweeps start.

export const TRIGGER_FREE = 0;
export const TRIGGER_EDGE = 1;
export const TRIGGER_HIT = 2;

/** How much of the window lies before the trigger, so the start of the wave is in view. */
export const PRE_TRIGGER = 0.1;

/** A sweep this long or longer, seconds, is drawn as it arrives; a shorter one when it's complete, or it would flicker. */
const DRAW_LIVE_FROM = 0.15;

/** How long the signal stays under the level before the next hit can trigger, seconds: longer than the half cycle of any
    bass note, so a kick's own swings don't. */
const QUIET = 0.03;

/** With no edge for this long, seconds, the picture runs free, so silence and quiet signals aren't a frozen one. */
const FREE_AFTER = 0.3;

export interface SweepSettings {
  mode: number;
  /** 0..1 of full scale. */
  level: number;
  /** The window's length, samples. */
  window: number;
  sampleRate: number;
}

/** Follows the signal and says where the sweep to show starts. Call scan() after each push to the rings. */
export class SweepFinder {
  private position = 0;
  private armed = false;
  private quiet = 0;
  private last = -Infinity;
  private triggers: number[] = [];
  private mode = -1;

  clear() {
    this.position = 0;
    this.armed = false;
    this.quiet = 0;
    this.last = -Infinity;
    this.triggers = [];
  }

  /**
   * Reads what arrived and returns the trigger's sample number, `running` free when there is none, or null while a Hit
   * trigger waits for its first hit.
   */
  scan(left: SampleRing, right: SampleRing, { mode, level, window, sampleRate }: SweepSettings): { trigger: number; running: boolean } | null {
    const after = window * (1 - PRE_TRIGGER);
    if (mode !== this.mode) {
      this.clear();
      this.mode = mode;
      this.position = left.oldest;
    }
    const free = { trigger: left.total - after, running: true };
    if (mode === TRIGGER_FREE) return free;

    const hit = mode === TRIGGER_HIT;
    const threshold = hit ? Math.max(level, 0.001) : level;
    const quietSamples = QUIET * sampleRate;
    for (let n = Math.max(this.position, left.oldest); n < left.total; n++) {
      const v = (left.at(n) + right.at(n)) / 2;
      if (hit) {
        if (Math.abs(v) < threshold) {
          if (++this.quiet >= quietSamples) this.armed = true;
          continue;
        }
        this.quiet = 0;
      } else {
        // An edge counts once the signal has been well under the level, so noise at it doesn't trigger twice.
        if (v < threshold / 2 || (threshold === 0 && v < 0)) this.armed = true;
        if (v < threshold) continue;
      }
      // Past the level: a trigger, unless the sweep before is still running.
      if (this.armed && n - this.last >= window) {
        this.triggers.push(n);
        this.last = n;
      }
      this.armed = false;
    }
    this.position = left.total;

    const live = window >= DRAW_LIVE_FROM * sampleRate;
    const ready = (t: number) => live || t + after <= left.total;
    const newest = this.triggers.findLastIndex(ready);
    if (newest > 0) this.triggers.splice(0, newest);
    if (newest < 0) return hit ? null : free;
    const trigger = this.triggers[0];
    if (!hit && left.total - trigger > window + FREE_AFTER * sampleRate) return free;
    return { trigger, running: false };
  }
}
