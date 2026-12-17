import type { GraphNode, Track } from '../bridge/protocol';
import { useDawg } from '../store/store';

// A Voice Instrument's voice lights (docs/ui-review-2026-12-14.md, 1.3), in its card and in the voice graph's header.

/** What each voice light's state means, by the engine's VoiceState (Telemetry.voiceStates). */
const VOICE_STATES = ['free', 'held', 'releasing', 'choking'] as const;

/** A light per voice: lit while its note is held, dim while it releases, red while it fades out because its note was
    choked or its voice stolen, and dark while free. */
export function VoiceLights({ track, node }: { track: Track; node: GraphNode }) {
  // A string, so the lights redraw only when a state changes, not on every telemetry poll.
  const states = useDawg((s) => (s.telemetry.voiceStates?.[`${track.id}:${node.id}`] ?? []).join(''));
  if (states.length === 0) return null;
  return (
    <div
      className="voice-lights"
      role="img"
      aria-label={`${[...states].filter((c) => c !== '0').length} of ${states.length} voices playing`}
      title="Each voice: lit while its note is held, dim while it releases, red when its note is choked or its voice stolen"
    >
      {[...states].map((c, i) => (
        <span key={i} className={`voice-light ${VOICE_STATES[Number(c)] ?? 'free'}`} />
      ))}
    </div>
  );
}
