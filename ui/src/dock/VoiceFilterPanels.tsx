import { ChoiceSlot, Knob, ParamField } from './Knob';
import type { PanelProps } from './panels';
import { Section } from './Section';

// The panels of Comb and Formant (docs/design/voice-instrument-roadmap.md, E2, E3).
//
// Comb: its mode, the pitch it is tuned to (semitones from C4, which Note Expression's pitch drives in a voice graph)
// with a fine offset, the amount fed forward or back, the loop's damping (dimmed when feeding forward) and the mix.
//
// Formant: the vowel, morphing from A through E, I and O to U, named under the knob by the nearest one; the shift that
// moves the formants up or down; the mix.

const VOWELS = ['A', 'E', 'I', 'O', 'U'];

/** The vowel nearest a Vowel position, 0 to 100 %. */
export function nearestVowel(position: number) {
  const index = Math.round((Math.min(100, Math.max(0, position)) / 100) * (VOWELS.length - 1));
  return VOWELS[index];
}

export function CombPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const knob = (id: string, label?: string) => <Knob track={track} node={node} param={param(id)} label={label} />;
  return (
    <div className="device-panel comb-panel">
      <div className="panel-sections">
        <Section label="Mode">
          <ChoiceSlot track={track} node={node} param={param('mode')} />
        </Section>
        <Section label="Pitch">
          {knob('pitch')}
          <div className="osc-fields">
            <ParamField track={track} node={node} param={param('fine')} />
          </div>
        </Section>
        <Section label="Comb">
          {knob('amount')}
          {knob('damping')}
          {knob('mix')}
        </Section>
      </div>
    </div>
  );
}

export function FormantPanel({ track, node, info }: PanelProps) {
  const param = (id: string) => info.params.find((p) => p.id === id)!;
  const vowel = nearestVowel(node.params.vowel ?? 0);
  return (
    <div className="device-panel formant-panel">
      <div className="panel-sections">
        <Section label={`Vowel ${vowel}`}>
          <Knob track={track} node={node} param={param('vowel')} />
          <Knob track={track} node={node} param={param('shift')} />
        </Section>
        <Section label="Output">
          <Knob track={track} node={node} param={param('mix')} />
        </Section>
      </div>
    </div>
  );
}
