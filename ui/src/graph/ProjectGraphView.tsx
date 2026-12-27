import {
  BaseEdge,
  Background,
  BackgroundVariant,
  Controls,
  EdgeLabelRenderer,
  getBezierPath,
  Handle,
  MiniMap,
  Position,
  ReactFlow,
  useReactFlow,
  useStore,
  type Edge,
  type EdgeProps,
  type Node,
  type NodeProps,
} from '@xyflow/react';
import { AudioLines, ChevronDown, ChevronRight, Crown, Folder, Piano, Power, Split, Trash2, Undo2 } from 'lucide-react';
import { memo, useMemo, useRef, useState, type CSSProperties } from 'react';
import { dispatch, useDawg } from '../store/store';
import { ui, useUi } from '../store/uiStore';
import type { Track } from '../bridge/protocol';
import { isModulationSource, nodeName, trackChain } from '../components/chain';
import { Meter } from '../components/Meter';
import { DragNumber } from '../components/DragNumber';
import { MenuItem } from '../components/MenuItem';
import { sendTarget, useSendLevel } from '../components/SendsInspector';
import { gainTaper, useTrackValues } from '../dock/TrackFader';
import { touchProps, trackTarget } from '../automation/touch';
import { Button } from '../ui/controls';
import { Menu } from '../ui/overlays';
import { chainLine, flowThrough, keepUnchanged, NODE_WIDTH, portY, projectGraph, routeDrop, type ProjectCable, type ProjectGraph, type ProjectNode } from './projectGraph';

// The project graph (docs/design/project-graph.md): the graph view's level above the tracks. A node per track, the
// routing as cables, group frames, all laid out from the model (PG4); a double-click or the chain line opens a track's
// graph (PG6). Routing is edited by drawing cables (routeDrop, PG7): from Sends to a return or a Sidechain port adds a send,
// from Out to a group or the master moves the track. A send's chip drags its level; a send selected by a click goes with
// Delete, and its right-click menu has the rest.

const ZOOMED_OUT = 0.6;

const KIND_ICON = { instrument: Piano, audio: AudioLines, group: Folder, return: Undo2, output: Split, master: Crown } as const;
const KIND_NAME = { instrument: 'Instrument track', audio: 'Audio track', group: 'Group', return: 'Return', output: 'Output track', master: 'Master' } as const;

interface TrackData extends Record<string, unknown> {
  node: ProjectNode;
  /** Lit with the hovered or selected node's flow, or faded outside it (PG8). */
  shade: 'lit' | 'faded' | null;
  selected: boolean;
}

interface FrameData extends Record<string, unknown> {
  track: Track;
  shade: 'faded' | null;
}

type TrackFlowNode = Node<TrackData, 'track'>;
type FrameFlowNode = Node<FrameData, 'frame'>;

/** The inserts as names: the instrument and effects of a simple chain, else the graph's sound-making nodes. */
function insertNames(track: Track, types: Parameters<typeof nodeName>[1]): string[] {
  const chain = trackChain(track);
  if (chain) return [...(chain.instrument ? [chain.instrument] : []), ...chain.effects].map((n) => nodeName(n, types));
  const fixed = new Set(['dawg.sequencer', 'dawg.trackOutput', 'dawg.audioPlayer', 'dawg.mixInput', 'dawg.busOutput']);
  return Object.values(track.graph.nodes)
    .filter((n) => !fixed.has(n.type) && !isModulationSource(n))
    .sort((a, b) => a.x - b.x)
    .map((n) => nodeName(n, types));
}

