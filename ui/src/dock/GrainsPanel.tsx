import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import * as bridge from '../bridge/bridge';
import { NODE_TYPES } from '../bridge/protocol';
import { readTheme } from '../canvas/theme';
import { useCanvas } from '../canvas/useCanvas';
import { formatParam } from '../graph/params';
import { useDawg } from '../store/store';
import { usePeaksVersion } from '../timeline/peaks';
import { drawWave } from '../timeline/waveform';
import { GRAIN_SECONDS, grainsPerSecond, sprayShare } from './grains';
import { ChoiceSlot, Knob, ParamField, SlotToggle } from './Knob';
import { NodeFileSource } from './NodeFileSource';
import type { PanelProps } from './panels';
import { Section } from './Section';
import { useParam } from './useParam';

// The Grains panel (docs/design/grains.md, GR9): the recording, a built-in sound or a file loaded or dropped, with the place
// the grains come from as a line across it and how far they scatter as a band around it. Dragging across the picture moves the
// Position. Beside it, where the cloud moves, what its grains are like, their pitch, how they scatter, and the seed that makes a
// note's cloud the same on every play unless it's new per play.

export function GrainsPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  const field = (id: string, label?: string) => <ParamField track={track} node={node} param={param(id)} label={label} />;
  return (
    <div className="device-panel osc-panel grains-panel dense-controls">
      <div className="osc-main">
        <NodeFileSource
          track={track}
          node={node}
          builtin={<ChoiceSlot track={track} node={node} param={param('sound')} />}
          drop="grains.import"
          dialog="grains.importDialog"
          titles={{ drop: 'Drop a recording here', load: 'Load a recording', back: 'Back to the built-in sounds' }}
        />
        <GrainsWave track={track} node={node} info={info} />
      </div>
      <div className="panel-sections osc-sections">
        <Section label="Place">
          {knob('position')}
          {knob('speed')}
          <SlotToggle
            track={track}
            node={node}
            param={param('free')}
            label="Free"
            hint="A note goes on where the last one left off instead of starting at the Position"
          />
        </Section>
        <Section label="Grain">
          {knob('size')}
          {knob('density')}
          <ChoiceSlot track={track} node={node} param={param('shape')} />
        </Section>
        <Section label="Pitch">
          {knob('pitch')}
          {field('root')}
          {field('fine')}
        </Section>
        <Section label="Scatter">
          {knob('spray')}
          {knob('jitter')}
          {knob('spread')}
          {knob('reverse')}
        </Section>
        <Section label="Scatter pitch">
          {knob('pitchSpray', 'Range')}
          <ChoiceSlot track={track} node={node} param={param('pitchSteps')} label="Steps" />
        </Section>
        <Section label="Output">
          {knob('level')}
          {field('seed')}
          <SlotToggle track={track} node={node} param={param('newPerPlay')} label="New" />
        </Section>
      </div>
    </div>
  );
}

/** A built-in sound's peaks, from the engine, which has them once it has worked the sound out: asked again until then. */
function useBuiltinPeaks(sound: number | null) {
  const [peaks, setPeaks] = useState<{ sound: number; values: number[] } | null>(null);
  useEffect(() => {
    if (sound === null || !bridge.isConnected()) return;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let shown = true;
    const ask = (triesLeft: number) =>
      bridge
        .call('nodes.response', { type: NODE_TYPES.grains, params: { sound } })
        .then((picture) => {
          if (!shown) return;
          if (picture) setPeaks({ sound, values: picture.y });
          else if (triesLeft > 0) timer = setTimeout(() => void ask(triesLeft - 1), 400);
        })
        .catch(() => {});
    void ask(25);
    return () => {
      shown = false;
      clearTimeout(timer);
    };
  }, [sound]);
  return peaks !== null && peaks.sound === sound ? peaks.values : null;
}

/** The recording, with the Position and the Spray around it; a drag across moves the Position. */
function GrainsWave({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const canvas = useCanvas();
  const version = usePeaksVersion((s) => s.version);
  const files = useDawg((s) => s.project?.audioFiles);
  const position = useParam(track, node, param('position'));
  const spray = useParam(track, node, param('spray'));
  const size = useParam(track, node, param('size'));
  const density = useParam(track, node, param('density'));
  const drag = useRef<{ x: number; value: number; fine: boolean; last: number } | null>(null);
  const file = node.fileId ? files?.[String(node.fileId)] : undefined;
  const peaks = useBuiltinPeaks(node.fileId ? null : Math.round(node.params.sound ?? param('sound').default));
  const seconds = file ? Math.min(file.frames / file.sampleRate, GRAIN_SECONDS.file) : GRAIN_SECONDS.builtin;
  const cut = file !== undefined && file.frames / file.sampleRate > GRAIN_SECONDS.file;

  useLayoutEffect(() => {
    const ctx = canvas.context();
    const { width, height } = canvas.size;
    if (!ctx || width < 4 || height < 4) return;
    const theme = readTheme();
    ctx.fillStyle = theme.lcd;
    ctx.fillRect(0, 0, width, height);
    const top = 16;
    const mid = (top + height) / 2;
    const half = (height - top) / 2 - 3;
    const at = position.value / 100;
    const reach = sprayShare(spray.value, seconds);
    const from = Math.max(0, at - reach) * width;
    ctx.globalAlpha = 0.16;
    ctx.fillStyle = theme.accent;
    ctx.fillRect(from, 0, Math.max(2, Math.min(1, at + reach) * width - from), height);
    ctx.globalAlpha = 0.85;

    if (file) {
      const frames = seconds * file.sampleRate;
      drawWave(
        ctx,
        { source: { fileId: file.id }, frames: file.frames, x0: 0, x1: width, frameAt: (x) => (x * frames) / width, mid, half, top, bottom: height },
        theme.accent,
      );
    } else if (peaks) {
      const highest = Math.max(1e-6, ...peaks);
      for (let x = 0; x < width; x++) {
        const tall = Math.max(0.5, (half * peaks[Math.min(peaks.length - 1, Math.floor((x / width) * peaks.length))]) / highest);
        ctx.fillRect(x, mid - tall, 1, 2 * tall);
      }
    }

    ctx.globalAlpha = 1;
    ctx.fillStyle = theme.text;
    ctx.fillRect(Math.min(width - 1, Math.round(at * width)), 0, 1, height);
  });

  const end = () => {
    if (!drag.current) return;
    drag.current = null;
    position.end();
  };

  return (
    <div
      className="osc-wave draggable"
      title="Drag across to move the Position (Shift: fine)"
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture(e.pointerId);
        drag.current = { x: e.clientX, value: position.value, fine: e.shiftKey, last: position.value };
        position.begin();
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d) return;
        if (e.shiftKey !== d.fine) Object.assign(d, { x: e.clientX, value: d.last, fine: e.shiftKey });
        const across = e.currentTarget.getBoundingClientRect().width * (d.fine ? 10 : 1);
        d.last = Math.min(100, Math.max(0, d.value + (100 * (e.clientX - d.x)) / Math.max(1, across)));
        position.drag(d.last);
      }}
      onPointerUp={end}
      onPointerCancel={end}
      onLostPointerCapture={end}
    >
      <canvas ref={canvas.ref} data-peaks={version} className="panel-canvas" />
      <span className="osc-wave-label left">{formatParam(param('position'), position.value)}</span>
      <span className="osc-wave-label" title={cut ? 'Grains uses the first minute of a file' : undefined}>
        {cut ? 'first minute · ' : ''}
        {grainsPerSecond(size.value, density.value)} grains/s
      </span>
    </div>
  );
}
