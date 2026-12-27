// The page around the game: the lobby, the text on top of the picture, keyboard, mouse and
// touch. The game itself is C++, in game/src/.
import { drawCompass, drawMap, drawMini, setRelief } from "/games/moon/chart.js";
import { play, setVolume, startSound, updateSound, zap } from "/games/moon/sound.js";

const $ = (selector) => document.querySelector(selector);
const element = (tag, properties = {}, ...children) => {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children.filter((child) => child !== null));
  return node;
};

export const suits = ["#ff8a3c", "#4aa3ff", "#ff5c54", "#4fd685", "#ffd23f", "#b07bff", "#3fd6dc", "#ff80bb"];
const suitNames = ["Orange", "Blue", "Red", "Green", "Yellow", "Violet", "Teal", "Pink"];
const taskLook = {
  1: { name: "Collect samples", color: "#8cc4ff", how: "Glowing crystals around the light. Split up." },
  2: { name: "Repair the mast", color: "#ffab4a", how: "One runs the generator, another repairs." },
  3: { name: "Align the array", color: "#5cf08c", how: "Every circle needs someone in it at once." },
  4: { name: "Recover the pod", color: "#ff86c4", how: "Bring a rover, load it, drive it home." },
  5: { name: "Drill for ice", color: "#ffdb66", how: "One runs the drill. The rest hold off the aliens." },
  6: { name: "Unlock the relay", color: "#949eff", how: "One reads the code out, the others press the pylons in that order." },
  7: { name: "Destroy the nest", color: "#d46bff", how: "Its shield is down only while someone runs the generator." },
  8: { name: "Start the reactor", color: "#5cf0ff", how: "Carry the power cells to it. Carriers can't shoot, so escort them." },
  9: { name: "Recover the cargo", color: "#7ce4ff", how: "At the station. Bring the drifting crates into the hub." },
  10: { name: "Reset the breakers", color: "#ffcb66", how: "At the station. Each one stays on for a short while only." },
  11: { name: "Clear out the mites", color: "#94ffd6", how: "At the station. Shoot them all." },
};
const phone = matchMedia("(pointer: coarse)").matches;
let game, crew = new Map(), tasks = new Map(), landmarks = [], me = 0, playing = false, ended = false;

// ---- lobby ----

const status = (text) => { $("#lobby-status").textContent = text; };
function problem(text) {
  $("#problem").textContent = text;
  $("#problem").hidden = !text;
}
function stopWith(text) {
  ended = true;
  playing = false;
  document.exitPointerLock?.();
  for (const dialog of document.querySelectorAll("dialog[open]")) dialog.close();
  $("#hud").hidden = true;
  $("#lobby").hidden = false;
  $("#join").hidden = $("#loading").hidden = true;
  status("The game has stopped.");
  problem(text);
}

for (const [i, color] of suits.entries()) {
  const input = element("input", { type: "radio", name: "colour", value: i, required: true, ariaLabel: suitNames[i], title: suitNames[i] });
  input.style.setProperty("--suit", color);
  $("#colours").append(input);
}

async function loadProfile() {
  const response = await fetch("/api/moon");
  if (!response.ok) throw new Error(`moon: ${response.status}`);
  const { signedIn, online, places, level, player } = await response.json();
  $("#sign-in").hidden = signedIn;
  $("#join").hidden = !signedIn;
  const people = online === 0 ? "You would be the first one there" : online === 1 ? "1 person is there" : `${online} of ${places} places are taken`;
  status(signedIn ? `${people}. The base is at level ${level}.` : "The Moon is for people with an account on this site.");
  if (!player) return;
  const form = $("#join");
  form.elements.name.value ||= player.name;
  form.elements.colour.value = player.colour;
  if (player.score) form.querySelector(".hint").textContent = `Score ${player.score}. You have found ${player.found} of ${player.landmarks} landmarks.`;
}

$("#join").addEventListener("submit", async (event) => {
  event.preventDefault();
  const { name, colour } = event.target.elements, button = event.target.querySelector("button");
  startSound();  // browsers allow it only from a click
  button.disabled = true;
  problem("");
  try {
    const response = await fetch("/api/moon", { method: "POST", headers: { "X-Site": "1" }, body: JSON.stringify({ name: name.value.trim(), colour: Number(colour.value) }) });
    if (!response.ok) throw new Error((await response.json()).error);
    $("#lobby").hidden = true;
    $("#hud").hidden = false;
    playing = true;
    capture();
    game._moon_play();
  } catch (error) {
    problem(error instanceof TypeError ? "The server cannot be reached. Try again." : error.message);
    button.disabled = false;
  }
});

