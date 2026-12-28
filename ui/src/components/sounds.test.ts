import { describe, expect, it } from 'vitest';
import type { GraphNode, SavedComponent, Track } from '../bridge/protocol';
import { lanesOn, soundIndex, soundsInOrder, steppedSound } from './sounds';

const saved = (name: string, category?: string) =>
  ({
    file: category ? `${category}/${name}.dawgcomponent` : name,
    name,
    source: category ? 'factory' : 'user',
    inputs: [{ type: 'events' }],
    outputs: [{ type: 'audio' }],
    ...(category ? { sound: { category, description: '', effects: false } } : {}),
  }) as unknown as SavedComponent;
const effect = { ...saved('Echo'), inputs: [{ type: 'audio' }] } as unknown as SavedComponent;
const instrument = (name: string) => ({ id: 5, type: 'dawg.component', component: { name, graph: { nodes: {}, connections: {} } } }) as unknown as GraphNode;

describe('stepping through the sounds', () => {
  const sounds = soundsInOrder([saved('Mine'), effect, saved('Rave Stab', 'Leads'), saved('Round Bass', 'Bass'), saved('Acid Line', 'Bass'), saved('Acid Line')]);
  const named = (name: string, picked?: string) => soundIndex(sounds, instrument(name), picked);

  it("goes through them in the menu's order", () => {
    expect(sounds.map((s) => `${s.shelf}: ${s.name}`)).toEqual(['Bass: Acid Line', 'Bass: Round Bass', 'Leads: Rave Stab', 'Yours: Acid Line', 'Yours: Mine']);
  });

  it('goes on into the next category, and round at the ends', () => {
    expect(steppedSound(sounds, named('Acid Line'), 1)?.name).toBe('Round Bass');
    expect(steppedSound(sounds, named('Round Bass'), 1)?.name).toBe('Rave Stab');
    expect(steppedSound(sounds, named('Acid Line'), -1)?.name).toBe('Mine');
    expect(steppedSound(sounds, named('Mine'), 1)?.name).toBe('Acid Line');
  });

  it('tells two of the same name apart by the one picked last', () => {
    expect(named('Acid Line')).toBe(0);
    expect(named('Acid Line', 'saved:Acid Line')).toBe(3);
    // Not when the instrument has since become another.
    expect(named('Mine', 'saved:Acid Line')).toBe(4);
  });

  it("knows what isn't a sound, and when there is no other", () => {
    expect(named('Something else')).toBe(-1);
    expect(soundIndex(sounds, { id: 5, type: 'dawg.voiceInstrument' } as GraphNode)).toBe(-1);
    expect(steppedSound(sounds, -1, 1)).toBeUndefined();
    expect(steppedSound(sounds.slice(0, 1), 0, 1)).toBeUndefined();
  });
});

describe('lanesOn', () => {
  it('counts the automation of an instrument and of what is inside it', () => {
    const synth = { id: 8, type: 'dawg.voiceInstrument', voice: { nodes: { 9: { id: 9 } }, connections: {} } };
    const node = { id: 7, type: 'dawg.component', component: { name: 'Boxed', graph: { nodes: { 8: synth }, connections: {} } } } as unknown as GraphNode;
    const lanes = [
      { kind: 'node', nodeId: 7 },
      { kind: 'node', nodeId: 9 },
      { kind: 'node', nodeId: 3 },
      { kind: 'pan', nodeId: 0 },
    ];
    expect(lanesOn({ automation: { ...lanes } } as unknown as Track, node)).toBe(2);
  });
});
