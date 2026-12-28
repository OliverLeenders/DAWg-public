import { ChevronLeft, ChevronRight } from 'lucide-react';
import { useEffect, useMemo, useRef, useState } from 'react';
import type { GraphNode, Track } from '../bridge/protocol';
import { dispatch, newGestureId, reportError, useDawg } from '../store/store';
import { IconButton } from '../ui/controls';
import { ConfirmDialog } from './ConfirmDiscard';
import { PluginPicker, pickedComponent, type PickedNode } from './PluginPicker';
import { lanesOn, soundIndex, soundsInOrder, steppedSound } from './sounds';

/** A picked instrument: one of the sounds has a key and a name. */
type Picked = PickedNode & { key?: string; name?: string };

/** Whether the inspector shows an instrument as a sound: it has the name of one. */
export function useIsSound(instrument: GraphNode | null): boolean {
  const saved = useDawg((s) => s.savedComponents);
  return useMemo(() => instrument !== null && soundIndex(soundsInOrder(saved), instrument) >= 0, [saved, instrument]);
}

/**
 * A sound's name between two arrows (docs/design/sound-library.md, SL6). The arrows replace it with the one before or after it,
 * the name opens the list. However many are tried in a row, undo goes back to the first; any other edit in between starts a new
 * step. Render it with the track's id as its key, so that each track has a row of its own.
 */
export function SoundStepper({ track, instrument }: { track: Track; instrument: GraphNode }) {
  const saved = useDawg((s) => s.savedComponents);
  const sounds = useMemo(() => soundsInOrder(saved), [saved]);
  const gesture = useRef(newGestureId());
  // The sound on its way: a click before it arrives goes on from there, and only the last one asked for is put in.
  const [picked, setPicked] = useState<{ key: string; coming: boolean } | null>(null);
  const asked = useRef(0);
  const [list, setList] = useState<{ x: number; y: number } | null>(null);
  const [confirming, setConfirming] = useState<Picked | null>(null);

  useEffect(() => setPicked((p) => p && { ...p, coming: false }), [instrument.id]);

  const coming = picked?.coming ? sounds.findIndex((s) => s.key === picked.key) : -1;
  const index = coming >= 0 ? coming : soundIndex(sounds, instrument, picked?.key);
  const shown = sounds[index];
  const before = steppedSound(sounds, index, -1);
  const after = steppedSound(sounds, index, 1);
  const lanes = lanesOn(track, instrument);

  const put = (item: Picked) => {
    const turn = ++asked.current;
    if (item.key) setPicked({ key: item.key, coming: true });
    void pickedComponent(item)
      .then((component) => {
        if (turn !== asked.current) return;
        dispatch({ command: 'insertNode', args: { trackId: track.id, type: item.type, plugin: item.plugin, code: item.code, component } }, gesture.current);
      })
      .catch((error: unknown) => {
        if (turn === asked.current) setPicked(null);
        reportError(error);
      });
  };
  const choose = (item: Picked | undefined) => {
    if (!item) return;
    if (lanes > 0) setConfirming(item);
    else put(item);
  };
  const arrow = (to: (typeof sounds)[number] | undefined, which: 'Previous' | 'Next') => (
    <IconButton
      size="s"
      variant="ghost"
      aria-label={`${which} sound`}
      title={to ? `${which} sound: ${to.name} (${to.shelf})` : 'There is no other sound'}
      disabled={!to}
      onClick={() => choose(to)}
    >
      {which === 'Previous' ? <ChevronLeft size={13} /> : <ChevronRight size={13} />}
    </IconButton>
  );

  return (
    <>
      {arrow(before, 'Previous')}
      <button
        className="slot-name sound-name"
        title={shown ? `${shown.vendor} · ${shown.shelf}\nClick to choose another` : 'Click to choose another'}
        onClick={(e) => {
          const rect = e.currentTarget.getBoundingClientRect();
          setList({ x: rect.left, y: rect.bottom + 4 });
        }}
      >
        {shown?.name ?? instrument.component?.name}
      </button>
      {arrow(after, 'Next')}
      {list && (
        <PluginPicker
          kind="instrument"
          x={list.x}
          y={list.y}
          onClose={() => setList(null)}
          onPick={(item) => {
            setList(null);
            choose(item);
          }}
        />
      )}
      {confirming && (
        <ConfirmDialog
          title="Replace the sound and its automation?"
          message={`${lanes === 1 ? 'One automation lane controls' : `${lanes} automation lanes control`} “${instrument.component?.name}” and will go with it. Undo brings both back.`}
          confirmLabel="Replace"
          onDone={(confirmed) => {
            const item = confirming;
            setConfirming(null);
            if (confirmed) put(item);
          }}
        />
      )}
    </>
  );
}
