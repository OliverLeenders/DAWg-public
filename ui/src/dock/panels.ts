import type { ComponentType } from 'react';
import { NODE_TYPES, type GraphNode, type NodeTypeInfo, type Track } from '../bridge/protocol';
import { AdsrPanel } from './AdsrPanel';
import { PartialsPanel } from './PartialsPanel';
import { PipePanel } from './PipePanel';
import { ReedPanel } from './ReedPanel';
import { LipsPanel } from './LipsPanel';
import { ResonatorsPanel } from './ResonatorsPanel';
import { StagesPanel } from './StagesPanel';
import { StepsPanel } from './StepsPanel';
import { StringPanel } from './StringPanel';
import { BitCrusherPanel } from './BitCrusherPanel';
import { ClipperPanel } from './ClipperPanel';
import { CombPanel, FormantPanel } from './VoiceFilterPanels';
import { ComponentPanel } from './ComponentPanel';
import { ControllerPanel } from './ControllerPanel';
import { CurvePanel, MathPanel, QuantisePanel, RandomPanel, FollowerPanel, SlewPanel, VoiceInfoPanel } from './ModulationUtilityPanels';
import { CompressorPanel } from './CompressorPanel';
import { ConvolutionReverbPanel } from './ConvolutionReverbPanel';
import { DelayPanel } from './DelayPanel';
import { DrumSynthPanel } from './DrumSynthPanel';
import { EqPanel } from './EqPanel';
import { FeedbackPanel } from './FeedbackPanel';
import { FilterPanel } from './FilterPanel';
import { GatePanel } from './GatePanel';
import { LfoPanel } from './LfoPanel';
import { LimiterPanel } from './LimiterPanel';
import { LoopReverbPanel } from './LoopReverbPanel';
import { ArpeggiatorPanel, ChordPanel, NoteRepeatPanel, ScaleLockPanel } from './MidiEffectPanels';
import { NoisePanel } from './NoisePanel';
import { OscillatorPanel } from './OscillatorPanel';
import { OscilloscopePanel } from './OscilloscopePanel';
import { RingModPanel } from './RingModPanel';
import { StepSequencerPanel } from './StepSequencerPanel';
import { ChorusPanel, FlangerPanel, PhaserPanel } from './ModulationEffectPanels';
import { FrequencyShifterPanel } from './FrequencyShifterPanel';
import { GrainsPanel } from './GrainsPanel';
import { LowPassGatePanel } from './LowPassGatePanel';
import { OttPanel } from './OttPanel';
import { PitchShifterPanel } from './PitchShifterPanel';
import { RotaryPanel } from './RotaryPanel';
import { SamplerPanel } from './SamplerPanel';
import { SaturatorPanel } from './SaturatorPanel';
import { SpectrogramPanel } from './SpectrogramPanel';
import { BandSplitPanel, StereoSplitPanel } from './SplitPanels';
import { UtilityPanel } from './UtilityPanel';
import { VoiceInstrumentPanel } from './VoiceInstrumentPanel';
import { WaveshaperPanel } from './WaveshaperPanel';

// The graphical panels of the built-in effects (docs/design/phase11-faust-panels.md, P4), by node type.

export interface PanelProps {
  track: Track;
  node: GraphNode;
  info: NodeTypeInfo;
}

const PANELS: Record<string, ComponentType<PanelProps>> = {
  [NODE_TYPES.eq]: EqPanel,
  [NODE_TYPES.filter]: FilterPanel,
  [NODE_TYPES.saturator]: SaturatorPanel,
  [NODE_TYPES.clipper]: ClipperPanel,
  [NODE_TYPES.waveshaper]: WaveshaperPanel,
  [NODE_TYPES.bitcrusher]: BitCrusherPanel,
  [NODE_TYPES.delay]: DelayPanel,
  [NODE_TYPES.feedback]: FeedbackPanel,
  [NODE_TYPES.limiter]: LimiterPanel,
  [NODE_TYPES.sampler]: SamplerPanel,
  [NODE_TYPES.sampleVoice]: SamplerPanel,
  [NODE_TYPES.drumSynth]: DrumSynthPanel,
  [NODE_TYPES.compressor]: CompressorPanel,
  [NODE_TYPES.gate]: GatePanel,
  [NODE_TYPES.expander]: GatePanel,
  [NODE_TYPES.utility]: UtilityPanel,
  [NODE_TYPES.spectrogram]: SpectrogramPanel,
  [NODE_TYPES.oscilloscope]: OscilloscopePanel,
  [NODE_TYPES.loopReverb]: LoopReverbPanel,
  [NODE_TYPES.convolutionReverb]: ConvolutionReverbPanel,
  [NODE_TYPES.chorus]: ChorusPanel,
  [NODE_TYPES.flanger]: FlangerPanel,
  [NODE_TYPES.phaser]: PhaserPanel,
  [NODE_TYPES.rotary]: RotaryPanel,
  [NODE_TYPES.ott]: OttPanel,
  [NODE_TYPES.frequencyShifter]: FrequencyShifterPanel,
  [NODE_TYPES.pitchShifter]: PitchShifterPanel,
  [NODE_TYPES.lowPassGate]: LowPassGatePanel,
  [NODE_TYPES.lfo]: LfoPanel,
  [NODE_TYPES.adsr]: AdsrPanel,
  [NODE_TYPES.stages]: StagesPanel,
  [NODE_TYPES.steps]: StepsPanel,
  [NODE_TYPES.component]: ComponentPanel,
  [NODE_TYPES.arpeggiator]: ArpeggiatorPanel,
  [NODE_TYPES.chord]: ChordPanel,
  [NODE_TYPES.scaleLock]: ScaleLockPanel,
  [NODE_TYPES.noteRepeat]: NoteRepeatPanel,
  [NODE_TYPES.stepSequencer]: StepSequencerPanel,
  [NODE_TYPES.oscillator]: OscillatorPanel,
  [NODE_TYPES.noise]: NoisePanel,
  [NODE_TYPES.grains]: GrainsPanel,
  [NODE_TYPES.partials]: PartialsPanel,
  [NODE_TYPES.ringMod]: RingModPanel,
  [NODE_TYPES.comb]: CombPanel,
  [NODE_TYPES.resonators]: ResonatorsPanel,
  [NODE_TYPES.string]: StringPanel,
  [NODE_TYPES.pipe]: PipePanel,
  [NODE_TYPES.reed]: ReedPanel,
  [NODE_TYPES.lips]: LipsPanel,
  [NODE_TYPES.formant]: FormantPanel,
  [NODE_TYPES.voiceInstrument]: VoiceInstrumentPanel,
  [NODE_TYPES.controller]: ControllerPanel,
  [NODE_TYPES.random]: RandomPanel,
  [NODE_TYPES.math]: MathPanel,
  [NODE_TYPES.modCurve]: CurvePanel,
  [NODE_TYPES.quantise]: QuantisePanel,
  [NODE_TYPES.slew]: SlewPanel,
  [NODE_TYPES.voiceInfo]: VoiceInfoPanel,
  [NODE_TYPES.envelopeFollower]: FollowerPanel,
  [NODE_TYPES.bandSplit]: BandSplitPanel,
  [NODE_TYPES.stereoSplit]: StereoSplitPanel,
  [NODE_TYPES.stereoMerge]: StereoSplitPanel,
};

export const panelFor = (type: string): ComponentType<PanelProps> | null => PANELS[type] ?? null;
