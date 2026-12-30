import { FolderOpen, RotateCcw, Search } from 'lucide-react';
import { useState, type ReactNode } from 'react';
import * as bridge from '../bridge/bridge';
import type { GraphNode, Track } from '../bridge/protocol';
import { PATHS_MIME } from '../arrangement/importAudio';
import { dispatch, projectActions, reportError, useDawg } from '../store/store';
import { IconButton } from '../ui/controls';

/** Where a node's sound comes from, in a row over its picture: a choice of built-in ones, or a file's name, which a dropped
    sound replaces, with buttons to load one, to locate a missing one and to go back (the Oscillator's wavetable, Grains'
    recording). */
export function NodeFileSource({
  track,
  node,
  builtin,
  extra,
  drop,
  dialog,
  titles,
}: {
  track: Track;
  node: GraphNode;
  /** Shown without a file. */
  builtin: ReactNode;
  /** Shown at the row's end. */
  extra?: ReactNode;
  drop: 'oscillator.importTable' | 'grains.import';
  dialog: 'oscillator.importTableDialog' | 'grains.importDialog';
  titles: { drop: string; load: string; back: string };
}) {
  const files = useDawg((s) => s.project?.audioFiles);
  const [dropping, setDropping] = useState(false);
  const target = { trackId: track.id, nodeId: node.id };
  const fileId = node.fileId ?? 0;
  const file = fileId ? files?.[String(fileId)] : undefined;

  return (
    <div
      className={`osc-table ${dropping ? 'dropping' : ''}`}
      title={titles.drop}
      onDragOver={(e) => {
        if (!e.dataTransfer.types.includes(PATHS_MIME)) return;
        e.preventDefault();
        e.stopPropagation();
        setDropping(true);
      }}
      onDragLeave={() => setDropping(false)}
      onDrop={(e) => {
        setDropping(false);
        const paths = e.dataTransfer.getData(PATHS_MIME);
        if (!paths) return;
        e.preventDefault();
        e.stopPropagation();
        bridge.call(drop, { ...target, paths: JSON.parse(paths) as string[] }).catch(reportError);
      }}
    >
      {fileId === 0 ? (
        builtin
      ) : (
        <span className={`osc-table-name ${file === undefined ? 'missing' : ''}`} title={file?.path}>
          {file?.name ?? 'Missing file'}
        </span>
      )}
      {fileId !== 0 && file === undefined && (
        <IconButton title="Locate the missing file" onClick={() => projectActions.locateAudio(fileId)}>
          <Search size={12} />
        </IconButton>
      )}
      <IconButton title={titles.load} onClick={() => bridge.call(dialog, target).catch(reportError)}>
        <FolderOpen size={12} />
      </IconButton>
      {fileId !== 0 && (
        <IconButton title={titles.back} onClick={() => dispatch({ command: 'setNodeFile', args: { ...target, fileId: 0 } })}>
          <RotateCcw size={12} />
        </IconButton>
      )}
      {extra}
    </div>
  );
}
