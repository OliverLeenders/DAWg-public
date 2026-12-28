import { describe, expect, it } from 'vitest';
import { NODE_TYPES, type NodeTypeInfo, type SavedComponent } from '../bridge/protocol';
import { builtinItems, componentItems, matches } from './PluginPicker';

const info = (type: string, category: NodeTypeInfo['category'], audioInputs: number) =>
  ({ type, name: type, category, userEditable: true, inputs: Array.from({ length: audioInputs }, () => ({ type: 'audio' })), outputs: [], params: [] }) as unknown as NodeTypeInfo;

const types = Object.fromEntries(
  [
    info(NODE_TYPES.gain, 'utility', 1),
    info(NODE_TYPES.delay, 'effect', 1),
    info(NODE_TYPES.compressor, 'effect', 2),
    info(NODE_TYPES.stereoMerge, 'utility', 2),
    info(NODE_TYPES.lfo, 'utility', 0),
    info(NODE_TYPES.sampler, 'instrument', 0),
    info(NODE_TYPES.arpeggiator, 'midiEffect', 0),
  ].map((t) => [t.type, t]),
);

const offered = (...args: Parameters<typeof builtinItems> extends [unknown, ...infer Rest] ? Rest : never) =>
  builtinItems(types, ...args).map((i) => i.type).sort();

describe('builtinItems', () => {
  it("offers a chain's effects, the Gain among them", () => {
    expect(offered('effect')).toEqual([NODE_TYPES.compressor, NODE_TYPES.delay, NODE_TYPES.gain].sort());
    expect(offered('instrument')).toEqual([NODE_TYPES.sampler]);
    expect(offered('midiEffect')).toEqual([NODE_TYPES.arpeggiator]);
  });

  it('offers a graph everything, instruments only where they go', () => {
    // The Stereo Merge twice: mid/side and left/right.
    expect(offered('any')).toHaveLength(Object.keys(types).length + 1);
    expect(offered('any', false)).not.toContain(NODE_TYPES.sampler);
  });

  it("files each in the add menu's folders", () => {
    const gain = builtinItems(types, 'effect').find((i) => i.type === NODE_TYPES.gain);
    expect(gain?.folders).toEqual(['builtin', 'utility']);
  });
});

describe('componentItems', () => {
  const box = (file: string, input: string, output: string) =>
    ({ file, name: file, source: 'user', inputs: [{ type: input }], outputs: [{ type: output }] }) as unknown as SavedComponent;
  const saved = [box('synth', 'events', 'audio'), box('echo', 'audio', 'audio'), box('notes', 'events', 'events')];
  const names = (kind: Parameters<typeof componentItems>[1]) =>
    componentItems(saved, kind).filter((i) => i.saved).map((i) => i.saved);

  it('offers saved components where they go in a chain', () => {
    expect(names('instrument')).toEqual(['synth']);
    expect(names('effect')).toEqual(['echo']);
    expect(names('midiEffect')).toEqual([]);
    expect(names('any')).toEqual(['synth', 'echo', 'notes']);
    // The factory patches are all effects.
    expect(componentItems(saved, 'instrument').every((i) => i.saved)).toBe(true);
  });

  it("has the user's instruments under Sounds, and in a graph's menu with the other components too", () => {
    const own = (kind: Parameters<typeof componentItems>[1], instruments = true) => {
      const { folders, shelf } = componentItems(saved, kind, instruments).find((i) => i.saved === 'synth')!;
      return { folders, shelf };
    };
    expect(own('instrument')).toEqual({ folders: ['sounds'], shelf: 'Yours' });
    expect(own('any')).toEqual({ folders: ['sounds', 'components'], shelf: 'Yours' });
    expect(own('any', false).folders).toEqual(['components']);
    expect(componentItems(saved, 'any').find((i) => i.saved === 'echo')?.folders).toEqual(['components']);
  });

  it('offers stock sounds as instruments, and only where instruments go', () => {
    const sound = {
      ...box('Keys/Piano.dawgcomponent', 'events', 'audio'),
      name: 'Piano',
      source: 'factory',
      sound: { category: 'Keys', description: 'Soft hammers', effects: false },
    } as SavedComponent;
    const all = [...saved, sound];
    const [item] = componentItems(all, 'instrument').filter((i) => i.stock);
    expect(item).toMatchObject({ saved: sound.file, name: 'Piano', vendor: 'Soft hammers', instrument: true, folders: ['sounds'], shelf: 'Keys' });
    expect(componentItems(all, 'effect').some((i) => i.stock)).toBe(false);
    expect(componentItems(all, 'any').some((i) => i.stock)).toBe(true);
    // An audio track's graph and a voice graph hold no instruments.
    expect(componentItems(all, 'any', false).some((i) => i.stock)).toBe(false);
    // Found by its category and its description too.
    expect(['piano', 'KEYS', 'soft ham', 'sound'].every((search) => matches(item, search))).toBe(true);
    expect(matches(item, 'brass')).toBe(false);
    // The user's own can't be mistaken for one.
    expect(componentItems(all, 'any').filter((i) => i.saved && !i.stock)).toHaveLength(3);
  });
});
