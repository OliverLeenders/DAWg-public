import { describe, expect, it } from 'vitest';
import type { AutomationLane, Clip, Project, Track } from '../bridge/protocol';
import { automatedUnder, lanesOf } from './layout';

const lane: AutomationLane = { id: 1, kind: 'gain', node: 0, param: '', points: [[960, 0.5, 0, 0]], active: true, height: 30 } as unknown as AutomationLane;
const track = {
  id: 1, name: '1', colour: '#7c8cff', kind: 'instrument', parent: 0, folded: false, height: 40, lanes: 1, lanesExpanded: false,
  automation: { '1': lane }, automationOrder: [1], automationExpanded: true, clips: {}, graph: { nodes: {}, connections: {} },
} as unknown as Track;
const project = { trackOrder: [1], tracks: { '1': track } } as unknown as Project;
const clip = (start: number, length: number) => ({ start, length, offset: 0, loopStart: 0, loopLength: 0 }) as Clip;

describe('the arrangement automation view', () => {
  it('shows an expanded track\'s lanes, and hides every one when off', () => {
    expect(lanesOf(project)[0].automation).toHaveLength(1);
    expect(lanesOf(project, false)[0].automation).toHaveLength(0);
    expect(lanesOf(project, false)[0].fullHeight).toBe(40);
  });

  it('marks a clip with an automation point inside it', () => {
    expect(automatedUnder(track, clip(0, 1920))).toBe(true);
    expect(automatedUnder(track, clip(1920, 1920))).toBe(false);
  });
});
