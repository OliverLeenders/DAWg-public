import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type GraphNode } from '../bridge/protocol';
import { voiceInstrumentOf } from './VoiceHeader';

const node = (id: number, type: string) => ({ id, type, params: {} }) as unknown as GraphNode;

describe('voiceInstrumentOf', () => {
  it('finds the nearest Voice Instrument up the path', () => {
    const outer = node(1, NODE_TYPES.voiceInstrument);
    const component = node(2, NODE_TYPES.component);
    expect(voiceInstrumentOf([outer, component])).toBe(outer);
    expect(voiceInstrumentOf([component, outer])).toBe(outer);
  });

  it('finds none outside a voice graph', () => {
    expect(voiceInstrumentOf([])).toBeUndefined();
    expect(voiceInstrumentOf([node(2, NODE_TYPES.component)])).toBeUndefined();
  });
});
