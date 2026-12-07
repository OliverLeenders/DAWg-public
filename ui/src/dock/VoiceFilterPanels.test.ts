import { describe, expect, it } from 'vitest';
import { nearestVowel } from './VoiceFilterPanels';

describe("Formant's vowel", () => {
  it('names the nearest vowel across the knob', () => {
    expect(nearestVowel(0)).toBe('A');
    expect(nearestVowel(20)).toBe('E');
    expect(nearestVowel(50)).toBe('I');
    expect(nearestVowel(70)).toBe('O');
    expect(nearestVowel(100)).toBe('U');
    expect(nearestVowel(140)).toBe('U');
  });
});
