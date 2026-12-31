// What the delay's panel shows (docs/design/sampler-midi-delay-limiter.md, section 1): its echoes on a time line, as tall as they
// are loud in dB, so that they die away in a straight line and Feedback is its slope.

/** The longest time the delay holds, in seconds; the engine clamps to it too. */
export const MAX_SECONDS = 8;
/** What the picture's half shows, in dB down from full. */
export const DELAY_RANGE = 48;
const MIN_LEVEL = 10 ** (-DELAY_RANGE / 20);
/** The most echoes worked out for one side's path. */
const MAX_ECHOES = 200;

/** A note value's length in beats (quarter notes), from its name: "1/8" an eighth, "1/8." dotted, "1/8T" triplet. */
export function noteBeats(name: string): number {
  const [top, bottom] = name.replace(/[.T]$/, '').split('/').map(Number);
  const scale = name.endsWith('.') ? 1.5 : name.endsWith('T') ? 2 / 3 : 1;
  return ((4 * top) / bottom) * scale;
}

/** The note value nearest to a length in beats, as its place in `beats`. */
export function nearestNote(beats: readonly number[], length: number): number {
  return beats.reduce((best, b, i) => (Math.abs(b - length) < Math.abs(beats[best] - length) ? i : best), 0);
}

export interface Echo {
  seconds: number;
  level: number;
  channel: 0 | 1;
}

/** The echoes of one impulse in the mono input up to `until` seconds, in time: in ping-pong they cross from side to side. */
export function delayEchoes(left: number, right: number, feedback: number, pingPong: boolean, until = MAX_SECONDS): Echo[] {
  const echoes: Echo[] = [];
  const paths: Array<{ channel: 0 | 1; at: number }> = pingPong
    ? [{ channel: 0, at: left }]
    : [
        { channel: 0, at: left },
        { channel: 1, at: right },
      ];

  for (const path of paths) {
    let { channel, at } = path;
    let level = 1;
    for (let i = 0; i < MAX_ECHOES && level >= MIN_LEVEL && at <= until; i++) {
      echoes.push({ seconds: at, level, channel });
      if (pingPong) channel = channel === 0 ? 1 : 0;
      at += channel === 0 ? left : right;
      level *= feedback;
    }
  }
  return echoes.sort((a, b) => a.seconds - b.seconds);
}

/** How much of an echo is heard on its own side, and on the other, at a Width in percent (the engine's crossedShare()). */
export const widthShares = (width: number): [number, number] => [0.5 + width / 200, 0.5 - width / 200];

/** How far up its half of the picture a level is, 0 to 1, and back. */
export const levelToShare = (level: number) => (level <= 0 ? 0 : Math.min(1, Math.max(0, 1 + (20 * Math.log10(level)) / DELAY_RANGE)));
export const shareToLevel = (share: number) => (share <= 0 ? 0 : 10 ** (((Math.min(1, share) - 1) * DELAY_RANGE) / 20));

/** How long the time line is: the first of `steps` with room for twice what it has to show. */
export function timeSpan(shown: number, unit: number, synced: boolean): number {
  const wanted = (shown * 2) / unit;
  if (synced) return unit * 2 ** Math.ceil(Math.log2(wanted) - 1e-9);
  const ten = 10 ** Math.floor(Math.log10(wanted) + 1e-9);
  return unit * ten * ([1, 2, 5, 10].find((step) => step * ten >= wanted * (1 - 1e-9)) ?? 10);
}

/** What the low and the high cut leave of a frequency, in dB: one pole each. */
export function cutResponse(hz: number, lowCut: number, highCut: number): number {
  return -10 * Math.log10((1 + (lowCut / hz) ** 2) * (1 + (hz / highCut) ** 2));
}