// ---- notices and messages ----

function notice(text, small = false, seconds = 5) {
  const line = element("p", { className: small ? "small" : "" }, text);
  $("#notices").append(line);
  while ($("#notices").children.length > 3) $("#notices").firstChild.remove();
  setTimeout(() => line.remove(), seconds * 1000);
}
function say(id, text) {
  const person = crew.get(id), name = element("b", {}, person?.name ?? "Base");
  name.style.setProperty("--suit", suits[person?.colour] ?? "#ffb866");
  const line = element("li", {}, name, " " + text);
  const list = $("#chat ol");
  list.append(line);
  while (list.children.length > 8) list.firstChild.remove();
  setTimeout(() => line.classList.add("old"), 14000);
}
const alarm = () => play([[880, 0], [660, 0.15], [880, 0.3], [660, 0.45]], 0.1);
let shift = null, codeTimer = 0;
const pylons = [["Red", "#ff5c54"], ["Blue", "#6fa8ff"], ["Green", "#5cf08c"], ["Yellow", "#ffd23f"]];
// Seen only by whoever stands at the terminal. It comes twice a second for as long as they do.
function showCode(list) {
  clearTimeout(codeTimer);
  $("#code").hidden = !list;
  if (!list) return;
  $("#code ol").replaceChildren(...list.map((which) => {
    const [text, color] = pylons[which - 1], line = element("li", {}, text);
    line.style.setProperty("--mark", color);
    return line;
  }));
  codeTimer = setTimeout(showCode, 1300);
}
const nameOf = (id) => id === me ? "You" : crew.get(id)?.name ?? "Someone";