const TrackNodeView = memo(function TrackNodeView({ data }: NodeProps<TrackFlowNode>) {
  const { node, shade, selected } = data;
  const { track } = node;
  const types = useDawg((s) => s.nodeTypes);
  const { gainDb } = useTrackValues(track);
  const id = String(track.id);
  const left = useDawg((s) => s.telemetry.meters?.[id]?.[0] ?? 0);
  const right = useDawg((s) => s.telemetry.meters?.[id]?.[1] ?? 0);
  const Icon = KIND_ICON[track.kind];
  const names = insertNames(track, types);
  const name = track.kind === 'master' ? 'Master' : track.name;

  return (
    <div
      className={`graph-node project-node ${selected ? 'selected' : ''} ${shade ?? ''}`}
      style={{ width: NODE_WIDTH, height: node.height, '--track-colour': track.colour } as CSSProperties}
    >
      <div className="graph-node-face">
        <span>{name}</span>
      </div>
      <div className="project-node-header">
        <Icon size={12} className="project-node-kind" aria-label={KIND_NAME[track.kind]} />
        <span className="graph-node-name" title={name}>
          {name}
        </span>
        {track.kind === 'group' && (
          <button
            className="project-node-fold nodrag"
            title={track.folded ? 'Unfold: show the tracks inside' : 'Fold: hide the tracks inside'}
            aria-label={track.folded ? 'Unfold' : 'Fold'}
            onClick={(e) => {
              e.stopPropagation();
              dispatch({ command: 'setTrackFolded', args: { id: track.id, folded: !track.folded } });
            }}
            onDoubleClick={(e) => e.stopPropagation()}
          >
            {track.folded ? <ChevronRight size={12} /> : <ChevronDown size={12} />}
          </button>
        )}
        {track.kind !== 'master' && (
          <span className="project-node-switches">
            <button
              className={`project-node-switch mute nodrag ${track.mute ? 'on' : ''}`}
              title={track.mute ? 'Muted (click to unmute)' : 'Mute'}
              aria-pressed={track.mute}
              onClick={(e) => {
                e.stopPropagation();
                dispatch({ command: 'setTrackSwitches', args: { id: track.id, mute: !track.mute } });
              }}
              onDoubleClick={(e) => e.stopPropagation()}
            >
              M
            </button>
            <button
              className={`project-node-switch solo nodrag ${track.solo ? 'on' : ''}`}
              title={track.solo ? 'Soloed (click to unsolo)' : 'Solo'}
              aria-pressed={track.solo}
              onClick={(e) => {
                e.stopPropagation();
                dispatch({ command: 'setTrackSwitches', args: { id: track.id, solo: !track.solo } });
              }}
              onDoubleClick={(e) => e.stopPropagation()}
            >
              S
            </button>
          </span>
        )}
      </div>
      <div className="project-node-content">
        <div className="project-node-level">
          <Meter className="project-node-meter" left={left} right={right} title="Track level" />
          <span className="project-node-gain-wrap" onDoubleClick={(e) => e.stopPropagation()}>
            <DragNumber
              className="project-node-gain nodrag nopan"
              value={gainDb}
              min={-96}
              max={12}
              quantum={0.1}
              taper={gainTaper}
              resetValue={0}
              title="Gain: drag, double-click for 0 dB"
              format={(v) => (v <= -96 ? '−∞ dB' : `${v > 0 ? '+' : ''}${v.toFixed(1)} dB`)}
              onChange={(value, gesture) => dispatch({ command: 'setTrackGain', args: { id: track.id, gainDb: value } }, gesture)}
              {...touchProps(track.id, trackTarget('gain'))}
            />
          </span>
        </div>
        <button
          className="project-node-chain nodrag"
          title={names.length ? `${names.join(', ')}: open the track's graph` : "Open the track's graph"}
          onClick={(e) => {
            e.stopPropagation();
            ui.openTrackGraph(track.id);
          }}
        >
          {node.folded ? `${node.folded} track${node.folded === 1 ? '' : 's'} folded` : chainLine(names) || 'No inserts'}
        </button>
      </div>
      {node.inputs.map((port, index) => (
        <div key={port.handle} className="project-port in" style={{ top: portY(index) - 9 }}>
          <Handle type="target" position={Position.Left} id={port.handle} className="graph-handle" isConnectableStart={false} style={{ top: 9 }} />
          {port.label}
        </div>
      ))}
      {node.outputs.map((port, index) => (
        <div key={port.handle} className="project-port out" style={{ top: portY(index) - 9 }}>
          {port.label}
          <Handle
            type="source"
            position={Position.Right}
            id={port.handle}
            className="graph-handle"
            isConnectable={port.handle === 'out' || port.handle === 'sends'}
            isConnectableEnd={false}
            title={port.handle === 'sends' ? 'Drag to a return or a Sidechain port to add a send' : port.handle === 'out' ? 'Drag to a group to move the track into it, or to the master' : undefined}
            style={{ top: 9 }}
          />
        </div>
      ))}
    </div>
  );
}, (a, b) => a.data.node === b.data.node && a.data.shade === b.data.shade && a.data.selected === b.data.selected);

