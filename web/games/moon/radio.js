// The crew's radio. What someone says goes to the server, which passes it on to those it is meant
// for and keeps nothing. It is 8000 samples a second of 4-bit ADPCM, 32 kbit/s: any browser can
// do that, and it sounds like a radio.
import { audio } from "/games/moon/sound.js";

const rate = 8000, samples = 480, tail = 200;  // samples in a piece of 60 ms; ms still sent after letting go
const size = 4 + samples / 2;

// ---- ADPCM: each sample as a step up or down from the one before ----

const steps = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767];
const turns = [-1, -1, -1, -1, 2, 4, 6, 8];
const within = (value, low, high) => Math.max(low, Math.min(high, value));

function follow(state, code) {
  const step = steps[state.index];
  let change = step >> 3;
  if (code & 4) change += step;
  if (code & 2) change += step >> 1;
  if (code & 1) change += step >> 2;
  state.value = within(state.value + (code & 8 ? -change : change), -32768, 32767);
  state.index = within(state.index + turns[code & 7], 0, 88);
}
// Every piece starts with where it is, so that a lost one spoils nothing after it.
export function encode(piece, state) {
  const out = new Uint8Array(size), view = new DataView(out.buffer);
  view.setInt16(0, state.value, true);
  out[2] = state.index;
  for (let i = 0; i < samples; i++) {
    const step = steps[state.index];
    let off = Math.round(within(piece[i], -1, 1) * 32767) - state.value, code = 0;
    if (off < 0) code = 8, off = -off;
    if (off >= step) code |= 4, off -= step;
    if (off >= step >> 1) code |= 2, off -= step >> 1;
    if (off >= step >> 2) code |= 1;
    follow(state, code);
    out[4 + (i >> 1)] |= code << (i & 1) * 4;
  }
  return out;
}
export function decode(bytes) {
  const state = { value: new DataView(bytes.buffer, bytes.byteOffset).getInt16(0, true), index: Math.min(88, bytes[2]) };
  return Float32Array.from({ length: samples }, (_, i) => {
    follow(state, bytes[4 + (i >> 1)] >> (i & 1) * 4 & 15);
    return state.value / 32768;
  });
}

// ---- who to talk to ----

// Friends and muted people are remembered by the number of their account, as callsigns can change hands.
const saved = (() => { try { return JSON.parse(localStorage.getItem("moon-radio")) ?? {}; } catch { return {}; } })();
export const settings = { mic: "hold", to: "all", hear: "all", space: "on", volume: 0.9, friends: {}, muted: {}, ...saved };
let crew = [], me = 0, sent = "", link = null, changed = () => {};

export function setUp(options) { ({ link, changed } = options); }
export function save() {
  localStorage.setItem("moon-radio", JSON.stringify(settings));
  if (parts) parts.volume.gain.value = settings.volume;
  if (settings.mic === "off") closeMic();
  tellServer();
  changed();
}
const bits = (people) => people.reduce((all, { id }) => (all | 1 << id - 1) >>> 0, 0);
const others = () => crew.filter(({ id }) => id !== me);
export const reached = () => others().filter(({ account }) => settings.to === "all" || settings.friends[account]);
function tellServer() {
  if (!link || !me) return;
  const all = settings.hear === "all", muted = ({ account }) => settings.muted[account];
  const message = [(settings.to === "all" ? 1 : 0) | (all ? 2 : 0), bits(reached()),
    bits(others().filter((person) => all ? muted(person) : settings.friends[person.account] && !muted(person)))];
  if (String(message) === sent) return;
  sent = String(message);
  link.settings(...message);
}
export function setCrew(list, id) {
  // Someone new can have the number of someone who left, and the server forgets about those by itself.
  if (id !== me || list.some((person) => !crew.some((old) => old.id === person.id && old.account === person.account))) sent = "";
  crew = list, me = id;
  for (const { account, name } of list) if (settings.friends[account]) settings.friends[account] = name;
  tellServer();
  changed();
}

// ---- talking ----

let mic = null, opening = null, pressed = false, until = 0, coder = { value: 0, index: 0 };
export let trouble = "";
export const talking = () => performance.now() < until;

function closeMic() {
  pressed = false, until = 0;
  mic?.stream.getTracks().forEach((track) => track.stop());
  mic?.node.disconnect();
  mic = null;
}
async function openMic() {
  if (mic) return;
  const { context } = audio();
  if (!context) return;
  if (!navigator.mediaDevices || !context.audioWorklet) throw new Error("Browsers allow the microphone only at the site's public address. You can still listen.");
  const stream = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true } })
    .catch(() => { throw new Error("The browser does not let the game use a microphone. Allow it next to the address, then try again."); });
  try {
    if (!openMic.ready) await context.audioWorklet.addModule("/games/moon/mic.js"), openMic.ready = true;
    const node = new AudioWorkletNode(context, "mic", { numberOfOutputs: 0, channelCount: 1, channelCountMode: "explicit" });
    node.port.onmessage = ({ data }) => hear(data);
    new MediaStreamAudioSourceNode(context, { mediaStream: stream })
      .connect(new BiquadFilterNode(context, { type: "highpass", frequency: 250 }))
      .connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 3300 }))
      .connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 3300 })).connect(node);
    mic = { stream, node };
  } catch (error) {
    stream.getTracks().forEach((track) => track.stop());
    throw error;
  }
  if (settings.mic === "off" || !link) closeMic();  // changed while the browser was asking
}
function ready() {
  opening ??= openMic().then(() => { trouble = ""; }, (error) => { trouble = error.message; link?.problem(trouble); }).finally(() => { opening = null; changed(); });
  return opening;
}
// Each piece from the microphone. Only what is said while talking ever leaves this page.
function hear(piece) {
  const now = performance.now(), was = talking();
  if (settings.mic === "hold" && pressed) until = now + tail;
  if (settings.mic === "open") {
    const loud = Math.sqrt(piece.reduce((sum, v) => sum + v * v, 0) / piece.length);
    if (loud > 0.012) until = now + 600;
  }
  if (talking() !== was || was !== hear.shown) hear.shown = talking(), changed();
  if (!talking()) return void (coder = { value: 0, index: 0 });
  if (reached().length) link?.talk(encode(piece, coder));
}
export function press(down) {
  if (down === pressed || settings.mic !== "hold") return;
  pressed = down;
  if (down) ready();
  changed();
}
export const isPressed = () => pressed;
// With an open microphone there is no key to ask for it with.
export function begin() { if (settings.mic === "open") ready(); }
export function end() { closeMic(); link = null; }