const receive = {
  connected() { $("#lost")?.remove(); },
  disconnected() {
    if (ended || $("#lost")) return;
    $("#notices").append(element("p", { id: "lost" }, "Connection lost. Trying again."));
  },
  welcome({ id }) {
    if (!me) {
      notice("Welcome to the Moon");
      notice(phone ? "Follow the columns of light to the tasks" : "Follow the columns of light to the tasks. Rovers are parked behind the landing pad.", true, 9);
    }
    me = id;
    showCode();
  },
  crew({ list }) {
    const before = crew;
    crew = new Map(list.map((person) => [person.id, person]));
    if (before.size) {
      for (const [id, person] of crew) if (!before.has(id)) say(0, `${person.name} has landed.`);
      for (const [id, person] of before) if (!crew.has(id)) say(0, `${person.name} has left.`);
    }
    $("#crew ul").replaceChildren(...list.sort((a, b) => b.score - a.score).slice(0, 12).map((person) => {
      const line = element("li", {}, person.id === me ? `${person.name} (you)` : person.name, element("small", {}, String(person.score)));
      line.style.setProperty("--suit", suits[person.colour]);
      return line;
    }));
  },
  tasks({ level, done, needed, list }) {
    $("#base").textContent = `Base level ${level}`;
    $("#base-progress").value = done / needed;
    tasks = new Map(list.map((task) => [task.id, task]));
    const lines = $("#tasks ul");
    // Changed in place, as this comes several times a second while people work.
    for (const line of [...lines.children]) if (!tasks.has(Number(line.dataset.id))) line.remove();
    for (const task of list) {
      const look = taskLook[task.kind];
      let line = lines.querySelector(`[data-id="${task.id}"]`);
      if (!line) {
        line = element("li", {}, element("strong", {}, look.name), element("p"), element("progress", { max: 1, ariaLabel: "Progress" }));
        line.dataset.id = task.id;
        line.style.setProperty("--mark", look.color);
        lines.append(line);
      }
      const text = task.kind === 1 && task.finished ? `${task.finished} of ${task.items} collected.`
        : task.kind === 2 && task.workers === 1 && task.needed === 2 ? "Needs two: one at the generator, one at the mast."
        : task.kind === 6 && task.finished ? `${task.finished} of 4 pylons pressed.`
        : (task.kind === 8 || task.kind === 9) && (task.finished || task.workers) ? `${task.finished} of ${task.items} brought in.`
        : task.kind === 10 && task.workers ? `${task.workers} of ${task.needed} on at the same time.`
        : task.kind === 11 && task.needed ? `${task.workers} of ${task.needed} destroyed.`
        : task.kind === 5 && task.workers ? "The drill is running. Aliens are coming."
        : task.kind === 7 ? look.how
        : task.kind === 4 && task.loaded ? "Loaded. Drive it to the base."
        : task.kind === 3 && task.workers ? `${task.workers} of ${task.needed} circles taken.`
        : task.workers > 1 ? `${task.workers} people are on it.` : look.how;
      const detail = line.querySelector("p"), bar = line.querySelector("progress");
      if (detail.textContent !== text) detail.textContent = text;
      bar.value = task.progress;
      bar.hidden = !task.progress;
    }
  },
  chat({ id, text }) {
    say(id, text);
    if (id !== me) play([[720, 0], [960, 0.07]], 0.05);
  },
  event({ kind, id, which, name }) {
    if (kind === 1) {
      notice(`${taskLook[which].name}: done`);
      play([[523, 0], [659, 0.1], [784, 0.2]]);
    } else if (kind === 2) {
      notice(`The base reached level ${which}`, false, 7);
      play([[392, 0], [523, 0.12], [659, 0.24], [784, 0.36], [1047, 0.48]]);
    } else if (kind === 3) {
      if (id === me) notice(`You found ${name}`, false, 7);
      else say(0, `${nameOf(id)} found ${name}.`);
      play([[587, 0], [880, 0.14]], id === me ? 0.09 : 0.04);
    } else if (kind === 4 && id === me) {
      play([[880, 0]], 0.06);
    } else if (kind === 5) {
      notice("The pod is on the rover. Drive it to the base.", true);
      play([[440, 0], [660, 0.1]]);
    } else if (kind === 6) {
      if (id === me) play([[220, 0], [330, 0.05]], 0.06);
      if (which === 4) notice("The nest is destroyed");
    } else if (kind === 7) {
      if (id === me) notice("You are down. Someone can still help you up.", false, 7);
      else { notice(`${nameOf(id)} is down. Go and help!`); alarm(); }
    } else if (kind === 8) {
      notice(id === me ? `${nameOf(which)} helped you up` : which === me ? `You helped ${nameOf(id)} up` : `${nameOf(id)} is back up`, true);
      play([[523, 0], [784, 0.12]]);
    } else if (kind === 9) {
      if (id === me) notice("You didn't make it. A new suit was waiting at the base.", false, 7);
      else say(0, `${nameOf(id)} didn't make it, and starts again at the base.`);
    } else if (kind === 10) {
      notice("Wrong pylon. There is a new code.", true);
      play([[196, 0], [147, 0.15]]);
    } else if (kind === 11) {
      if (id === me) notice("Docked with the station", false, 7);
      else say(0, `${nameOf(id)} docked with the station.`);
      play([[330, 0], [440, 0.15], [660, 0.3]]);
    } else if (kind === 12 && id === me) {
      notice("Undocked. Back away slowly.", true);
    } else if (kind === 13) {
      notice(`Shift goal reached: ${which} tasks`, false, 8);
      play([[523, 0], [659, 0.1], [784, 0.2], [1047, 0.3], [1319, 0.4]]);
    } else if (kind === 14) {
      notice(`The shift is over. Tasks done: ${which}. A new one starts now.`, false, 9);
      play([[784, 0], [587, 0.2], [392, 0.4]]);
    } else if (kind === 15) {
      const flash = $("#hurt");
      flash.classList.remove("on");
      void flash.offsetWidth;  // starts the animation again
      flash.classList.add("on");
      play([[130, 0], [98, 0.06]], 0.14);
    }
  },
  sos({ id }) {
    if (id === me) return notice("SOS sent. Everyone sees where you are.", true);
    notice(`SOS from ${nameOf(id)}. Follow the red light.`, false, 8);
    alarm();
  },
  shift({ left, done, goal }) { shift = { end: performance.now() + left * 1000, done, goal }; },
  code({ list }) { showCode(list); },
  fired() { zap(0.1); },
  shot() { zap(0.04); },
  bump({ speed }) {
    notice(`Hit at ${speed.toFixed(1)} m/s. Dock at less than 2 m/s.`, true);
    play([[90, 0], [70, 0.05]], 0.16);
  },
  ping({ id }) {
    if (id !== me) say(id, "points something out.");
    play([[1175, 0], [1175, 0.12]], 0.05);
  },
  rescued() { notice("You ran out of oxygen. The crew brought you back.", false, 7); },
  goodbye({ text }) { stopWith(text); },
};

