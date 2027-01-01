// Sound, made on the spot. There is none on the Moon, so this is what you would hear inside
// the suit: your breath, your boots, the jetpack, the rover's motor and the radio.
let context, master, volume = 0.6;
const parts = {};

export function setVolume(value) {
  volume = value;
  if (master) master.gain.setTargetAtTime(volume, context.currentTime, 0.05);
}

// For the radio, which has a volume of its own.
export const audio = () => ({ context });

export function startSound() {
  if (context) return context.resume();
  context = new AudioContext();
  master = new GainNode(context, { gain: volume });
  master.connect(new DynamicsCompressorNode(context)).connect(context.destination);
  const noise = context.createBuffer(1, context.sampleRate * 2, context.sampleRate), data = noise.getChannelData(0);
  for (let i = 0; i < data.length; i++) data[i] = Math.random() * 2 - 1;
  parts.noise = noise;
  const hiss = (type, frequency, Q) => {
    const source = new AudioBufferSourceNode(context, { buffer: noise, loop: true });
    const filter = new BiquadFilterNode(context, { type, frequency, Q }), gain = new GainNode(context, { gain: 0 });
    source.connect(filter).connect(gain).connect(master);
    source.start();
    return { filter, gain };
  };
  parts.breath = hiss("bandpass", 700, 1.2);
  parts.jet = hiss("lowpass", 420, 0.7);
  const motor = new OscillatorNode(context, { type: "sawtooth", frequency: 60 }), low = new BiquadFilterNode(context, { type: "lowpass", frequency: 260 });
  parts.motor = { motor, gain: new GainNode(context, { gain: 0 }) };
  motor.connect(low).connect(parts.motor.gain).connect(master);
  motor.start();
}

let steps = 0, breath = 0, last = 0;
export function updateSound({ jet, motor, step, effort }) {
  if (!context) return;
  const now = context.currentTime, dt = Math.min(0.1, now - last);
  last = now;
  parts.jet.gain.gain.setTargetAtTime(jet ? 0.5 : 0, now, 0.06);
  parts.motor.gain.gain.setTargetAtTime(motor < 0 ? 0 : 0.035 + motor * 0.09, now, 0.1);
  parts.motor.motor.frequency.setTargetAtTime(48 + Math.max(0, motor) * 130, now, 0.1);
  breath += dt * (1.5 + effort * 1.6);
  const wave = Math.sin(breath);
  parts.breath.gain.gain.setTargetAtTime(Math.max(0, Math.abs(wave) - 0.25) * (0.02 + 0.03 * effort), now, 0.05);
  parts.breath.filter.frequency.setTargetAtTime(wave > 0 ? 950 : 560, now, 0.08);
  if (step !== steps) {
    steps = step;
    const thud = new AudioBufferSourceNode(context, { buffer: parts.noise }), gain = new GainNode(context, { gain: 0.2 });
    thud.connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 190 })).connect(gain).connect(master);
    gain.gain.exponentialRampToValueAtTime(0.001, now + 0.13);
    thud.start(now, Math.random(), 0.15);
  }
}

// The laser: a tone that falls.
export function zap(loud) {
  if (!context) return;
  const at = context.currentTime, tone = new OscillatorNode(context, { type: "sawtooth", frequency: 1500 }), gain = new GainNode(context, { gain: loud });
  tone.connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 2600 })).connect(gain).connect(master);
  tone.frequency.exponentialRampToValueAtTime(190, at + 0.13);
  gain.gain.exponentialRampToValueAtTime(0.0005, at + 0.15);
  tone.start(at);
  tone.stop(at + 0.16);
}

// Something heavy, felt through the ground rather than heard.
export function blast(loud, seconds) {
  if (!context || loud < 0.02) return;
  const at = context.currentTime, rumble = new AudioBufferSourceNode(context, { buffer: parts.noise, loop: true });
  const low = new BiquadFilterNode(context, { type: "lowpass", frequency: 160 }), gain = new GainNode(context, { gain: loud * 1.6 });
  rumble.connect(low).connect(gain).connect(master);
  low.frequency.exponentialRampToValueAtTime(40, at + seconds);
  gain.gain.exponentialRampToValueAtTime(0.0005, at + seconds);
  rumble.start(at, Math.random());
  rumble.stop(at + seconds);
}

// Notes of the radio, such as [[660, 0], [880, 0.09]]: frequency and when.
export function play(notes, loud = 0.09) {
  if (!context) return;
  for (const [frequency, after] of notes) {
    const at = context.currentTime + after, tone = new OscillatorNode(context, { type: "triangle", frequency }), gain = new GainNode(context, { gain: 0 });
    tone.connect(gain).connect(master);
    gain.gain.setValueAtTime(0, at);
    gain.gain.linearRampToValueAtTime(loud, at + 0.01);
    gain.gain.exponentialRampToValueAtTime(0.0005, at + 0.35);
    tone.start(at);
    tone.stop(at + 0.4);
  }
}
