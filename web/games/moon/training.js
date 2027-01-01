// The training walk: the controls one at a time, each done once before the next comes. The page
// tells it what the player does; nothing here reaches the server.
const walked = (state, now) => {
  if (state.at) state.metres += Math.min(3, Math.hypot(now.x - state.at.x, now.z - state.at.z));
  state.at = { x: now.x, z: now.z };
  return state.metres;
};
// `part`: how much of it is done, from 0 to 1.
const steps = [
  { keys: "Use the mouse to look around, and W A S D to walk. Shift runs.", touch: "Drag the right side to look around. Your left thumb walks; push far up to run.",
    part: (state, now) => now.mode === 0 ? walked(state, now) / 20 : 0 },
  { keys: "Space jumps. Hold it, and the jetpack carries you.", touch: "The arrows pointing up jump. Hold them, and the jetpack carries you.",
    part: (state, now) => (state.flew = (state.flew ?? 0) + (now.jet ? now.passed : 0)) / 0.8 },
  { keys: "Hold the right mouse button or Z to aim closer, and fire three times with the left one or R.", touch: "Hold the ring to aim closer, and fire three times with the bullet.",
    part: (state, now) => ((now.sighted ? state.aimed = 1 : state.aimed ?? 0) + Math.min(3, now.shots - (state.shots ??= now.shots))) / 4 },
  { keys: "Find a rover behind the landing pad, press E to get in, and drive it a little. Space brakes.", touch: "Find a rover behind the landing pad, tap the yellow button to get in, and drive it a little.",
    part: (state, now) => now.mode === 1 ? walked(state, now) / 60 : (state.at = null, state.metres / 60) },
  { keys: "Press E to get out again.", touch: "Tap the yellow button to get out again.", part: (state, now) => now.mode === 0 ? 1 : 0 },
  { keys: "Hold C and say hello. The crew hears you. Without a microphone, press Enter and write it.", touch: "Hold the microphone button and say hello. Without a microphone, write it with the button at the top right.",
    part: (state, now) => now.wrote > (state.wrote ??= now.wrote) ? 1 : (state.spoke = (state.spoke ?? 0) + (now.talks ? now.passed : 0)) / 0.8 },
];

let step = -1, state = {}, last = 0;
export const running = () => step >= 0;
export const done = () => localStorage.getItem("moon-trained") !== null;
const go = (to) => { step = to, state = { metres: 0, at: null }; };
export function begin() { go(0); }
export function stop() { step = -1; localStorage.setItem("moon-trained", "1"); }

// Returns what to show, and `passed` or `finished` when that just happened.
export function follow(now, touch) {
  const time = performance.now();
  now.passed = Math.min(0.1, (time - last) / 1000);
  last = time;
  let part = Math.min(1, steps[step].part(state, now)), passed = false;
  if (part >= 1) {
    if (step + 1 === steps.length) { stop(); return { finished: true }; }
    go(step + 1);
    passed = true, part = 0;
  }
  return { passed, part, title: `Training walk, ${step + 1} of ${steps.length}`, text: steps[step][touch ? "touch" : "keys"] };
}
export function skip() { if (step + 1 === steps.length) stop(); else go(step + 1); }