function FrameView({ data }: NodeProps<FrameFlowNode>) {
  return (
    <div className={`project-frame ${data.shade ?? ''}`} style={{ '--track-colour': data.track.colour } as CSSProperties}>
      <span className="project-frame-name">{data.track.name}</span>
    </div>
  );
}

const nodeTypes = { track: TrackNodeView, frame: FrameView };

interface SendData extends Record<string, unknown> {
  cable: ProjectCable;
}

/** A send on its own: a dashed cable with its level as a chip that drags (PG7), "pre" when before the fader. */
function SendEdge({ id, sourceX, sourceY, targetX, targetY, sourcePosition, targetPosition, data, selected }: EdgeProps<Edge<SendData>>) {
  const [path, labelX, labelY] = getBezierPath({ sourceX, sourceY, targetX, targetY, sourcePosition, targetPosition });
  const ref = data!.cable.send!;
  const track = useDawg((s) => s.project?.tracks[String(ref.trackId)]);
  const send = track?.sends[String(ref.sendId)];
  return (
    <>
      <BaseEdge id={id} path={path} interactionWidth={14} />
      {track && send && (
        <EdgeLabelRenderer>
          <div
            className={`project-send-chip nodrag nopan ${selected ? 'selected' : ''} ${send.active ? '' : 'off'}`}
            style={{ transform: `translate(-50%, -50%) translate(${labelX}px, ${labelY}px)` }}
          >
            <SendLevel track={track} send={send} />
            {send.preFader && <span className="project-send-pre">pre</span>}
          </div>
        </EdgeLabelRenderer>
      )}
    </>
  );
}

function SendLevel({ track, send }: { track: Track; send: Track['sends'][string] }) {
  const level = useSendLevel(track, send);
  return (
    <DragNumber
      className="project-send-level"
      value={level}
      min={-96}
      max={12}
      quantum={0.1}
      taper={gainTaper}
      resetValue={0}
      title="Send level: drag, double-click for 0 dB"
      format={(v) => (v <= -96 ? '−∞' : `${v > 0 ? '+' : ''}${v.toFixed(1)} dB`)}
      onChange={(levelDb, gesture) => dispatch({ command: 'setSend', args: { trackId: track.id, sendId: send.id, levelDb } }, gesture)}
      {...touchProps(track.id, sendTarget(send))}
    />
  );
}

const edgeTypes = { send: SendEdge };

const dbText = (db: number) => (db <= -60 ? '−∞ dB' : `${db > 0 ? '+' : db < 0 ? '−' : ''}${Math.abs(Math.round(db * 10) / 10)} dB`);

/** A send's chip (PG3): its level, and "pre" when it is before the fader; bundled ones say how many. */
function chipOf(cable: ProjectCable): string | undefined {
  if (cable.kind !== 'send' && cable.kind !== 'key') return cable.count && cable.count > 1 ? `${cable.count} tracks` : undefined;
  if (cable.count && cable.count > 1) return `${cable.count} sends`;
  if (cable.levelDb === undefined) return undefined;
  return `${dbText(cable.levelDb)}${cable.preFader ? ' pre' : ''}${cable.active === false ? ' off' : ''}`;
}

