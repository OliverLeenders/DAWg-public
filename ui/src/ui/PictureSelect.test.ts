import { describe, expect, it } from 'vitest';
import type { ParamDescriptor } from '../bridge/protocol';
import { allHaveGlyphs } from '../components/Glyphs';
import { segmentable } from '../dock/Knob';
import { steppedChoice } from './PictureSelect';

const choice = (choices: string[]): ParamDescriptor => ({ id: 'mode', name: 'Mode', min: 0, max: choices.length - 1, default: 0, kind: 'choice', unit: '', mid: 0, choices, modulationSpan: choices.length - 1, modulationPolarity: 'bipolar', modulatable: false, automatable: true });

describe('a menu of pictures and names', () => {
  it('goes through the choices with the arrow keys and stops at the ends', () => {
    expect(steppedChoice('ArrowDown', 0, 7)).toBe(1);
    expect(steppedChoice('ArrowUp', 3, 7)).toBe(2);
    expect(steppedChoice('ArrowUp', 0, 7)).toBe(0);
    expect(steppedChoice('ArrowDown', 6, 7)).toBe(6);
    expect(steppedChoice('Home', 3, 7)).toBe(3);
  });

  it('holds the filter types, while a few waveforms stay side by side', () => {
    const filters = choice([
      'Low-pass',
      'High-pass',
      'Band-pass',
      'Notch',
      'Ladder',
      'Diode',
      'Sallen-Key',
      'Notches',
      'Disperser',
      'Comb +',
      'Comb -',
      'Peak',
      'Band-reject',
    ]);
    expect(allHaveGlyphs(filters.choices)).toBe(true);
    expect(segmentable(filters)).toBe(false);
    expect(segmentable(choice(['Sine', 'Triangle', 'Saw', 'Pulse']))).toBe(true);
  });
});
