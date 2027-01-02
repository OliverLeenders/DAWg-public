// The geometry of the Oscillator panel's controls that are pictures (OscillatorPanel.tsx): where its copies start
// (PhaseStrip.tsx) and how unison spreads them (UnisonFan.tsx), as engine/src/Oscillator.cpp has it.

/** How a note's phase starts: at one place, somewhere in a range, or anywhere, running on between notes. */
export type PhaseMode = 'fixed' | 'random' | 'free';

/** The mode that Free and Random phase make; `moved` when modulation sets Random phase. */
export const phaseModeOf = (free: number, randomPhase: number, moved = false): PhaseMode =>
  free >= 0.5 ? 'free' : randomPhase > 0 || moved ? 'random' : 'fixed';

/** What picking a mode sets; `range` is the Random phase (in percent) that Random goes back to. */
export function phaseModeParams(mode: PhaseMode, randomPhase: number, range: number): Record<string, number> {
  if (mode === 'free') return { free: 1 };
  return { free: 0, randomPhase: mode === 'fixed' ? 0 : randomPhase > 0 ? randomPhase : range };
}

const GOLDEN = 0.6180339887498949;
const frac = (x: number) => x - Math.floor(x);

/** Where each unison voice starts in the cycle (0..1) without a random start: the first at `start`, the others a golden ratio on from
    each other, so that they don't start in step. */
export const voiceStarts = (start: number, voices: number) => Array.from({ length: voices }, (_, i) => frac(start + GOLDEN * i));

/** The stretches of the cycle a random start falls in, every unison voice's: `range` of it (0..1) around `start`, on past either end
    of the cycle at the other. */
export function startBands(start: number, range: number): { from: number; to: number }[] {
  if (range <= 0) return [];
  if (range >= 1) return [{ from: 0, to: 1 }];
  const from = frac(start - range / 2);
  const to = from + range;
  return to <= 1 ? [{ from, to }] : [{ from, to: 1 }, { from: 0, to: to - 1 }];
}

/** Which place across the stereo field, from the left, a unison voice has; the voices count up from the lowest tuned. Each pair, detuned
    alike up and down, sits at the two places of a pair, its lower voice left and right by turns, the least detuned pair furthest out. */
function fanPlace(voice: number, voices: number): number {
  const lower = Math.min(voice, voices - 1 - voice); // of the voice's pair
  if (2 * lower + 1 === voices) return voice; // the middle one
  const pair = Math.floor(voices / 2) - 1 - lower; // counted from the least detuned one
  const onLeft = (pair % 2 === 0) === (voice === lower);
  return onLeft ? pair : voices - 1 - pair;
}

/** Each unison voice from -1 to 1: how far it is detuned (up is positive) and panned (right is positive), as shares of the
    furthest Detune and Spread go. */
export const fanVoices = (voices: number, detune: number, spread: number) => {
  const position = (i: number) => (voices > 1 ? (2 * i) / (voices - 1) - 1 : 0);
  return Array.from({ length: voices }, (_, i) => ({ pitch: position(i) * detune, pan: position(fanPlace(i, voices)) * spread }));
};

/** Pitch goes both ways from its middle, its first octave over a third of the way: shares 0 to 1. */
export const pitchToShare = (value: number, max: number) => 0.5 + 0.5 * Math.sign(value) * Math.sqrt(Math.abs(value) / max);
export const pitchFromShare = (share: number, max: number) => Math.sign(share - 0.5) * Math.pow(2 * Math.abs(share - 0.5), 2) * max;
