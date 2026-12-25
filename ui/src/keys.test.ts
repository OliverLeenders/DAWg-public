import { beforeEach, describe, expect, it, vi } from 'vitest';

const { dispatch, state } = vi.hoisted(() => ({
  dispatch: vi.fn(),
  state: { projectState: { open: true }, project: { metronome: false } },
}));
vi.mock('./store/store', () => ({ actions: {}, projectActions: {}, dispatch, useDawg: { getState: () => state } }));

import { sharedShortcut } from './keys';

const press = (key: string, ctrlKey = false) =>
  sharedShortcut({ key, ctrlKey, metaKey: false, shiftKey: false, code: '', preventDefault: () => {} } as KeyboardEvent);

describe('C', () => {
  beforeEach(() => {
    dispatch.mockClear();
    state.projectState.open = true;
  });

  it('toggles the metronome', () => {
    for (const metronome of [false, true]) {
      state.project.metronome = metronome;
      expect(press('c')).toBe(true);
      expect(dispatch).toHaveBeenLastCalledWith({ command: 'setMetronome', args: { enabled: !metronome } });
    }
  });

  it('leaves Ctrl+C to the view, and does nothing without a project', () => {
    expect(press('c', true)).toBe(false);
    state.projectState.open = false;
    expect(press('c')).toBe(false);
    expect(dispatch).not.toHaveBeenCalled();
  });
});
