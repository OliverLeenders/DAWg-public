import { describe, expect, it } from 'vitest';
import { ARP_MODES, arpCycle, arpPick, arpSteps, arpStepsShown } from './arpPattern';

const mode = (name: (typeof ARP_MODES)[number]) => ARP_MODES.indexOf(name);
const pitches = (keys: number[], name: (typeof ARP_MODES)[number], octaves: number, steps: number) =>
  arpSteps(keys, mode(name), octaves, steps).map((s) => s.pitches.join('+'));

describe('arpPattern', () => {
  it('goes up and down through the keys and octaves as the engine does', () => {
    expect(pitches([64, 60, 67], 'Up', 2, 7)).toEqual(['60', '64', '67', '72', '76', '79', '60']);
    expect(pitches([60, 64, 67], 'Down', 1, 4)).toEqual(['67', '64', '60', '67']);
    expect(pitches([60, 64, 67], 'Up-Down', 1, 5)).toEqual(['60', '64', '67', '64', '60']);
    expect(pitches([60, 64, 67], 'Down-Up', 1, 5)).toEqual(['67', '64', '60', '64', '67']);
    expect(pitches([60, 64, 67], 'Up & Down', 1, 7)).toEqual(['60', '64', '67', '67', '64', '60', '60']);
  });

  it('keeps the order played, and plays every key at once in Chord', () => {
    expect(pitches([67, 60, 64], 'As played', 1, 3)).toEqual(['67', '60', '64']);
    expect(pitches([60, 64], 'Chord', 2, 3)).toEqual(['60+64', '72+76', '60+64']);
  });

  it('plays one key alone at every step whatever the mode', () => {
    for (let m = 0; m < ARP_MODES.length; m++) expect(arpPick(m, 1, 1, 5, 12345).key).toBeLessThanOrEqual(0);
  });

  it('shows whole cycles, 8 to 32 steps', () => {
    expect(arpCycle(mode('Up-Down'), 3, 1)).toBe(4);
    expect(arpStepsShown(mode('Up'), 3, 1)).toBe(9);
    expect(arpStepsShown(mode('Up'), 3, 4)).toBe(12);
    expect(arpStepsShown(mode('Up & Down'), 8, 4)).toBe(32);
    expect(arpStepsShown(mode('Chord'), 3, 2)).toBe(8);
  });
});
