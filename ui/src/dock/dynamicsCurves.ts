// The Gate's and the Expander's static curves (docs/design/gate-expander.md, N6, N9, N10), as the engine computes
// them (EffectNodes.cpp, GateNode and ExpanderNode::gainChangeDb).

/** The bottom of the range: the Gate is fully closed there (gain 0). */
export const CLOSED_DB = -80;

/** The Expander's gain change in dB for a detector level: 1:ratio below the threshold, a 6 dB soft knee, at most the
    range. */
export function expanderGainChangeDb(levelDb: number, thresholdDb: number, ratio: number, rangeDb: number): number {
  const knee = 6;
  const under = levelDb - thresholdDb;
  const slope = Math.max(0, ratio - 1);
  let change: number;
  if (2 * under >= knee) change = 0;
  else if (2 * Math.abs(under) < knee) change = (-slope * (under - knee / 2) ** 2) / (2 * knee);
  else change = slope * under;
  return Math.max(Math.min(0, rangeDb), change) || 0; // never -0
}

/** The Gate's gain change while closed: the range, or -Infinity at the bottom (fully closed). */
export function gateFloorDb(rangeDb: number): number {
  return rangeDb <= CLOSED_DB ? -Infinity : Math.min(0, rangeDb);
}

/** The Gate's close threshold. */
export function gateCloseDb(thresholdDb: number, hysteresisDb: number): number {
  return thresholdDb - Math.max(0, hysteresisDb);
}

/** What the sidechain's filters leave of a frequency, in dB: two poles each (Butterworth), and null for one that is off. */
export function keyFilterDb(hz: number, highPass: number | null, lowPass: number | null): number {
  const high = highPass === null ? 0 : (highPass / hz) ** 4;
  const low = lowPass === null ? 0 : (hz / lowPass) ** 4;
  return -10 * Math.log10((1 + high) * (1 + low));
}

/** Where the compressor's ratio is taken hold of on its curve: 3 dB in, so it has some way to go at any threshold. */
export const RATIO_AT_DB = 3;

/** How far a compressor's ratio is between 1:1 and `most`, as the output goes: evenly in dB, and back. */
export const ratioToShare = (ratio: number, most: number) => (1 - 1 / ratio) / (1 - 1 / most);
export const shareToRatio = (share: number, most: number) => 1 / (1 - share * (1 - 1 / most));