export function ProjectGraphCanvas() {
  const project = useDawg((s) => s.project);
  const types = useDawg((s) => s.nodeTypes);
  const statuses = useDawg((s) => s.nodes);
  const selectedTrackId = useUi((s) => s.selectedTrackId);
  const [hovered, setHovered] = useState<number | null>(null);
  const [selectedCable, setSelectedCable] = useState<string | null>(null);
  const [cableMenu, setCableMenu] = useState<{ cable: ProjectCable; x: number; y: number } | null>(null);
  const [problem, setProblem] = useState<string | null>(null);
  const flow = useReactFlow();
  const zoomedOut = useStore((s) => (s.transform[2] < ZOOMED_OUT ? Math.round(s.transform[2] * 20) / 20 : null));

  // Laid out at every change of the project, but what comes out the same keeps its identity, so an edit draws only the
  // tracks it changes. Meters render inside the nodes.
  const previous = useRef<ProjectGraph | null>(null);
  const graph = useMemo(() => {
    const next = project ? projectGraph(project, (n) => nodeName(n, types), statuses) : null;
    previous.current = next && keepUnchanged(previous.current, next);
    return previous.current;
  }, [project, types, statuses]);

  // Hovering lights the hovered node's flow; otherwise the selected track's (PG8).
  const focus = hovered ?? (graph?.nodes.some((n) => n.track.id === selectedTrackId) ? selectedTrackId : null);
  const lit = useMemo(() => (graph && focus !== null ? flowThrough(graph.cables, focus) : null), [graph, focus]);

  const nodes = useMemo<Array<TrackFlowNode | FrameFlowNode>>(() => {
    if (!graph) return [];
    const frames: FrameFlowNode[] = graph.frames.map((frame) => ({
      id: `frame:${frame.track.id}`,
      type: 'frame',
      position: { x: frame.x, y: frame.y },
      width: frame.width,
      height: frame.height,
      style: { width: frame.width, height: frame.height },
      zIndex: -10 + frame.depth,
      selectable: false,
      draggable: false,
      focusable: false,
      data: { track: frame.track, shade: lit && !lit.nodes.has(frame.track.id) ? 'faded' : null },
    }));
    const tracks: TrackFlowNode[] = graph.nodes.map((node) => ({
      id: String(node.track.id),
      type: 'track',
      position: { x: node.x, y: node.y },
      width: NODE_WIDTH,
      height: node.height,
      draggable: false,
      selectable: false,
      data: {
        node,
        shade: lit ? (lit.nodes.has(node.track.id) ? 'lit' : 'faded') : null,
        selected: node.track.id === selectedTrackId,
      },
    }));
    return [...frames, ...tracks];
  }, [graph, lit, selectedTrackId]);

  const edges = useMemo<Edge[]>(() => {
    if (!graph) return [];
    return graph.cables.map((cable) => {
      const faded = lit ? !lit.cables.has(cable.id) : false;
      const className = `project-cable ${cable.kind} ${cable.active === false ? 'off' : ''} ${faded ? 'faded' : lit ? 'lit' : ''}`;
      if (cable.send)
        return {
          id: cable.id,
          type: 'send',
          source: String(cable.from),
          sourceHandle: cable.fromHandle,
          target: String(cable.to),
          targetHandle: cable.toHandle,
          selected: cable.id === selectedCable,
          focusable: false,
          className,
          data: { cable },
        };
      const label = chipOf(cable);
      return {
        id: cable.id,
        source: String(cable.from),
        sourceHandle: cable.fromHandle,
        target: String(cable.to),
        targetHandle: cable.toHandle,
        selectable: false,
        focusable: false,
        className,
        label,
        labelShowBg: true,
        labelBgPadding: [4, 2] as [number, number],
        labelBgBorderRadius: 3,
      };
    });
  }, [graph, lit, selectedCable]);

  // Opening shows the selected track's flow, readable, rather than the whole project shrunk (Fit graph shows that).
  const [opening] = useState(() => ({
    minZoom: 0.6,
    maxZoom: 1,
    padding: 0.15,
    ...(lit ? { nodes: [...lit.nodes].map((id) => ({ id: String(id) })) } : {}),
  }));

  if (!project || !graph) return <p className="empty">No project open.</p>;
  const empty = project.trackOrder.length === 0;
  const cableById = (id: string | null) => graph.cables.find((c) => c.id === id && c.send);
  const removeSend = (cable: ProjectCable | undefined) => {
    if (!cable?.send) return;
    dispatch({ command: 'removeSend', args: cable.send });
    setSelectedCable(null);
  };
  const setSend = (cable: ProjectCable, args: { preFader?: boolean; active?: boolean }) =>
    cable.send && dispatch({ command: 'setSend', args: { ...cable.send, ...args } });
  const drop = (c: { source: string | null; sourceHandle?: string | null; target: string | null; targetHandle?: string | null }) =>
    routeDrop(project, { track: Number(c.source), handle: c.sourceHandle ?? '' }, { track: Number(c.target), handle: c.targetHandle ?? '' });

  return (
    <div
      className={`graph-canvas project-graph ${zoomedOut !== null ? 'zoomed-out' : ''}`}
      style={zoomedOut !== null ? ({ '--graph-zoom': Math.max(zoomedOut, 0.2) } as CSSProperties) : undefined}
      tabIndex={0}
      onKeyDown={(e) => {
        if ((e.key === 'Delete' || e.key === 'Backspace') && selectedCable && !(e.target instanceof HTMLInputElement)) {
          e.preventDefault();
          removeSend(cableById(selectedCable));
        } else if (e.key === 'Escape') setSelectedCable(null);
      }}
    >
      <ReactFlow
        role="application"
        aria-label="Project routing"
        nodes={nodes}
        edges={edges}
        nodeTypes={nodeTypes}
        edgeTypes={edgeTypes}
        colorMode="dark"
        fitView
        fitViewOptions={opening}
        minZoom={0.2}
        maxZoom={2}
        nodesDraggable={false}
        elementsSelectable={false}
        isValidConnection={(c) => 'command' in drop(c)}
        onConnect={(c) => {
          const result = drop(c);
          if ('command' in result) dispatch(result.command);
        }}
        onConnectStart={() => setProblem(null)}
        onConnectEnd={(_e, state) => {
          // Let go on a port that refuses: say why (the cursor already showed it couldn't go there).
          if (state.isValid || !state.fromHandle || !state.toHandle) return setProblem(null);
          const result = drop({ source: state.fromHandle.nodeId, sourceHandle: state.fromHandle.id, target: state.toHandle.nodeId, targetHandle: state.toHandle.id });
          setProblem('refused' in result ? result.refused : null);
        }}
        onEdgeClick={(_e, edge) => setSelectedCable(edge.type === 'send' ? edge.id : null)}
        onEdgeContextMenu={(e, edge) => {
          const cable = cableById(edge.id);
          if (!cable) return;
          e.preventDefault();
          setSelectedCable(cable.id);
          setCableMenu({ cable, x: e.clientX, y: e.clientY });
        }}
        onPaneClick={() => {
          setSelectedCable(null);
          setProblem(null);
        }}
        deleteKeyCode={null}
        // The nodes don't drag, so the pane would take a double-click on one as its own zoom.
        zoomOnDoubleClick={false}
        proOptions={{ hideAttribution: true }}
        onNodeMouseEnter={(_e, node) => node.type === 'track' && setHovered(Number(node.id))}
        onNodeMouseLeave={(_e, node) => node.type === 'track' && setHovered(null)}
        onNodeClick={(_e, node) => node.type === 'track' && ui.selectTrack(Number(node.id))}
        onNodeDoubleClick={(_e, node) => node.type === 'track' && ui.openTrackGraph(Number(node.id))}
      >
        <Background variant={BackgroundVariant.Dots} gap={20} size={1} />
        <Controls showInteractive={false} />
        <MiniMap pannable zoomable className="graph-minimap" />
      </ReactFlow>
      {empty && <p className="project-graph-hint">Add a track to see its routing</p>}
      {problem && <div className="graph-problem">{problem}</div>}
      {cableMenu && (
        <Menu onClose={() => setCableMenu(null)} at={{ x: cableMenu.x, y: cableMenu.y }} onClick={() => setCableMenu(null)}>
          <MenuItem
            label="Pre-fader"
            checked={!!cableMenu.cable.preFader}
            title="Before the track's fader, so the fader doesn't change what it sends"
            onClick={() => setSend(cableMenu.cable, { preFader: !cableMenu.cable.preFader })}
          />
          <MenuItem
            icon={Power}
            label={cableMenu.cable.active === false ? 'Turn on' : 'Turn off'}
            onClick={() => setSend(cableMenu.cable, { active: cableMenu.cable.active === false })}
          />
          <MenuItem icon={Trash2} label="Remove send" shortcut="Del" danger onClick={() => removeSend(cableMenu.cable)} />
        </Menu>
      )}
      <div className="graph-actions">
        <Button onClick={() => flow.fitView({ padding: 0.2, duration: 180, maxZoom: 1 })}>Fit graph</Button>
      </div>
    </div>
  );
}