// ---- every frame ----

const prompts = {
  1: () => "Hold to collect", 2: (n) => n > 1 ? `Hold to repair. ${n} people are on it` : "Hold to repair", 3: () => "Hold to load the pod",
  4: () => "Bring a rover close to load this", 5: () => "Drive the rover", 6: () => "Ride along", 7: () => "Get out",
  8: (n) => `${n} more ${n === 1 ? "circle needs" : "circles need"} someone`, 9: () => "Hold still",
  10: () => "Hold to run the generator", 11: () => "Hold to run the drill", 12: (n) => `Hold to press ${pylons[n - 1][0].toLowerCase()}`,
  13: () => "Read this order out to the others", 14: (space) => space ? "Hold to grab the crate" : "Hold to pick up the power cell",
  15: (space) => space ? "Bring it into the hub" : "Carry it to the reactor", 16: (on) => on ? "Hold to keep this breaker on" : "Hold to switch the breaker on",
  17: (id) => `Hold to help ${nameOf(id)} up`, 18: () => "Give up and start again at the base", 19: () => "Ride the capsule down to the base",
  20: (taken) => taken ? "Ride along in the rocket" : "Board the rocket", 21: (pilot) => pilot ? "Go aboard the station. Space undocks" : "Go aboard the station",
  22: () => "The mast has no power. Someone has to run the generator", 23: (pilot) => pilot ? "Get out. W takes off" : "Get out",
};
const kinds = { 1: "task", 2: "landmark", 3: "person", 4: "rover", 5: "ping", 6: "base", 7: "item", 8: "alien", 9: "sos", 10: "pylon", 11: "station", 12: "helper", 13: "breaker" };
const labels = new Map();
let lastPrompt = "", view = null;

const far = (metres) => metres >= 1000 ? `${(metres / 1000).toFixed(1)} km` : `${Math.round(metres)} m`;
function describe(kind, id) {
  if (kind === "task") return tasks.get(id) && [taskLook[tasks.get(id).kind].name, taskLook[tasks.get(id).kind].color];
  if (kind === "landmark") return id >= 100 ? ["Unknown signal", "#ffffff"] : [landmarks[id], "#c9d1e0"];
  if (kind === "person") return crew.get(id) && [crew.get(id).name, suits[crew.get(id).colour]];
  if (kind === "ping") return [`${nameOf(id)} pointed here`, suits[crew.get(id)?.colour] ?? "#ffffff"];
  if (kind === "base") return ["Base", "#ffb866"];
  if (kind === "rover") return [id > 100 ? "Rocket" : "Rover", id > 100 ? "#ffb866" : "#e8ebf2"];
  if (kind === "alien") return ["", "#ff4b3e"];
  if (kind === "sos") return [`SOS ${crew.get(id)?.name ?? ""}`, "#ff4b3e"];
  if (kind === "pylon") return pylons[id - 1];
  if (kind === "station") return ["Space station", "#7ce4ff"];
  if (kind === "helper") return ["Generator", "#ffab4a"];
  if (kind === "breaker") return id % 2 ? ["Breaker on", "#5cf08c"] : ["Breaker", "#ffcb66"];
  return ["", taskLook[1].color];
}

function showClock() {
  if (!shift) return;
  const left = Math.max(0, Math.ceil((shift.end - performance.now()) / 1000));
  if (left === shift.shown && shift.done === shift.shownDone) return;
  shift.shown = left, shift.shownDone = shift.done;
  $("#clock time").textContent = `${Math.floor(left / 60)}:${String(left % 60).padStart(2, "0")}`;
  $("#clock span").textContent = shift.done >= shift.goal ? `${shift.done} tasks done, goal reached` : `${shift.done} of ${shift.goal} tasks this shift`;
  $("#clock").classList.toggle("late", left <= 60);
  if (left === 60) notice("One minute left in this shift", true);
}
function showFlight(mode, { up, speed, port, closing, angle, side }) {
  const flying = mode === 3 || mode === 4, docking = flying && port >= 0;
  $("#flight").hidden = !flying;
  if (!flying) return;
  const put = (id, text, good) => {
    const node = $("#" + id);
    if (node.textContent !== text) node.textContent = text;
    node.classList.toggle("good", good === true);
    node.classList.toggle("bad", good === false);
  };
  put("altitude", `${Math.round(up)} m`);
  $("#docking").hidden = !docking;
  if (!docking) return;
  put("dock-distance", port < 20 ? `${port.toFixed(1)} m` : `${Math.round(port)} m`);
  put("dock-speed", `${closing.toFixed(1)} m/s`, speed < 2);
  put("dock-angle", `${Math.round(angle * 57.3)}°`, angle < 0.2);
  put("dock-side", `${side.toFixed(1)} m`, side < 1.2);
}

