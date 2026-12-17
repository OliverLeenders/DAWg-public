import type { Project, Track } from '../bridge/protocol';

// The mixer's strips in signal-flow order (docs/design/mixer.md, X2): the arrangement's order, except that a group's
// strip comes after its members, which feed it; then the returns, and the master on its own. A track with output
// tracks has no strip: it is only their header, and its outputs, Main included, are the strips
// (docs/design/multi-output-instruments.md, MO12).

export interface Strip {
  track: Track;
  /** The open groups whose bracket spans this strip, outermost first; an open group's own strip ends its bracket. */
  brackets: Track[];
}

export interface MixerLayout {
  strips: Strip[];
  returns: Strip[];
  master: Track | null;
  /** The group opened (docs/ui-review-2026-12-14.md, 2.2): its strip pinned at the left, its members the strips. */
  opened: Track | null;
  /** The groups from the top down to the one opened, it included: the mixer's path back. */
  path: Track[];
}

/** The strips in signal-flow order; with `open`, a group's members only, as if it were the whole mixer. */
export function mixerLayout(project: Project, open: number | null = null): MixerLayout {
  const members = new Map<number, Track[]>();
  const roots: Track[] = [];
  const headers = new Set<number>();
  for (const track of Object.values(project.tracks)) if (track.kind === 'output' && track.source) headers.add(track.source);

  for (const id of project.trackOrder) {
    const track = project.tracks[String(id)];
    if (!track || headers.has(track.id)) continue;
    if (track.parent && project.tracks[String(track.parent)]) members.set(track.parent, [...(members.get(track.parent) ?? []), track]);
    else roots.push(track);
  }

  const strips: Strip[] = [];
  const returns: Strip[] = [];

  const visit = (track: Track, enclosing: Track[]) => {
    if (track.kind === 'group' && !track.folded) {
      const inside = [...enclosing, track];
      for (const member of members.get(track.id) ?? []) visit(member, inside);
      strips.push({ track, brackets: inside });
      return;
    }
    strips.push({ track, brackets: enclosing });
  };

  const opened = open === null ? undefined : project.tracks[String(open)];
  if (opened?.kind === 'group' && !headers.has(opened.id)) {
    // Its members whether or not it's folded in the arrangement; the returns are another place in the song.
    for (const member of members.get(opened.id) ?? []) visit(member, []);
    const path: Track[] = [];
    for (let at: Track | undefined = opened; at; at = at.parent ? project.tracks[String(at.parent)] : undefined) path.unshift(at);
    return { strips, returns, master: project.master, opened, path };
  }

  for (const track of roots) {
    if (track.kind === 'return') returns.push({ track, brackets: [] });
    else visit(track, []);
  }
  return { strips, returns, master: project.master, opened: null, path: [] };
}

/** All strips left to right, the master last: the order arrow keys move through (X10). */
export const stripOrder = (layout: MixerLayout) => [
  ...(layout.opened ? [layout.opened.id] : []),
  ...layout.strips.map((s) => s.track.id),
  ...layout.returns.map((s) => s.track.id),
  ...(layout.master ? [layout.master.id] : []),
];
