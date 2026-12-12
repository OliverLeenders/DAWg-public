// The frequency responses the Comb and Formant panels draw (VoiceFilterPanels.tsx), worked out as the engine's filters
// are (engine/src/CombFormant.cpp): at 48 kHz, the wet signal mixed with the dry by Mix.

const SAMPLE_RATE = 48000;
/** Pitch 0 is C4, as for the oscillator. */
const C4 = 440 * Math.pow(2, (60 - 69) / 12);

type Complex = { re: number; im: number };
const add = (a: Complex, b: Complex): Complex => ({ re: a.re + b.re, im: a.im + b.im });
const scale = (a: Complex, k: number): Complex => ({ re: a.re * k, im: a.im * k });
const multiply = (a: Complex, b: Complex): Complex => ({ re: a.re * b.re - a.im * b.im, im: a.re * b.im + a.im * b.re });
const divide = (a: Complex, b: Complex): Complex => {
  const d = b.re * b.re + b.im * b.im;
  return { re: (a.re * b.re + a.im * b.im) / d, im: (a.im * b.re - a.re * b.im) / d };
};
const magnitudeDb = (a: Complex) => 20 * Math.log10(Math.max(1e-6, Math.hypot(a.re, a.im)));
/** e^(-j w n): a delay of n samples at angular frequency w. */
const delay = (w: number, n: number): Complex => ({ re: Math.cos(w * n), im: -Math.sin(w * n) });

/** The frequency (Hz) a Comb's pitch (semitones from C4) and fine offset (cents) tune it to. */
export const combFrequency = (pitch: number, fine: number) => C4 * Math.pow(2, (pitch + fine / 100) / 12);

/** The semitones from C4 of a frequency, as a pitch parameter has them. */
export const semitonesOf = (frequency: number) => 12 * Math.log2(frequency / C4);

/** `count` frequencies spread evenly on a log scale from `low` to `high`. */
export function logFrequencies(count: number, low = 20, high = 20000) {
  return Array.from({ length: count }, (_, i) => low * Math.pow(high / low, i / (count - 1)));
}

export type CombParams = { mode: number; pitch: number; fine: number; amount: number; damping: number; mix: number };

/**
 * The Comb's level (dB) at each frequency: feed-forward adds the input one period later (notches), feedback loops it
 * through the damping low-pass (peaks at the pitch and its harmonics), each brought back to about the input's level.
 */
export function combResponse(params: CombParams, frequencies: number[]) {
  const feedback = Math.round(params.mode) === 1;
  const amount = Math.min(1, Math.max(-1, params.amount / 100));
  const gain = feedback ? Math.min(0.99, Math.max(-0.99, amount)) : amount;
  const damping = 0.9 * Math.min(1, Math.max(0, params.damping / 100));
  const mix = Math.min(1, Math.max(0, params.mix / 100));
  const period = Math.min(SAMPLE_RATE / 20, Math.max(2, SAMPLE_RATE / combFrequency(params.pitch, params.fine)));
  const normalise = feedback ? 1 - Math.abs(gain) : 1 / (1 + Math.abs(gain));
  return frequencies.map((f) => {
    const w = (2 * Math.PI * f) / SAMPLE_RATE;
    const delayed = delay(w, period);
    let wet: Complex;
    if (feedback) {
      // The loop's one-pole low-pass: (1 - d) / (1 - d e^(-jw)).
      const lowPass = divide({ re: 1 - damping, im: 0 }, add({ re: 1, im: 0 }, scale(delay(w, 1), -damping)));
      const loop = add({ re: 1, im: 0 }, scale(multiply(lowPass, delayed), -gain));
      wet = scale(divide({ re: 1, im: 0 }, loop), normalise);
    } else {
      wet = scale(add({ re: 1, im: 0 }, scale(delayed, gain)), normalise);
    }
    return magnitudeDb(add({ re: 1 - mix, im: 0 }, scale(wet, mix)));
  });
}

// A, E, I, O and U: a bass voice's formants (Hz), their levels (dB) and bandwidths (Hz), as the engine has them.
const VOWEL_FORMANTS = [
  { frequencies: [600, 1040, 2250, 2450, 2750], levels: [0, -7, -9, -9, -20], bandwidths: [60, 70, 110, 120, 130] },
  { frequencies: [400, 1620, 2400, 2800, 3100], levels: [0, -12, -9, -12, -18], bandwidths: [40, 80, 100, 120, 120] },
  { frequencies: [250, 1750, 2600, 3050, 3340], levels: [0, -30, -16, -22, -28], bandwidths: [60, 90, 100, 120, 120] },
  { frequencies: [400, 750, 2400, 2600, 2900], levels: [0, -11, -21, -20, -40], bandwidths: [40, 80, 100, 120, 120] },
  { frequencies: [350, 600, 2400, 2675, 2950], levels: [0, -20, -32, -28, -36], bandwidths: [40, 80, 100, 120, 120] },
];
const FORMANT_MAKEUP_DB = 18;

/** The five formants at a Vowel position (0..100 % across A to U) and a Shift (semitones). */
export function formantsAt(vowel: number, shift: number) {
  const position = (Math.min(100, Math.max(0, vowel)) / 100) * (VOWEL_FORMANTS.length - 1);
  const first = Math.min(Math.floor(position), VOWEL_FORMANTS.length - 2);
  const fraction = position - first;
  const a = VOWEL_FORMANTS[first];
  const b = VOWEL_FORMANTS[first + 1];
  const ratio = Math.pow(2, Math.min(12, Math.max(-12, shift)) / 12);
  return a.frequencies.map((_, i) => ({
    frequency: ratio * Math.exp(Math.log(a.frequencies[i]) * (1 - fraction) + Math.log(b.frequencies[i]) * fraction),
    level: a.levels[i] + (b.levels[i] - a.levels[i]) * fraction,
    bandwidth: ratio * (a.bandwidths[i] + (b.bandwidths[i] - a.bandwidths[i]) * fraction),
  }));
}

export type FormantParams = { vowel: number; shift: number; mix: number };

/** The Formant's level (dB) at each frequency: its five band-passes side by side, each peaking at its level. */
export function formantResponse(params: FormantParams, frequencies: number[]) {
  const formants = formantsAt(params.vowel, params.shift);
  const mix = Math.min(1, Math.max(0, params.mix / 100));
  const makeup = Math.pow(10, FORMANT_MAKEUP_DB / 20);
  return frequencies.map((f) => {
    let wet: Complex = { re: 0, im: 0 };
    for (const { frequency, level, bandwidth } of formants) {
      // A band-pass with a peak of 1 at its centre: j k f f0 / (f0^2 - f^2 + j k f f0).
      const k = bandwidth / frequency;
      const band = divide({ re: 0, im: k * f * frequency }, { re: frequency * frequency - f * f, im: k * f * frequency });
      wet = add(wet, scale(band, Math.pow(10, level / 20) * makeup));
    }
    return magnitudeDb(add({ re: 1 - mix, im: 0 }, scale(wet, mix)));
  });
}