function show(frame, data) {
  const [oxygen, fuel, speed, heading, x, z, mode, prompt, value, progress, jet, motor, step, effort, , , health, down, target, up, port, closing, angle, side] = frame;
  const places = [], seen = new Set(), width = innerWidth, height = innerHeight;
  for (let i = 0; i < data.length; i += 8) {
    const kind = kinds[data[i]], id = data[i + 1], distance = data[i + 4], visible = data[i + 5];
    const [text, color] = describe(kind, id) ?? [];
    if (text === undefined) continue;
    places.push({ kind, id, text, color, distance, x: data[i + 6], z: data[i + 7] });
    const near = { rover: 120, person: 700, base: 1e9, landmark: 1e9, task: 1e9, ping: 1e9, item: 0, alien: 0, sos: 1e9, pylon: 90, station: 1e9, helper: 90, breaker: 200 }[kind];
    if (!visible || distance > near || (kind === "base" && distance < 70) || (kind === "rover" && distance < 5)) continue;
    const key = kind + id;
    seen.add(key);
    let label = labels.get(key);
    if (!label) {
      const name = element("b"), away = element("small"), node = element("div", { className: kind }, element("span", {}, name, kind === "person" ? null : away));
      $("#labels").append(node);
      labels.set(key, label = { node, name, away });
    }
    if (label.text !== text) label.name.textContent = label.text = text;
    if (label.color !== color) label.node.style.setProperty("--mark", label.color = color);
    const metres = far(distance);
    if (label.metres !== metres) label.away.textContent = label.metres = metres;
    label.node.style.transform = `translate(${(data[i + 2] * width).toFixed(1)}px, ${(data[i + 3] * height).toFixed(1)}px)`;
  }
  for (const [key, label] of labels) if (!seen.has(key)) { label.node.remove(); labels.delete(key); }

  $("#oxygen meter").value = oxygen;
  $("#oxygen").classList.toggle("low", oxygen < 0.25);
  $("#fuel meter").value = fuel;
  $("#fuel").hidden = mode !== 0;
  $("#health meter").value = health;
  $("#health").classList.toggle("low", health < 0.35);
  $("#hud").classList.toggle("down", down > 0);
  $("#cross").classList.toggle("target", target > 0);
  showClock();
  showFlight(mode, { up, speed, port, closing, angle, side });
  if (mode !== show.mode) {
    show.mode = mode;
    if (mode === 3 && !show.flown) { show.flown = true; notice(phone ? "Push the stick up to climb. Then fly where you look." : "Hold W to climb. Then the rocket flies where you look. The station is marked in blue.", true, 12); }
    if (mode === 5) notice(phone ? "You float: fly where you look, Jump goes up" : "You float: W flies where you look, Space and Shift go up and down.", true, 8);
  }
  const pace = `${Math.round(speed * 3.6)} km/h`;
  if ($("#speed").textContent !== pace) $("#speed").textContent = pace;
  const text = prompt ? prompts[prompt](value) : "";
  if (text !== lastPrompt) {
    lastPrompt = text;
    $("#prompt").hidden = !text;
    $("#prompt").classList.toggle("info", [4, 8, 9, 13, 15, 22].includes(prompt));
    $("#prompt span").textContent = text;
  }
  $("#prompt progress").hidden = !progress;
  $("#prompt progress").value = progress;
  if (oxygen < 0.25 && !show.warned) notice("Oxygen is low. Go to the base or get in a rover.", false, 7), play([[988, 0], [740, 0.18], [988, 0.36]]);
  show.warned = oxygen < 0.25 || (show.warned && oxygen < 0.4);

  view = { x, z, heading, places, me: suits[crew.get(me)?.colour] ?? "#ffffff" };
  drawMini($("#mini"), view);
  drawCompass($("#compass canvas"), view);
  if ($("#map").open) drawMap($("#map canvas"), view);
  updateSound({ jet, motor, step, effort });
}

