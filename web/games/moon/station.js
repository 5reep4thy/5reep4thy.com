// What the page adds to the inside of the space station: the names of things, the jukebox, the
// siren, and what is written on the screens.
import { play } from "/games/moon/sound.js";

// By station::Use in game/shared/station.h, from 1.
export const things = {
  1: { name: "Lights", color: "#ffe2a8", does: (state) => ["Dim the lights", "Start the party lights", "Turn the lights back up"][state] },
  2: { name: "Red button", color: "#ff5a48", does: (state) => state ? "Stop the alarm" : "Press the red button. The sign says not to" },
  3: { name: "Hologram", color: "#7cc8ff", does: (state) => ["Show the Moon", "Show the planets", "Switch the hologram off"][state] },
  4: { name: "Jukebox", color: "#ffb866", does: (state) => ["Play some music", "Next tune", "Next tune", "Switch the music off"][state] },
  5: { name: "Food printer", color: "#ffd98a", does: () => "Print something to eat" },
  6: { name: "Telescope", color: "#c9d1e0", does: () => "Look through the telescope" },
  7: { name: "Water", color: "#6db8ff", does: () => "Poke the water" },
  8: { name: "Strawberries", color: "#ff7d8a", does: (state) => state === 3 ? "Pick the strawberries" : "Water the plant" },
  9: { name: "Chime", color: "#d9b3ff", does: () => "Ring the chime" },
  10: { name: "Log", color: "#7cc8ff", does: () => "Read the log" },
  11: { name: "Match", color: "#ffb866", does: (on) => on ? "The match is on" : "Start a match. You play for the half you are in" },
};

const logs = [
  "Lab log: the blue crystals hum when nobody is looking. We put a microphone in the jar. Now they hum when nobody is listening.",
  "Quarters: whoever keeps taking the top bunk, there is no top up here. Turn round and yours is the top one.",
  "Observatory: turn the wheel on the telescope to see closer. On a clear day you can see who is late for the rocket. It is always a clear day.",
  "Bridge log: day 212. Pressed the red button. Day 213. Put up a sign. Day 214. Somebody pressed the red button.",
];
const dishes = ["Strawberry ice cream", "Dumplings, still steaming", "A square pizza", "Tomato soup in a ball", "Masala dosa, folded twice", "A chocolate moon", "Noodles, going everywhere"];
const scale = [523.25, 587.33, 659.25, 783.99, 880];

export function used({ id, use, which, state, far }, { me, nameOf, notice, say }) {
  const loud = Math.max(0, 1 - far / 22) * 0.12, mine = id === me;
  if (use === 0 && state) {
    notice(`Goal by ${nameOf(id)}!`, true);
    if (far < 60) play([[523, 0], [659, 0.09], [784, 0.18], [1047, 0.27]]);
    return;
  }
  if (use === 5 && mine) notice(dishes[Math.floor(Math.random() * dishes.length)], true);
  if (use === 8 && mine && state === 0) notice("Fresh strawberries, grown 1500 m up", true);
  if (use === 10 && mine) notice(logs[which], true, 11);
  if (use === 2 && state && far < 120) say(0, `${nameOf(id)} pressed the red button.`);
  if (loud <= 0) return;
  const notes = { 0: [[180, 0]], 1: [[660, 0]], 2: [[330, 0]], 3: [[494, 0], [740, 0.08]], 4: [[392, 0]], 5: [[440, 0], [550, 0.3], [660, 0.6], [880, 0.9]], 7: [[290, 0], [410, 0.05], [350, 0.12]],
    8: state ? [[620, 0], [700, 0.07]] : [[784, 0], [988, 0.09]], 9: [[scale[which], 0], [scale[which] * 2.76, 0]], 10: [[880, 0]] }[use];
  if (notes) play(notes, loud);
}

// ---- music ----

// Each tune: how long a step is, then the steps of its voices, as semitones over A3; a dot is a rest.
const tunes = [
  { step: 0.2, voices: ["12 . 16 19 . 16 12 . 14 . 17 21 . 17 14 . 16 . 19 24 . 19 16 . 14 . 17 21 . 19 17 .", "0 . . . 7 . . . 5 . . . 9 . . . 4 . . . 7 . . . 5 . . . 7 . . ."] },
  { step: 0.15, voices: ["12 12 . 15 . 12 17 . 12 . 19 . 17 15 12 . 10 10 . 15 . 10 17 . 10 . 19 . 20 19 15 .", "0 . 0 . . 0 . . 3 . 3 . . 3 . . -2 . -2 . . -2 . . 5 . 5 . 7 . 7 ."] },
  { step: 0.34, voices: ["19 . . 24 23 . 19 . 16 . . . 14 . 16 . 17 . . 21 19 . 16 . 14 . . . 12 . . .", "0 7 12 7 0 7 12 7 -3 4 9 4 -3 4 9 4 5 9 12 9 0 7 12 7 -5 2 7 2 0 7 12 ."] },
].map(({ step, voices }) => ({ step, voices: voices.map((voice) => voice.split(" ").map((note) => note === "." ? null : 220 * 2 ** (note / 12))) }));

const quarters = 3, bridge = 6;  // among station::kRooms
let room = -1, music = 0, alarm = false, at = 0, timer = 0, tune = 0;
function beat() {
  if (room < 0 || (!music && !alarm)) return void (timer = 0);
  let wait = 0.5;
  if (alarm) {
    const loud = room === bridge ? 0.11 : 0.06;
    play([[622, 0], [466, 0.25]], loud);
  } else {
    if (tune !== music) tune = music, at = 0;
    const { step, voices } = tunes[music - 1], loud = room === quarters ? 0.075 : 0.022;
    voices.forEach((voice, i) => { const note = voice[at % voice.length]; if (note) play([[note, 0]], loud * (i ? 1 : 0.8)); });
    at++, wait = step;
  }
  timer = setTimeout(beat, wait * 1000);
}
const start = () => { if (!timer) beat(); };
export function changed(state) { music = state.music, alarm = !!state.alarm; start(); }
export function entered(which) { room = which; start(); }
