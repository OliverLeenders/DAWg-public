import { useState } from 'react';
import type { GraphNode, Track } from '../bridge/protocol';
import { infoOf } from '../graph/nodeInfo';
import { findNode } from '../graph/voice';
import { useDawg } from '../store/store';
import { acceptsSource, assignSource, mappable } from './assign';
import { sourceDrag, useModulationUi } from './modulationStore';

// A modulation source dragged from the column onto any control of a parameter (docs/design/macros-and-modulation-column.md,
// MC13): a knob, a number field, or a value under a panel's graph such as a filter's cutoff. A control that takes drops
// over its whole body marks itself with data-mod-drop, so the parameter's label inside it leaves the drop to it.

export const MOD_DROP_ATTRIBUTE = 'data-mod-drop';

export interface ParamTarget {
  trackId: number;
  /** 0 for a track parameter, which takes no modulation. */
  nodeId: number;
  param: string;
}

/** The track and node a parameter is on, when a source can be dropped on it. */
export function droppable(target: ParamTarget): { track: Track; node: GraphNode } | null {
  if (target.nodeId === 0) return null;
  const s = useDawg.getState();
  const track = s.project?.master?.id === target.trackId ? s.project.master : s.project?.tracks[String(target.trackId)];
  const node = track ? findNode(track, target.nodeId) : undefined;
  if (!track || !node) return null;
  const param = infoOf(track.id, node, s.nodeTypes, s.nodes)?.params.find((p) => p.id === target.param);
  return param && mappable(node, param.modulatable) ? { track, node } : null;
}

/** Whether the source being dragged from the column can be dropped on the parameter, to mark it while the drag lasts. */
export function useDropTarget(target: ParamTarget) {
  return useModulationUi((s) => {
    if (s.dragging === null || s.dragging.trackId !== target.trackId) return false;
    const end = droppable(target);
    if (!end) return false;
    const param = infoOf(end.track.id, end.node, useDawg.getState().nodeTypes, useDawg.getState().nodes)?.params.find((p) => p.id === target.param);
    return !!param && acceptsSource(end.track, s.dragging, end.node, param.modulatable);
  });
}

/** Drop handlers for a parameter's control, and whether a source is over it. With `nested`, a control inside one that
    takes drops itself (a knob's label) leaves them to that one. */
export function useSourceDrop(target: ParamTarget, nested = false) {
  const [over, setOver] = useState(false);
  const leaves = (event: React.DragEvent) =>
    nested && !!(event.currentTarget as HTMLElement).parentElement?.closest(`[${MOD_DROP_ATTRIBUTE}]`);
  const handlers = {
    onDragOver: (event: React.DragEvent) => {
      if (!sourceDrag.current(event) || leaves(event) || !droppable(target)) return;
      event.preventDefault();
      event.dataTransfer.dropEffect = 'link';
      setOver(true);
    },
    onDragLeave: () => setOver(false),
    onDrop: (event: React.DragEvent) => {
      setOver(false);
      const source = sourceDrag.current(event);
      if (!source || leaves(event)) return;
      const end = droppable(target);
      if (!end) return;
      event.preventDefault();
      event.stopPropagation();
      assignSource(end.track, source, end.node, target.param);
    },
  };
  const marked = useDropTarget(target);
  return { over, marked, handlers };
}