// ---- input ----

const held = new Set();
let pressed = 0, lookX = 0, lookY = 0, zoom = 0, sensitivity = 1;
const stick = { x: 0, y: 0 }, touchHeld = new Set();
const presses = { KeyE: 1, KeyF: 2, KeyV: 4, KeyG: 8, KeyQ: 16, KeyX: 32 };
let firing = false;
const typing = () => !$("#chat form").hidden;
const busy = () => typing() || !!document.querySelector("dialog[open]");
const captured = () => document.pointerLockElement === $("#game");

function capture() {
  if (phone || !playing) return;
  // Refused for a moment after Escape; the next click tries again.
  Promise.resolve($("#game").requestPointerLock?.()).catch(() => {});
}
function letGo() { firing = false; held.clear(); touchHeld.clear(); stick.x = stick.y = 0; }

function openChat() {
  $("#chat form").hidden = false;
  $("#chat").classList.add("open");
  letGo();
  $("#chat input").focus();
}
function closeChat() {
  $("#chat form").hidden = true;
  $("#chat").classList.remove("open");
  $("#chat input").value = "";
  $("#game").focus();
}
$("#chat form").addEventListener("submit", (event) => {
  event.preventDefault();
  const text = $("#chat input").value.trim();
  if (text) {
    // The server's limit is in bytes.
    let short = text;
    while (new TextEncoder().encode(short).length > 200) short = [...short].slice(0, -1).join("");
    const at = game.stringToNewUTF8(short);
    game._moon_say(at);
    game._free(at);
  }
  closeChat();
});
$("#chat input").addEventListener("blur", () => { if (typing()) closeChat(); });

function open(dialog) {
  letGo();
  document.exitPointerLock?.();
  dialog.showModal();
}
for (const dialog of document.querySelectorAll("dialog")) {
  dialog.addEventListener("close", capture);
  dialog.querySelector("[data-close]").addEventListener("click", () => dialog.close());
}
$("#map canvas").addEventListener("click", ({ offsetX, offsetY, target }) => {
  game._moon_point((offsetX / target.clientWidth - 0.5) * 6600, (offsetY / target.clientHeight - 0.5) * 6600);
});