// ---- listening ----

let parts = null;
export const speaking = new Map();  // id to whether it is only for some

function speaker(context) {
  if (parts) return parts;
  const curve = Float32Array.from({ length: 257 }, (_, i) => Math.tanh((i / 128 - 1) * 2.2) * 0.8);
  const high = new BiquadFilterNode(context, { type: "highpass", frequency: 350 });
  const volume = new GainNode(context, { gain: settings.volume });
  high.connect(new WaveShaperNode(context, { curve })).connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 3000 })).connect(volume);
  volume.connect(new DynamicsCompressorNode(context)).connect(context.destination);
  // The crackle of a weak signal: a pop now and then over a hiss.
  const noise = context.createBuffer(1, rate * 3, rate), data = noise.getChannelData(0);
  for (let i = 0, pop = 0; i < data.length; i++) {
    if (Math.random() < 0.0035) pop = 0.4 + Math.random() * 0.6;
    data[i] = (Math.random() * 2 - 1) * (0.07 + pop);
    pop *= 0.9;
  }
  return parts = { input: high, volume, curve, noise, people: new Map() };
}
// Everyone has a voice of their own. Close by it comes straight across, clear and from where they
// stand. Further off it comes over the radio, which crackles as the signal gets weak.
function makeVoice(context) {
  const { curve, noise, volume } = parts;
  const input = new GainNode(context), near = new GainNode(context, { gain: 0 }), radio = new GainNode(context, { gain: 1 }), crackle = new GainNode(context, { gain: 0 });
  const shade = new BiquadFilterNode(context, { type: "lowpass", frequency: 3600 }), side = new StereoPannerNode(context);
  const hiss = new AudioBufferSourceNode(context, { buffer: noise, loop: true });
  input.connect(shade).connect(near).connect(side);
  input.connect(new BiquadFilterNode(context, { type: "highpass", frequency: 350 })).connect(new WaveShaperNode(context, { curve }))
    .connect(new BiquadFilterNode(context, { type: "lowpass", frequency: 3000 })).connect(radio).connect(side);
  hiss.connect(crackle).connect(side);
  side.connect(volume);
  hiss.start(0, Math.random() * 3);
  return { input, near, radio, crackle, shade, side, next: 0, timer: 0, weak: 0, end() { hiss.stop(); side.disconnect(); } };
}
// `where` gives how far someone is, the angle to them (0 ahead, to the right above 0) and how weak
// their signal is, from 0 to 1; or nothing if they are somewhere else altogether.
export function place(where) {
  if (!parts) return;
  const now = audio().context.currentTime;
  for (const [id, voice] of parts.people) {
    const { distance, angle, weak } = (settings.space === "on" && where(id)) || { distance: 1e4, angle: 0, weak: 0 };
    const close = within(1 - (distance - 8) / 32, 0, 1), to = (param, value) => param.setTargetAtTime(value, now, 0.08);
    voice.weak = weak * (1 - close);
    to(voice.near.gain, close * (1.25 - 0.45 * Math.min(1, distance / 30)));
    to(voice.radio.gain, (1 - close) * (1 - 0.45 * weak));
    to(voice.crackle.gain, voice.weak * 0.28);
    to(voice.shade.frequency, 2700 + 900 * Math.cos(angle));  // duller from behind
    to(voice.side.pan, Math.sin(angle) * (0.3 + 0.55 * close) * Math.min(1, distance / 2));
  }
}
function click(context) {  // as a radio does when someone lets go of the key
  const noise = context.createBuffer(1, rate * 0.05, rate);
  noise.getChannelData(0).forEach((_, i, data) => { data[i] = (Math.random() - 0.5) * 0.16 * (1 - i / data.length); });
  const source = new AudioBufferSourceNode(context, { buffer: noise });
  source.connect(parts.input);
  source.start();
}
export function receive(id, onlySome, bytes) {
  const { context } = audio();
  if (!context || bytes.length !== size) return;
  const { people } = speaker(context), now = context.currentTime;
  let person = people.get(id);
  if (!person) people.set(id, person = makeVoice(context));
  // A little late at first, so that pieces that are held up on the way still come in time.
  if (person.next < now + 0.01) person.next = now + 0.14;
  if (person.next < now + 0.7 && Math.random() < person.weak * 0.18) {
    person.next += samples / rate;  // lost in the crackle
  } else if (person.next < now + 0.7) {
    const buffer = context.createBuffer(1, samples, rate);
    buffer.copyToChannel(decode(bytes), 0);
    const source = new AudioBufferSourceNode(context, { buffer });
    source.connect(person.input);
    source.start(person.next);
    person.next += samples / rate;
  }
  clearTimeout(person.timer);
  person.timer = setTimeout(() => { speaking.delete(id); people.delete(id); person.end(); click(context); changed(); }, (person.next - now) * 1000 + 120);
  if (speaking.get(id) === onlySome) return;
  speaking.set(id, onlySome);
  changed();
}