addEventListener("keydown", (event) => {
  if (!playing) return;
  if (typing()) {
    if (event.code === "Escape") closeChat();
    return;
  }
  if (event.code === "KeyM" && $("#map").open) return $("#map").close();
  if (busy() || event.metaKey || event.ctrlKey || event.altKey) return;
  if (event.code === "Enter" || event.code === "KeyT") { event.preventDefault(); return openChat(); }
  if (event.code === "KeyM") return open($("#map"));
  if (event.code === "Escape") return open($("#menu"));  // when the mouse was not captured
  if (["Space", "Tab", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"].includes(event.code)) event.preventDefault();
  if (!event.repeat) pressed |= presses[event.code] ?? 0;
  held.add(event.code);
});
addEventListener("keyup", (event) => held.delete(event.code));
addEventListener("blur", letGo);

// Escape frees the mouse without a key event, so that opens the menu.
document.addEventListener("pointerlockchange", () => {
  if (!captured() && playing && !busy()) open($("#menu"));
});
document.addEventListener("mousedown", (event) => { if (event.button === 0 && captured()) firing = true; });
document.addEventListener("mouseup", (event) => { if (event.button === 0) firing = false; });
$("#game").addEventListener("click", () => { if (playing && !busy() && !captured()) capture(); });
document.addEventListener("mousemove", (event) => {
  if (!captured()) return;
  // Some browsers report a jump now and then.
  if (Math.abs(event.movementX) > 400 || Math.abs(event.movementY) > 400) return;
  lookX += event.movementX * 0.0022 * sensitivity;
  lookY += event.movementY * 0.0022 * sensitivity;
});
$("#game").addEventListener("wheel", (event) => {
  event.preventDefault();
  zoom += Math.max(-2, Math.min(2, event.deltaY / 60));
}, { passive: false });

if (phone) {
  document.body.classList.add("touch");
  $("#touch").hidden = false;
  let finger = null, from;
  $("#game").addEventListener("pointerdown", (event) => { finger ??= event.pointerId; if (finger === event.pointerId) from = event; });
  $("#game").addEventListener("pointermove", (event) => {
    if (event.pointerId !== finger) return;
    lookX += (event.clientX - from.clientX) * 0.006 * sensitivity;
    lookY += (event.clientY - from.clientY) * 0.006 * sensitivity;
    from = event;
  });
  for (const type of ["pointerup", "pointercancel"]) $("#game").addEventListener(type, (event) => { if (event.pointerId === finger) finger = null; });

  const pad = $("#stick"), knob = $("#stick i");
  const push = (event) => {
    const box = pad.getBoundingClientRect(), half = box.width / 2;
    let x = (event.clientX - box.left) / half - 1, y = (event.clientY - box.top) / half - 1;
    const long = Math.max(1, Math.hypot(x, y));
    [stick.x, stick.y] = [x / long, y / long];
    knob.style.transform = `translate(${stick.x * half * 0.6}px, ${stick.y * half * 0.6}px)`;
  };
  pad.addEventListener("pointerdown", (event) => { pad.setPointerCapture(event.pointerId); push(event); });
  pad.addEventListener("pointermove", (event) => { if (pad.hasPointerCapture(event.pointerId)) push(event); });
  for (const type of ["pointerup", "pointercancel"]) pad.addEventListener(type, () => { stick.x = stick.y = 0; knob.style.transform = ""; });

  for (const button of $("#touch").querySelectorAll("button")) {
    const { hold, press, toggle, do: action } = button.dataset;
    button.addEventListener("pointerdown", (event) => {
      event.preventDefault();
      pressed |= Number(press ?? 0);
      if (hold) { button.setPointerCapture(event.pointerId); touchHeld.add(Number(hold)); button.classList.add("on"); }
      if (toggle) button.classList.toggle("on") ? touchHeld.add(Number(toggle)) : touchHeld.delete(Number(toggle));
    });
    if (hold) for (const type of ["pointerup", "pointercancel"]) button.addEventListener(type, () => { touchHeld.delete(Number(hold)); button.classList.remove("on"); });
    if (action) button.addEventListener("click", () => action === "chat" ? openChat() : open($("#" + action)));
  }
}

function read(to) {
  const key = (...codes) => codes.some((code) => held.has(code)) ? 1 : 0;
  const active = playing && !busy();
  let bits = 0;
  for (const bit of touchHeld) bits |= bit;
  bits |= key("ShiftLeft", "ShiftRight") | key("Space") * 2 | key("KeyE") * 4 | (firing ? 16 : 0);
  if (bits & 2) bits |= 8;  // the jump key brakes a rover
  to[0] = active ? key("KeyD", "ArrowRight") - key("KeyA", "ArrowLeft") + stick.x : 0;
  to[1] = active ? key("KeyW", "ArrowUp") - key("KeyS", "ArrowDown") - stick.y : 0;
  to[2] = lookX;
  to[3] = lookY;
  to[4] = active ? bits : 0;
  to[5] = active ? pressed : 0;
  to[6] = zoom;
  to[7] = active ? 1 : 0;
  lookX = lookY = zoom = pressed = 0;
}

// ---- settings ----

const setting = (id, use) => {
  const control = $("#" + id), saved = localStorage.getItem("moon-" + id);
  if (saved !== null) control.value = saved;
  control.addEventListener("input", () => { localStorage.setItem("moon-" + id, control.value); use(Number(control.value)); });
  use(Number(control.value));
};
if (phone) $("#quality").value = "1";
setting("sensitivity", (value) => { sensitivity = value; });
setting("volume", setVolume);

// ---- start ----

const page = {
  phone, read, show,
  fail: stopWith,
  loading: (part) => { $("#loading").value = part; },
  message: (message) => receive[message.type]?.(message),
  ready(relief, size) {
    setRelief(relief, size);
    $("#loading").hidden = true;
    $("#join button").disabled = false;
  },
};

loadProfile().catch(() => problem("The server cannot be reached. Reload the page to try again."));
try {
  // Several processor cores are available only over HTTPS or on this computer itself.
  const { default: start } = await import(crossOriginIsolated ? "/games/moon/build/moon.js" : "/games/moon/build/moon-1.js");
  game = await start({ page, canvas: $("#game") });
  landmarks = Array.from({ length: 12 }, (_, i) => game.UTF8ToString(game._moon_landmark(i)).replace(/^the /, ""));
  setting("quality", (value) => game._moon_quality(value));
} catch (error) {
  console.error(error);
  if (!ended) stopWith("The game could not be loaded. Reload the page to try again, in a current browser.");
}
