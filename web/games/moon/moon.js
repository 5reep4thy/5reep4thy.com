// The page around the game: the lobby, the text on top of the picture, keyboard, mouse and
// touch. The game itself is C++, in game/src/.
import { drawChart, drawCompass, drawMap, drawMini, mapArea, setRelief } from "/games/moon/chart.js";
import { drawWrist } from "/games/moon/wrist.js";
import * as radio from "/games/moon/radio.js";
import * as station from "/games/moon/station.js";
import { showRecords } from "/games/moon/records.js";
import { blast, play, setVolume, startSound, updateSound, zap } from "/games/moon/sound.js";
import * as training from "/games/moon/training.js";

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
  12: { name: "Link the relays", color: "#ff8073", how: "Two sites. Each terminal shows the other site's order. Tell them, and take turns." },
  13: { name: "Turn the keys", color: "#fff280", how: "Two sites. Count down, and turn both keys at the same moment, three times." },
  14: { name: "Guide the crane", color: "#99e666", how: "Two sites. One moves the crane blind at A, the other says where to from B." },
  15: { name: "Find the probes", color: "#bf99ff", how: "One reads the bearings at the post and guides the others to what is buried." },
};
const tools = [null, { name: "Scanner", icon: "Scan" }, { name: "Grappling hook", icon: "Hook" }, { name: "Repair kit", icon: "Kit" }];
const parts = [null, { name: "Room", cost: 60, how: "Shelter, with air and a tool rack" }, { name: "Light", cost: 10, how: "For the long nights" },
  { name: "Turret", cost: 40, how: "Shoots aliens that come close" }, { name: "Antenna", cost: 30, how: "Keeps the radio going through a solar flare" }];
// Touch controls are for phones and tablets, not for laptops whose screen can be touched as well.
const phone = matchMedia("(pointer: coarse)").matches && !(Element.prototype.requestPointerLock && matchMedia("(any-pointer: fine)").matches && !/Android|Mobile/.test(navigator.userAgent));
let game, crew = new Map(), tasks = new Map(), landmarks = [], me = 0, playing = false, ended = false, fresh = true;

// ---- lobby ----

const status = (text) => { $("#lobby-status").textContent = text; };
function problem(text) {
  $("#problem").textContent = text;
  $("#problem").hidden = !text;
}
function stopWith(text) {
  ended = true;
  playing = false;
  radio.end();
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
  fresh = !player.score;
  if (player.score) form.querySelector(".hint").textContent = `Score ${player.score}. You have found ${player.found} of ${player.landmarks} landmarks.`;
}

$("#join").addEventListener("submit", async (event) => {
  event.preventDefault();
  const { name, colour } = event.target.elements, button = event.target.querySelector("button");
  startSound();  // browsers allow these only from a click, and the server's answer can take too long
  capture();
  if (phone) {  // iPhones allow neither
    Promise.resolve(document.documentElement.requestFullscreen?.()).then(() => screen.orientation?.lock?.("landscape")).catch(() => {});
  }
  button.disabled = true;
  problem("");
  try {
    const response = await fetch("/api/moon", { method: "POST", headers: { "X-Site": "1" }, body: JSON.stringify({ name: name.value.trim(), colour: Number(colour.value) }) });
    if (!response.ok) throw new Error((await response.json()).error);
    $("#lobby").hidden = true;
    $("#hud").hidden = false;
    playing = true;
    if (!captured()) capture();
    game._moon_play();
    radio.begin();
    if (fresh && !training.done()) training.begin();
  } catch (error) {
    document.exitPointerLock?.();
    if (document.fullscreenElement) document.exitFullscreen();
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
  return line;
}
// Where the clock, panels and notices are on a phone, so that no name of a place shows through them.
const covered = { at: 0, boxes: [] };
const halfWidth = (text) => text.length * 3.7 + 8;  // of a name, about
function isCovered(x, y, text) {
  const now = performance.now();
  if (now - covered.at > 150) {
    covered.at = now;
    covered.boxes = [...document.querySelectorAll("#top > :not(#notices, [hidden]), #notices p")].map((node) => node.getBoundingClientRect());
  }
  const half = halfWidth(text);  // and about 45 pixels high
  return covered.boxes.some((box) => x + half > box.left && x - half < box.right && y > box.top && y - 45 < box.bottom);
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
function showCode(list, text) {
  clearTimeout(codeTimer);
  if (list) $("#code p").textContent = text;
  $("#code").hidden = !list;
  if (!list) return;
  $("#code ol").replaceChildren(...list.map((which) => {
    const [text, color] = pylons[which - 1], line = element("li", {}, text);
    line.style.setProperty("--mark", color);
    return line;
  }));
  codeTimer = setTimeout(showCode, 1300);
}
// The same for whoever is at the survey post: how the others have to go.
let bearingsTimer = 0;
const ways = ["north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"];
function showBearings(list) {
  clearTimeout(bearingsTimer);
  $("#bearings").hidden = !list;
  if (!list) return;
  $("#bearings ol").replaceChildren(...list.map(({ id, far: metres, way }) => {
    const line = element("li", {}, element("b", {}, nameOf(id)), metres < 5 ? " is standing on it" : ` ${far(metres)} to the ${ways[way]}`);
    line.style.setProperty("--mark", suits[crew.get(id)?.colour]);
    return line;
  }));
  if (!list.length) $("#bearings ol").append(element("li", {}, "Nobody is out there yet"));
  bearingsTimer = setTimeout(showBearings, 1300);
}
// Whom the radio reaches. On the surface, that is everyone but those deep in the tunnels.
let signal = { base: true, linked: 0 };
function showSignal() {
  const others = [...crew.values()].filter(({ id }) => id !== me && signal.linked >>> (id - 1) & 1).map(({ name }) => name);
  $("#signal").hidden = flightMode !== 6;
  $("#signal").classList.toggle("lost", !signal.base);
  $("#signal b").textContent = signal.base ? "Base in reach" : others.length ? "No base" : "No signal";
  $("#signal span").textContent = signal.base || !others.length ? "" : `In touch with ${others.length > 3 ? `${others.length} people` : others.join(", ")}`;
}
// ---- the sky, races and matches ----

const clockText = (seconds) => `${Math.floor(seconds / 60)}:${String(Math.floor(seconds) % 60).padStart(2, "0")}`;
const long = { day: 2400, light: 0.66 };  // as in game/shared/world.h
let sky = { time: 0.12, at: 0, event: 0, stage: 0, until: 0 }, race = { stage: 0 }, match = { stage: 0 }, stock = 0, shots = 0, wrote = 0;
function put(id, title, text = "") {
  const node = $(id);
  node.hidden = !title;
  for (const [tag, words] of [["strong", title], ["p", text]]) { const line = node.querySelector(tag); if (line && line.textContent !== words) line.textContent = words; }
}
const left = (until) => Math.max(0, Math.ceil((until - performance.now()) / 1000));
// Several times a second, for what counts down.
function showPanels() {
  const time = (sky.time + (performance.now() - sky.at) / 1000 / long.day) % 1, light = time < long.light;
  const wait = Math.ceil(((light ? long.light : 1) - time) * long.day / 60), text = light ? `Day, sunset in ${wait} min` : `Night, sunrise in ${wait} min`;
  if ($("#hour").textContent !== text) $("#hour").textContent = text;
  const coming = sky.stage === 1, seconds = left(sky.until), outside = flightMode <= 2, away = !!view && mapArea(view).x > 0;
  if (showPanels.light && !light && outside) notice(`The sun is down. ${phone ? "Lamp, under the three dots," : "F"} switches your lamp on.`, true, 7);
  showPanels.light = light;
  if (!outside || !sky.stage || (away && sky.event !== 2)) put("#event", "");
  else if (sky.event === 1) put("#event", coming ? `Meteor shower in ${seconds} s` : `Meteor shower: ${seconds} s left`, "Get to the base or into a built room. A red ring shows where one comes down.");
  else if (sky.event === 2) put("#event", coming ? `Solar flare in ${seconds} s` : `Solar flare: ${seconds} s left`, coming ? "The radio will go quiet. Stay close to each other, the base or an antenna." : "Suits reach only 30 m. The base and antennas reach further.");
  else put("#event", "Moonquake", "Something has opened up nearby.");

  if (!race.stage) put("#race", "");
  else {
    const now = performance.now(), mine = race.racers.find(({ id }) => id === me);
    put("#race", race.stage === 1 ? `Race starts in ${left(race.from)}` : mine?.ms ? `Finished in ${raceTime(mine.ms)}` : `Race ${raceTime(now - race.from)}`);
    const words = race.racers.map(({ id, gates, ms }) => `${nameOf(id)} ${ms ? raceTime(ms) : race.stage === 1 ? "" : `${Math.max(0, gates - 1)}/${race.all}`}`.trim());
    if (String(words) !== race.shown) {
      race.shown = String(words);
      $("#race ol").replaceChildren(...words.map((text, i) => {
        const line = element("li", {}, text);
        line.style.setProperty("--suit", suits[crew.get(race.racers[i].id)?.colour]);
        return line;
      }));
    }
  }
  if (!match.stage || flightMode !== 5) put("#match", "");
  else {
    const team = match.teams.findIndex((people) => people >>> (me - 1) & 1);
    put("#match", match.stage === 1 ? `Match starts in ${left(match.until)}` : `West ${match.goals[0]} : ${match.goals[1]} East \u00b7 ${clockText(left(match.until))}`,
      team < 0 ? "Float into the ball court to join." : `You play for the ${["west", "east"][team]}. Score in the ${["east", "west"][team]} hoop.`);
  }
}
const raceTime = (ms) => `${Math.floor(ms / 60000)}:${((ms % 60000) / 1000).toFixed(1).padStart(4, "0")}`;
setInterval(() => { if (playing) showPanels(); }, 200);

let darkTimer = 0;
const nameOf = (id) => id === me ? "You" : crew.get(id)?.name ?? "Someone";

const receive = {
  connected() { $("#lost")?.remove(); },
  disconnected() {
    if (ended || $("#lost")) return;
    $("#notices").append(element("p", { id: "lost" }, "Connection lost. Trying again."));
  },
  graphics({ lost }) {
    $("#dark")?.remove();
    clearTimeout(darkTimer);
    if (!lost) return;
    const line = element("p", { id: "dark" }, "This device has paused the graphics. They should be back in a moment.");
    $("#notices").append(line);
    darkTimer = setTimeout(() => { line.textContent = "The graphics have not come back. Reload the page to go on."; }, 12000);
  },
  welcome({ id }) {
    if (!me) {
      if (!training.running()) notice("Welcome to the Moon");
      if (!training.running()) notice(phone ? "Follow the columns of light to the tasks" : "Follow the columns of light to the tasks. Rovers are parked behind the landing pad.", true, 9);
      if (!phone && !training.running()) notice("Hold C to talk to the crew. Tab shows who is here.", true, 9);
    }
    const upright = matchMedia("(orientation: portrait)");
    if (!me && phone && upright.matches) {
      const line = notice("Turn your phone sideways to play", false, 9);
      upright.addEventListener("change", () => line.remove(), { once: true });
    }
    me = id;
    showCode();
    showBearings();
  },
  sky({ time, event, stage, left, far: away }) {
    const fresh = event !== sky.event || stage !== sky.stage, felt = event === 2 || away < 4000;  // not on the far side
    sky = { time, at: performance.now(), event, stage, until: performance.now() + left * 1000 };
    if (fresh && stage && felt && flightMode <= 2) {
      if (event === 3) { blast(0.8, 3); notice(`Moonquake! The ground opened ${far(away)} from here.`, false, 8); } else alarm();
    }
    showPanels();
  },
  strike({ far: away }) { blast(0.9 * Math.exp(-away / 70), 1.1); },
  note({ text }) { notice(text, true); },
  noTool() { notice("You have no tool. Take one from the rack outside the base.", true); },
  parts({ stock: now, count, own }) { stock = now; $("#built").textContent = `${count} of 60 places are used, ${own} by you.`; if ($("#build").open) showParts(); },
  planned() { put("#building", ""); },
  whyNot({ text }) { receive.whyNot.text = text; },
  scan({ id, count }) { notice(count ? `${id === me ? "The scanner" : nameOf(id)} found ${count} ${count === 1 ? "thing" : "things"} nearby` : "The scanner found nothing nearby", true); },
  toolUsed({ id, tool, far: away }) {
    const loud = Math.max(0, 1 - away / 60) * 0.08;
    if (loud) play({ 1: [[520, 0], [780, 0.12], [1170, 0.24]], 2: [[300, 0], [160, 0.05]], 3: [[440, 0], [554, 0.08], [659, 0.16]] }[tool] ?? [], loud);
    if (tool === 3 && id !== me && away < 7) notice(`${nameOf(id)} patched you up`, true);
  },
  race({ stage, time, all, racers }) {
    const was = race.stage;
    race = { stage, all, racers, from: performance.now() + (stage === 1 ? 1 : -1) * time * 1000 };
    if (stage === 1 && !was) notice("A race starts soon. Bring a rover to the grid south-east of the base to join.", true, 8), play([[523, 0], [523, 0.2]]);
    if (stage === 2 && was !== 2) notice(racers.some(({ id }) => id === me) ? "Go! Follow the green gate." : "The race is on"), play([[1047, 0]], 0.12);
    showPanels();
  },
  match({ stage, left, goals, teams }) {
    if (stage === 2 && match.stage !== 2 && flightMode === 5) notice("The match is on!"), play([[1047, 0]], 0.1);
    match = { stage, goals, teams, until: performance.now() + left * 1000 };
    showPanels();
  },
  farSide() {},
  farUsed({ id, kind }) {
    const mine = id === me;
    if (kind === 1) notice(mine ? "The reactor is running. There is air further out now." : `${nameOf(id)} started the reactor`, true), play([[110, 0], [165, 0.2], [220, 0.4]]);
    if (kind === 2) notice(mine ? "The dish points home" : `${nameOf(id)} turned a dish`, true), play([[330, 0], [495, 0.1]]);
    if (kind === 4 && mine) notice("Last entry: \u201cThe dishes are off and so are we. Whoever reads this: start the reactor, turn all three towards home, and say hello from us.\u201d", true, 13);
    if (kind === 5 && mine) notice("You listen to the sky. Nothing from Earth gets round here. It is the quietest place there is.", true, 9), play([[90, 0], [1870, 0.8], [1865, 1.7]], 0.03);
  },
  crew({ list }) {
    const before = crew;
    crew = new Map(list.map((person) => [person.id, person]));
    if (before.size) {
      for (const [id, person] of crew) if (!before.has(id)) say(0, `${person.name} has landed.`);
      for (const [id, person] of before) if (!crew.has(id)) say(0, `${person.name} has left.`);
    }
    radio.setCrew(list, me);
    showSignal();
    $("#crew ul").replaceChildren(...list.sort((a, b) => b.score - a.score).slice(0, 12).map((person) => {
      const line = element("li", {}, person.id === me ? `${person.name} (you)` : person.name, element("small", {}, String(person.score)));
      line.dataset.id = person.id;
      line.style.setProperty("--suit", suits[person.colour]);
      return line;
    }));
    showRadio();
  },
  tasks({ level, done, needed, list }) {
    $("#base").textContent = phone ? `Level ${level} \u00b7 ${list.length} tasks` : `Base level ${level}`;
    $("#base-progress").value = done / needed;
    tasks = new Map(list.map((task) => [task.id, task]));
    const lines = $("#tasks ul");
    // Changed in place, as this comes several times a second while people work.
    for (const line of [...lines.children]) if (tasks.get(Number(line.dataset.id))?.kind !== Number(line.dataset.kind)) line.remove();
    for (const task of list) {
      const look = taskLook[task.kind];
      let line = lines.querySelector(`[data-id="${task.id}"]`);
      if (!line) {
        line = element("li", {}, element("strong", {}, look.name), element("p"), element("progress", { max: 1, ariaLabel: "Progress" }));
        line.dataset.id = task.id;
        line.dataset.kind = task.kind;
        line.style.setProperty("--mark", look.color);
        lines.append(line);
      }
      const text = task.kind === 1 && task.finished ? `${task.finished} of ${task.items} collected.`
        : task.kind === 2 && task.workers === 1 && task.needed === 2 ? "Needs two: one at the generator, one at the mast."
        : task.kind === 6 && task.finished ? `${task.finished} of 4 pylons pressed.`
        : (task.kind === 8 || task.kind === 9) && (task.finished || task.workers) ? `${task.finished} of ${task.items} brought in.`
        : task.kind === 10 && task.workers ? `${task.workers} of ${task.needed} on at the same time.`
        : task.kind === 11 && task.needed ? `${task.workers} of ${task.needed} destroyed.`
        : task.kind === 12 && task.workers > 1 ? (task.finished ? `${task.finished} of 6 pressed. Site ${task.finished % 2 ? "B" : "A"} is next.` : "Site A goes first. Tell the other site its order.")
        : task.kind === 13 && task.workers > 1 ? `${Math.round(task.progress * 3)} of 3 rounds. Count down together.`
        : task.kind === 14 && task.workers > 1 ? `${Math.round(task.progress * 3)} of 3 loads placed.`
        : task.kind >= 12 && task.kind <= 14 && task.workers ? "Someone is at one site. The other needs someone too."
        : task.kind === 15 && task.progress ? `${Math.round(task.progress * 3)} of 3 found.`
        : task.kind === 15 && task.workers ? "Someone is at the post. Go out and ask them for the way."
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
    if (id === me && flightMode === 6 && !signal.linked) notice("No signal. Nobody heard that.", true);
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
    } else if (kind === 16) {
      notice("The keys were not turned together. Start again.", true);
      play([[196, 0], [147, 0.15]]);
    } else if (kind === 17) {
      notice({ 13: "Together!", 14: "The load is in place", 15: "A probe is found" }[tasks.get(which)?.kind] ?? "Done", true);
      play([[523, 0], [784, 0.1]]);
    } else if (kind === 18) {
      if (id === me) notice(`You picked up a ${which === 1 ? "meteorite" : "geode"}`, true), play([[988, 0], [1319, 0.09]]);
    } else if (kind === 19) {
      notice("The far side is in touch with home", false, 8);
      play([[392, 0], [523, 0.15], [784, 0.3], [1047, 0.45]]);
    } else if (kind === 20) {
      notice(id === me ? "You won the race!" : `${nameOf(id)} won the race`, false, 7);
      play([[523, 0], [659, 0.1], [784, 0.2], [1047, 0.3]]);
    } else if (kind === 21) {
      const text = which ? `The ${which === 1 ? "west" : "east"} team won the match` : "The match ended in a draw";
      if (flightMode === 5) notice(text, false, 7), play([[523, 0], [659, 0.1], [784, 0.2]]);
      else say(0, `${text}.`);
    } else if (kind === 22) {
      if (id === me) notice(`${parts[which].name} built`, true), play([[262, 0], [392, 0.1], [523, 0.2]]);
      else say(0, `${nameOf(id)} built ${which === 4 ? "an" : "a"} ${parts[which].name.toLowerCase()}.`);
    }
  },
  achievement({ id, name }) {
    if (id !== me) return say(0, `${nameOf(id)} earned \u201c${name}\u201d.`);
    notice(`Achievement: ${name}`, false, 8);
    play([[659, 0], [784, 0.1], [988, 0.2], [1319, 0.3]]);
  },
  things: station.changed,
  cave({ open }) {
    if (open !== receive.cave.open && flightMode === 6) play(open ? [[196, 0], [262, 0.12]] : [[262, 0], [165, 0.12]], 0.07);
    receive.cave.open = open;
  },
  caveUsed({ id, kind }) {
    const who = nameOf(id);
    if (kind === 2) notice(id === me ? "The post is on: light, air and signal" : `${who} switched on a post`, true);
    if (kind === 3) notice(id === me ? "You found a crystal" : `${who} found a crystal`, true);
    if (kind === 4) notice(id === me ? "You touched the heart of the Moon. It is warm." : `${who} reached the heart of the Moon`, false, 8);
    play({ 2: [[330, 0], [495, 0.1]], 3: [[988, 0], [1319, 0.09], [1760, 0.18]], 4: [[220, 0], [277, 0.25], [330, 0.5], [440, 0.75]] }[kind] ?? [[440, 0]], 0.07);
  },
  signal({ base, linked }) {
    const lost = signal.base && !base;
    signal = { base, linked };
    showSignal();
    if (lost && flightMode === 6) { notice("You lost the base. Posts and crewmates pass the signal on.", true, 7); play([[440, 0], [330, 0.12], [220, 0.24]], 0.06); }
  },
  used(what) { station.used(what, { me, nameOf, notice, say }); },
  room({ room, name }) {
    station.entered(room);
    if (name && name !== receive.room.last) notice(receive.room.last = name, true, 3);
  },
  bearings({ list }) { showBearings(list); },
  sos({ id }) {
    if (id === me) return notice(flightMode !== 6 ? "SOS sent. Everyone sees where you are." : signal.linked ? "SOS sent to those in reach." : "No signal. Nobody heard that.", true);
    notice(`SOS from ${nameOf(id)}. Follow the red light.`, false, 8);
    alarm();
  },
  shift({ left, done, goal }) { shift = { end: performance.now() + left * 1000, done, goal }; },
  code({ task, list }) { showCode(list, tasks.get(task)?.kind === 12 ? "Tell the other site to press" : "Press in this order"); },
  fired() { shots++; zap(0.1); },
  shot() { zap(0.04); },
  bump({ speed, ground }) {
    notice(ground ? `You hit the ground at ${Math.round(speed)} m/s` : `Hit at ${speed.toFixed(1)} m/s. Dock at less than 2 m/s.`, true);
    play([[90, 0], [70, 0.05]], 0.16);
  },
  ping({ id }) {
    if (id !== me) say(id, "points something out.");
    play([[1175, 0], [1175, 0.12]], 0.05);
  },
  view({ first }) {
    $("#view").value = first ? "1" : "0";
    localStorage.setItem("moon-view", $("#view").value);
    showView();
    notice(first ? phone ? "First person. Wrist, under the three dots, shows your computer." : "First person. Hold the right mouse button to aim, and press B for your wrist computer." : "Third person", true);
  },
  noWrist() { notice(`The wrist computer is for first person. ${phone ? "View" : "V"} changes to it.`, true); },
  rescued() { notice("You ran out of oxygen. The crew brought you back.", false, 7); },
  goodbye({ text }) { stopWith(text); },
};

// ---- every frame ----

const levers = ["North", "East", "South", "West"];
const prompts = {
  1: () => "Hold to collect", 2: (n) => n > 1 ? `Hold to repair. ${n} people are on it` : "Hold to repair", 3: () => "Hold to load the pod",
  4: () => "Bring a rover close to load this", 5: () => "Drive the rover", 6: () => "Ride along", 7: (value) => value & 2 ? `Get out. ${phone ? "Race" : "H"} starts a race` : "Get out",
  8: (n) => `${n} more ${n === 1 ? "circle needs" : "circles need"} someone`, 9: () => "Hold still",
  10: () => "Hold to run the generator", 11: () => "Hold to run the drill", 12: (n) => `Hold to press ${pylons[n - 1][0].toLowerCase()}`,
  13: (relay) => relay ? "Tell the other site its order" : "Read this order out to the others", 14: (space) => space ? "Hold to grab the crate" : "Hold to pick up the power cell",
  15: (space) => space ? "Bring it into the hub" : "Carry it to the reactor", 16: (on) => on ? "Hold to keep this breaker on" : "Hold to switch the breaker on",
  17: (id) => `Hold to help ${nameOf(id)} up`, 18: () => "Give up and start again at the base", 19: () => "Ride the capsule down to the base",
  20: (taken) => taken ? "Ride along in the rocket" : "Board the rocket", 21: (pilot) => pilot ? `Go aboard the station. ${phone ? "Up" : "Space"} undocks` : "Go aboard the station",
  22: () => "The mast has no power. Someone has to run the generator", 23: (pilot) => pilot ? `Get out. ${phone ? "The stick" : "W"} takes off` : "Get out",
  24: (on) => on ? "Turned. Now the other one!" : "Turn the key, together with the other site", 25: (way) => `Hold to move the load ${levers[way].toLowerCase()}`,
  26: () => "Guide the others from here", 27: (guided) => guided ? "Hold to dig" : "Someone has to be at the survey post before you can dig",
  28: (value) => station.things[value >> 4].does(value & 15), 29: () => `Stop looking. ${phone ? "The stick zooms" : "The wheel zooms, or W and S"}`, 30: () => "Throw the ball where you look",
  31: (what) => ({ 1: "Take the lift up", 9: "Take the lift down into the tunnels", 2: "Switch the post on", 3: "Take the crystal", 4: "Touch the heart",
    5: "The door is open while you stand here. Let someone through" })[what] ?? "",
  32: (tool) => `Take the ${tools[tool].name.toLowerCase()}`, 33: (what) => `Pick up the ${what === 1 ? "meteorite" : "geode"}`,
  34: (bad) => bad ? receive.whyNot.text || "It can't stand here" : "Build it here",
  35: (what) => what & 16 ? "This dish has no power. Start the reactor first" : what & 8 && (what & 7) === 2 ? "This dish points home"
    : { 1: "Start the reactor", 2: "Turn the dish towards home", 3: "Fly home in the old lander", 4: "Read the last log", 5: "Listen to the sky" }[what & 7],
};
const kinds = { 1: "task", 2: "landmark", 3: "person", 4: "rover", 5: "ping", 6: "base", 7: "item", 8: "alien", 9: "sos", 10: "pylon", 11: "station", 12: "helper", 13: "breaker", 14: "site", 15: "lever", 16: "thing", 17: "cave", 18: "scan", 19: "gate", 20: "find", 21: "far", 22: "rack" };
const labels = new Map();
let lastPrompt = "", view = null, shape = null, chart = null, suit = {};

const far = (metres) => metres >= 1000 ? `${(metres / 1000).toFixed(1)} km` : `${Math.round(metres)} m`;
function describe(kind, id) {
  if (kind === "task") return tasks.get(id) && [taskLook[tasks.get(id).kind].name, taskLook[tasks.get(id).kind].color];
  if (kind === "site") {
    const look = taskLook[tasks.get(id >> 1)?.kind];
    return look && [`${look.name}: ${id % 2 ? "B" : "A"}`, look.color];
  }
  if (kind === "thing") return [station.things[id >> 5].name, station.things[id >> 5].color];
  if (kind === "cave") return { 1: ["Tunnel lift", "#ffb866"], 2: ["Post", "#8fd0ff"], 3: ["Crystal", "#5cf0c8"], 4: ["The heart", "#ff6f9c"] }[id >> 5];
  if (kind === "scan") return { 1: ["Find", "#8fd0ff"], 2: ["Alien", "#ff4b3e"], 3: ["Unknown signal", "#ffffff"], 4: ["Task item", "#8cc4ff"], 5: ["Probe", "#bf99ff"], 6: ["Crystal", "#5cf0c8"] }[id >> 6];
  if (kind === "gate") return [id ? id === 11 ? "Finish" : id === 1 ? "Start" : `Gate ${id - 1}` : "Race course", id ? "#5cf08c" : "#ffab4a"];
  if (kind === "find") return { 1: ["Meteorite", "#ff9a4d"], 2: ["Geode", "#d9a3ff"], 3: ["Moonquake crack", "#ff8a4d"] }[id >> 8];
  if (kind === "far") return { 0: ["Far side", "#9fe8c0"], 1: ["Reactor", "#8fd0ff"], 2: [id % 2 ? "Dish, linked" : "Dish", id % 2 ? "#5cf08c" : "#ffb866"], 3: ["Old lander", "#ffb866"], 4: ["Log", "#7cc8ff"], 5: ["Listening post", "#c9d1e0"] }[id >> 5];
  if (kind === "rack") return ["Tool rack", "#ffb866"];
  if (kind === "lever") return [levers[id], taskLook[14].color];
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
  const [oxygen, fuel, speed, heading, x, z, mode, prompt, value, progress, jet, motor, step, effort, , , health, down, target, up, port, closing, angle, side, first, sighted, range, power, wait, building] = frame;
  const places = [], seen = new Set(), width = innerWidth, height = innerHeight;
  for (let i = 0; i < data.length; i += 8) {
    const kind = kinds[data[i]], id = data[i + 1], distance = data[i + 4], visible = data[i + 5];
    const [text, color] = describe(kind, id) ?? [];
    if (text === undefined) continue;
    places.push({ kind, id, text, color, distance, x: data[i + 6], z: data[i + 7] });
    const near = { rover: 120, person: 700, base: 1e9, landmark: 1e9, task: 1e9, ping: 1e9, item: 0, alien: 0, sos: 1e9, pylon: 90, station: 1e9, helper: 90, breaker: 200, site: 1e9, lever: 14, thing: 9, cave: 900, scan: 1e9, gate: 1e9, find: 400, far: 1e9, rack: 40 }[kind];
    if (!visible || distance > near || (distance > 3000 && mode < 3 && ["task", "site", "landmark", "station"].includes(kind)) || (kind === "base" && distance < 70) || (kind === "gate" && !id && distance > 250) || (kind === "rover" && distance < 5)) continue;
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
    // On a phone held sideways, the buttons are along both edges. Held upright, names would be cut off there.
    const edge = !phone ? 0 : width > height ? 150 : halfWidth(text), across = Math.max(edge, Math.min(width - edge, data[i + 2] * width)), level = data[i + 3] * height;
    label.node.style.transform = `translate(${across.toFixed(1)}px, ${level.toFixed(1)}px)`;
    if (phone) label.node.classList.toggle("covered", kind !== "sos" && isCovered(across, level, text));
  }
  for (const [key, label] of labels) if (!seen.has(key)) { label.node.remove(); labels.delete(key); }

  $("#oxygen meter").value = oxygen;
  $("#oxygen").classList.toggle("low", oxygen < 0.25);
  $("#fuel meter").value = fuel;
  $("#fuel").hidden = mode !== 0 && mode !== 6;
  $("#health meter").value = health;
  $("#health").classList.toggle("low", health < 0.35);
  $("#hud").classList.toggle("down", down > 0);
  $("#cross").classList.toggle("target", target > 0);
  $("#hud").classList.toggle("sighted", sighted > 0);
  $("#hud").classList.toggle("wrist", first > 1);
  $("#hud").classList.toggle("bare", first > 0 && $("#panels").value === "1");
  const aimed = sighted ? `${range < 0 ? "\u2013" : range < 100 ? `${range.toFixed(1)} m` : far(range)}  ${power.toFixed(1)}\u00d7` : "";
  if (aimed !== show.aimed) { $("#range").hidden = !aimed; $("#range").textContent = show.aimed = aimed; }
  suit = { oxygen, fuel, health, speed, mode };
  showClock();
  showButtons(mode, down, health);
  showFlight(mode, { up, speed, port, closing, angle, side });
  if (mode !== show.mode) {
    show.mode = mode;
    if (mode === 3 && !show.flown) { show.flown = true; notice(phone ? "Push the stick up to climb. Then fly where you look. The eye shows the docking camera." : "Hold W to climb. Then the rocket flies where you look. The station is marked in blue.", true, 12); }
    $("#hud").classList.toggle("below", mode === 6);
    $("#map-text").textContent = mode === 6 ? "Where you, or crewmates in touch with you, have been." : "Click the map to point a place out to the crew.";
    showSignal();
    if (mode === 6) notice(phone ? "It is pitch dark. The torch button lights the way, and charts it." : "It is pitch dark. F switches your torch on. Your chart shows only where you or those in touch have been.", true, 10);
    if (mode === 5) notice(phone ? "You float: fly where you look. The arrows go up and down. The way in is at the back of the hangar." : "You float: W flies where you look, Space and Shift go up and down. The way in is at the back of the hangar.", true, 8);
  }
  const carried = tools[crew.get(me)?.tool], onGrid = prompt === 7 && value & 2;
  const toolText = carried ? `${carried.name}${wait > 0 ? ` ${Math.ceil(wait)} s` : ""}` : "";
  if ($("#tool").textContent !== toolText) $("#tool").textContent = toolText;
  $("#tool").classList.toggle("waits", wait > 0);
  if (phone) {
    const button = $("#touch .tool"), words = onGrid ? "Race" : wait > 0 ? `${Math.ceil(wait)} s` : carried?.icon ?? "Tool";
    button.hidden = down > 0 || !(onGrid || [0, 5, 6].includes(mode));
    if (button.textContent !== words) button.textContent = words;
  }
  if (building) {
    put("#building", `${parts[building].name}, ${parts[building].cost} of ${stock}`, phone ? "Look where it should go, then fire to build. The ring button stops." : "Look where it should go, and click to build. N or the right button stops.");
    $("#building").classList.toggle("bad", value > 0);
  }
  show.building = building;
  const pace = `${Math.round(speed * 3.6)} km/h`;
  if ($("#speed").textContent !== pace) $("#speed").textContent = pace;
  const text = prompt ? prompts[prompt](value) : "";
  if (text !== lastPrompt) {
    lastPrompt = text;
    $("#prompt").hidden = !text;
    $("#prompt").classList.toggle("info", [4, 8, 9, 13, 15, 22, 26].includes(prompt) || (prompt === 31 && value === 5) || (prompt === 27 && !value));
    $("#prompt span").textContent = text;
  }
  $("#prompt progress").hidden = !progress;
  $("#prompt progress").value = progress;
  if (oxygen < 0.25 && !show.warned) notice(mode === 6 ? "Oxygen is low. Go to a lift or to a post that is on." : "Oxygen is low. Go to the base or get in a rover.", false, 7), play([[988, 0], [740, 0.18], [988, 0.36]]);
  show.warned = oxygen < 0.25 || (show.warned && oxygen < 0.4);

  view = { x, z, heading, places, me: suits[crew.get(me)?.colour] ?? "#ffffff" };
  if (mode === 6) {
    const [across, down, cell, west, north] = shape ??= [0, 1, 2, 3, 4].map((what) => game._moon_chart_shape(what));
    const at = game._moon_chart();
    chart = { cells: game.HEAPU8.subarray(at, at + across * down), across, down, cell, west, north };
    drawChart($("#mini"), view, chart, 45);
    if ($("#map").open) drawChart($("#map canvas"), view, chart);
  } else {
    drawMini($("#mini"), view);
    if ($("#map").open) drawMap($("#map canvas"), view);
  }
  // A voice comes from where its owner is. In the tunnels a signal is weak after 25 m, in a solar
  // flare even sooner, and otherwise only far across the Moon.
  radio.place((id) => {
    const person = places.find((place) => place.kind === "person" && place.id === id);
    if (!person) return null;
    const reach = sky.event === 2 && sky.stage === 2 && mode <= 2 ? [12, 30] : mode === 6 ? [25, 60] : [300, 3000];
    return { distance: person.distance, angle: Math.atan2(person.x - x, -(person.z - z)) + heading, weak: Math.max(0, Math.min(1, (person.distance - reach[0]) / (reach[1] - reach[0]))) };
  });
  if (training.running()) {
    const { finished, passed, title, text, part } = training.follow({ mode, x, z, jet, sighted, shots, wrote, talks: radio.talking() }, phone);
    put("#training", finished ? "" : title, text);
    $("#training progress").value = part ?? 0;
    if (passed) play([[659, 0], [880, 0.09]]);
    if (finished) notice("That is all you need. Follow a column of light to the first task.", false, 9), play([[523, 0], [659, 0.1], [784, 0.2]]);
  }
  drawCompass($("#compass canvas"), view);
  updateSound({ jet, motor, step, effort });
}

// ---- input ----

const held = new Set();
let pressed = 0, lookX = 0, lookY = 0, zoom = 0, sensitivity = 1;
const stick = { x: 0, y: 0, run: false, keep: false }, touchHeld = new Map();  // button to bits
let flightMode = 0;  // how the player gets about; see data-modes in the page
function stopStick() {
  Object.assign(stick, { x: 0, y: 0, run: false, keep: false });
  $("#stick").classList.remove("run");
  $("#stick b").classList.remove("on");
  $("#stick i").style.transform = "";
}
// Only the buttons that do something right now.
function showButtons(mode, down, health) {
  const state = `${mode} ${down > 0} ${health < 0.35}`;
  if (state === showButtons.state) return;
  showButtons.state = state;
  if (flightMode !== mode || down) stopStick();
  flightMode = mode;
  if (!phone) return;
  for (const button of $("#touch").querySelectorAll("[data-modes]")) button.hidden = down > 0 || !button.dataset.modes.split(" ").includes(String(mode));
  $("#touch .sos").hidden = !(down > 0 || health < 0.35);
}
const looks = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -0.6], ArrowDown: [0, 0.6] };
const presses = { KeyE: 1, KeyF: 2, KeyV: 4, KeyG: 8, KeyQ: 16, KeyX: 32, KeyB: 64, KeyH: 128 };
let firing = false, aiming = false;
const typing = () => !$("#chat form").hidden;
const busy = () => typing() || !!document.querySelector("dialog[open]");
const captured = () => document.pointerLockElement === $("#game");

let retry = 0;
function capture(again = true) {
  if (phone || ended) return;
  // Refused for about a second after Escape, so it is tried once more by itself. After that the
  // page asks for a click.
  clearTimeout(retry);
  if (again) retry = setTimeout(() => { if (playing && !busy() && !captured()) capture(false); }, 1400);
  Promise.resolve($("#game").requestPointerLock?.()).catch(() => {});
}
function letGo() { firing = aiming = false; radio.press(false); held.clear(); touchHeld.clear(); stopStick(); }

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
    wrote++;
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
  if (dialog.id === "records") showRecords(dialog, element, suits);
  if (dialog.id === "people") showPeople();
  if (dialog.id === "build") showParts();
  document.exitPointerLock?.();
  dialog.showModal();
}
// ---- building ----

const canBuild = () => flightMode === 0;
function showParts() {
  $("#stock").textContent = stock;
  for (const [i, button] of [...$("#parts").children].entries()) button.disabled = stock < parts[i + 1].cost || !canBuild();
}
$("#parts").append(...parts.slice(1).map(({ name, cost, how }, i) => element("button", { type: "button", onclick: () => { $("#build").close(); game._moon_build(i + 1); } },
  element("span", {}, name, element("b", {}, String(cost))), element("small", {}, how))));
$("#take-down").addEventListener("click", () => { $("#build").close(); game._moon_take_down(); });
function build() {
  if (show.building) { game._moon_build(0); return put("#building", ""); }
  if (!canBuild()) return notice("You can build on foot, outside near the base.", true);
  open($("#build"));
}
function skipTraining() {
  training.skip();
  if (!training.running()) put("#training", "");
}
$("#training button").addEventListener("click", skipTraining);
$("#train").addEventListener("click", () => { $("#menu").close(); training.begin(); });

for (const dialog of document.querySelectorAll("dialog")) {
  dialog.addEventListener("close", () => { if (!document.querySelector("dialog[open]")) capture(); });
  dialog.querySelector("[data-close]").addEventListener("click", () => dialog.close());
}
$("#map canvas").addEventListener("click", ({ offsetX, offsetY, target }) => {
  if (flightMode === 6) return notice("There is no signal for that down here.", true);
  const area = mapArea(view);
  game._moon_point(area.x + (offsetX / target.clientWidth - 0.5) * area.shown, area.z + (offsetY / target.clientHeight - 0.5) * area.shown);
});

addEventListener("keydown", (event) => {
  if (!playing) return;
  if (typing()) {
    if (event.code === "Escape") closeChat();
    return;
  }
  for (const [code, id] of Object.entries({ KeyM: "map", KeyL: "records", KeyN: "build", Tab: "people" }))
    if (event.code === code && !event.repeat && $("#" + id).open && !(code === "Tab" && $("#people").contains(document.activeElement) && document.activeElement !== $("#people"))) { event.preventDefault(); return $("#" + id).close(); }
  if (busy() || event.metaKey || event.ctrlKey || event.altKey) return;
  if (event.code === "Enter" || event.code === "KeyT") { event.preventDefault(); return openChat(); }
  if (event.code === "KeyM") return open($("#map"));
  if (event.code === "KeyL") return open($("#records"));
  if (event.code === "Tab") { event.preventDefault(); return open($("#people")); }
  if (event.code === "KeyN" && !event.repeat) return build();
  if (event.code === "KeyY" && !event.repeat && training.running()) return skipTraining();
  if (event.code === "KeyC") return radio.press(true);
  if (event.code === "Escape") return open($("#menu"));  // when the mouse was not captured
  if (["Space", "Tab", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"].includes(event.code)) event.preventDefault();
  if (!event.repeat) pressed |= presses[event.code] ?? 0;
  held.add(event.code);
});
addEventListener("keyup", (event) => { held.delete(event.code); if (event.code === "KeyC") radio.press(false); });
addEventListener("blur", letGo);

// Escape frees the mouse without a key event, so that opens the menu.
document.addEventListener("pointerlockchange", () => {
  settling = 1;
  if (!captured() && playing && !busy()) open($("#menu"));
});
document.addEventListener("mousedown", (event) => { if (!captured()) return; if (event.button === 0) firing = true; if (event.button === 2) aiming = true; });
document.addEventListener("mouseup", (event) => { if (event.button === 0) firing = false; if (event.button === 2) aiming = false; });
$("#game").addEventListener("contextmenu", (event) => event.preventDefault());
$("#game").addEventListener("click", () => { if (playing && !busy() && !captured()) capture(); });
let settling = 0;  // the first move after the mouse is captured can be a jump from where it was
document.addEventListener("mousemove", (event) => {
  // Without the mouse, dragging works too.
  if (!captured() && !(playing && !phone && !busy() && event.buttons & 1)) return;
  if (settling && settling--) return;
  // Some browsers report a jump now and then.
  if (Math.abs(event.movementX) > 400 || Math.abs(event.movementY) > 400) return;
  lookX += event.movementX * 0.0022 * sensitivity;
  lookY += event.movementY * 0.0022 * sensitivity;
});
$("#game").addEventListener("wheel", (event) => {
  event.preventDefault();
  // A wheel sends a few large steps, a trackpad very many small ones, and more after the fingers
  // are gone. Pinching and swiping sideways are not meant as zoom at all.
  if (event.ctrlKey || Math.abs(event.deltaX) > Math.abs(event.deltaY)) return;
  const steps = event.deltaMode ? event.deltaY / 1.5 : event.deltaY / (Math.abs(event.deltaY) < 50 ? 300 : 60);
  zoom += Math.max(-2, Math.min(2, steps));
}, { passive: false });

if (phone) {
  document.body.classList.add("touch");
  $("#touch-keys").hidden = false;
  $("#keys").hidden = true;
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

  // The stick appears under the thumb. Pushed far up it runs, and let go up there it keeps running.
  const area = $("#stick"), ring = $("#stick div"), knob = $("#stick i"), lock = $("#stick b");
  let start = null;
  const push = (event) => {
    const reach = ring.clientWidth / 2 || 60, x = (event.clientX - start.x) / reach, y = (event.clientY - start.y) / reach;
    const long = Math.max(1, Math.hypot(x, y));
    [stick.x, stick.y] = [x / long, y / long];
    stick.run = y < -1.25 && Math.abs(x) < 1.1;
    stick.keep = y < -1.6 && Math.abs(x) < 1.1;
    knob.style.transform = `translate(${stick.x * reach * 0.7}px, ${stick.y * reach * 0.7}px)`;
    lock.classList.toggle("on", stick.keep);
    area.classList.toggle("run", stick.run && flightMode === 0);
  };
  area.addEventListener("pointerdown", (event) => {
    if (start) return;
    area.setPointerCapture(event.pointerId);
    start = { x: event.clientX, y: event.clientY, id: event.pointerId };
    const box = area.getBoundingClientRect();
    ring.style.left = `${event.clientX - box.left}px`;
    ring.style.top = `${event.clientY - box.top}px`;
    lock.style.left = ring.style.left;
    lock.style.top = `${event.clientY - box.top - ring.clientWidth * 0.85}px`;
    area.classList.add("held");
    push(event);
  });
  area.addEventListener("pointermove", (event) => { if (event.pointerId === start?.id) push(event); });
  area.addEventListener("lostpointercapture", (event) => {
    if (event.pointerId !== start?.id) return;
    start = null;
    const keep = stick.keep && flightMode === 0;
    for (const node of [ring, lock]) node.style.left = node.style.top = "";
    area.classList.remove("held");
    if (keep) [stick.x, stick.y] = [0, -1];
    else stopStick();
  });

  // Whatever is held can also be dragged, to aim or look with the same thumb.
  const holdable = (button, hold, press) => {
    let id = null, last;
    button.addEventListener("pointerdown", (event) => {
      event.preventDefault();
      if (id !== null || button.classList.contains("info")) return;
      pressed |= press;
      button.setPointerCapture(event.pointerId);
      id = event.pointerId, last = event;
      touchHeld.set(button, hold);
      button.classList.add("on");
    });
    button.addEventListener("pointermove", (event) => {
      if (event.pointerId !== id) return;
      lookX += (event.clientX - last.clientX) * 0.006 * sensitivity;
      lookY += (event.clientY - last.clientY) * 0.006 * sensitivity;
      last = event;
    });
    // Also comes when the button is hidden under the finger.
    button.addEventListener("lostpointercapture", (event) => {
      if (event.pointerId !== id) return;
      id = null;
      touchHeld.delete(button);
      button.classList.remove("on");
    });
  };
  holdable($("#prompt"), 4, 1);
  const talk = $("#touch .talk");
  talk.addEventListener("pointerdown", (event) => { event.preventDefault(); talk.setPointerCapture(event.pointerId); radio.press(true); });
  talk.addEventListener("lostpointercapture", () => radio.press(false));
  const more = (open) => { $("#more").hidden = !open; $("#touch .more").setAttribute("aria-expanded", open); };
  $("#touch .more").addEventListener("click", () => more($("#more").hidden));
  for (const button of $("#touch").querySelectorAll("button[data-hold], button[data-press], button[data-do]")) {
    const { hold, press, do: action } = button.dataset;
    if (hold) holdable(button, Number(hold), 0);
    else button.addEventListener("click", () => {
      more(false);
      if (press) pressed |= Number(press);
      else if (action === "chat") openChat();
      else if (action === "build") build();
      else open($("#" + action));
    });
  }
  $("#touch").addEventListener("contextmenu", (event) => event.preventDefault());
}

let lastRead = 0, turning = 0;
function read(to) {
  const key = (...codes) => codes.some((code) => held.has(code)) ? 1 : 0;
  const active = playing && !busy();
  let bits = 0;
  for (const bit of touchHeld.values()) bits |= bit;
  if (stick.run && flightMode === 0) bits |= 1;
  bits |= key("ShiftLeft", "ShiftRight") | key("Space") * 2 | key("KeyE") * 4 | (firing || held.has("KeyR") ? 16 : 0) | (aiming || held.has("KeyZ") ? 32 : 0);
  if (bits & 2) bits |= 8;  // the jump key brakes a rover
  to[0] = active ? key("KeyD") - key("KeyA") + stick.x : 0;
  to[1] = active ? key("KeyW") - key("KeyS") - stick.y : 0;
  // The arrow keys look around, for laptops that switch the trackpad off while keys are held.
  const now = performance.now(), passed = Math.min(0.1, (now - lastRead) / 1000);
  lastRead = now;
  let x = 0, y = 0;
  for (const [code, [right, down]] of Object.entries(looks)) if (held.has(code)) x += right, y += down;
  turning = x || y ? Math.min(1, turning + passed * 4) : 0;  // slowly at first, to aim
  if (active) lookX += x * turning * 2.2 * passed * sensitivity, lookY += y * turning * 2.2 * passed * sensitivity;
  $("#click").hidden = phone || !active || captured();
  to[2] = lookX;
  to[3] = lookY;
  to[4] = active ? bits : 0;
  to[5] = active ? pressed : 0;
  to[6] = zoom;
  to[7] = active ? 1 : 0;
  lookX = lookY = zoom = pressed = 0;
}

// On a phone the list of tasks opens with a tap on its heading.
$("#base").setAttribute("aria-expanded", !phone);
$("#base").addEventListener("click", () => $("#base").setAttribute("aria-expanded", $("#base").getAttribute("aria-expanded") !== "true"));

// ---- the radio ----

radio.setUp({
  link: {
    talk(bytes) { game.HEAPU8.set(bytes, game._moon_speech()); game._moon_talk(); },
    settings: (...message) => game._moon_radio(...message),
    problem: (text) => notice(text, true, 9),
  },
  changed: showRadio,
});
// Who talks right now, and whom the player would reach.
function showRadio() {
  const { settings, speaking } = radio, reached = radio.reached(), some = settings.to !== "all";
  const names = reached.length > 2 ? `${reached.length} friends` : reached.map(({ name }) => name).join(" and ");
  const on = radio.talking() || radio.isPressed();
  $("#radio p").textContent = settings.mic === "off" ? "Microphone off"
    : some && !reached.length ? "None of your friends are here"
    : (on ? "Talking to " : phone || settings.mic === "open" ? "Radio to " : "Hold C to talk to ") + (some ? names : "everyone");
  $("#radio p").classList.toggle("on", on);
  $("#touch .talk").classList.toggle("on", on);
  $("#touch .talk").hidden = settings.mic !== "hold";
  $("#radio ul").replaceChildren(...[...speaking].filter(([id]) => crew.has(id)).map(([id, onlySome]) => {
    const line = element("li", {}, crew.get(id).name + (onlySome ? ", to friends" : ""));
    line.style.setProperty("--suit", suits[crew.get(id).colour]);
    return line;
  }));
  for (const line of $("#crew ul").children) line.classList.toggle("talks", speaking.has(Number(line.dataset.id)));
  if ($("#people").open) showPeople();
}
function showPeople() {
  const { settings } = radio, list = $("#people ul"), here = [...crew.values()].filter(({ id }) => id !== me);
  const away = Object.entries(settings.friends).filter(([account]) => !here.some((person) => String(person.account) === account)).map(([account, name]) => ({ account, name }));
  for (const name of ["mic", "to", "hear", "space"]) $("#people form").elements[name].value = settings[name];
  $("#people form").elements.volume.value = settings.volume;
  $("#radio-trouble").textContent = radio.trouble;
  $("#radio-trouble").hidden = !radio.trouble;
  const key = JSON.stringify([here.map(({ account, name, colour }) => [account, name, colour]), away, settings.muted]);
  if (list.dataset.key === key) return;  // built again only when needed, to keep the focus
  list.dataset.key = key;
  const box = (text, kept, { account, name }) => element("label", {}, element("input", { type: "checkbox", checked: account in kept, ariaLabel: `${text}: ${name}`,
    onchange: ({ target }) => { if (target.checked) kept[account] = name; else delete kept[account]; radio.save(); } }), text);
  list.replaceChildren(...[...here, ...away].map((person) => {
    const line = element("li", {}, element("b", {}, person.name, person.id ? null : element("small", {}, " not here now")), box("Friend", settings.friends, person), person.id ? box("Mute", settings.muted, person) : null);
    line.style.setProperty("--suit", suits[person.colour] ?? "transparent");
    return line;
  }));
  if (!list.children.length) list.append(element("li", {}, "Nobody else is on the Moon right now."));
}
$("#people form").addEventListener("input", ({ target }) => {
  if (!target.name) return;
  radio.settings[target.name] = target.name === "volume" ? Number(target.value) : target.value;
  radio.save();
  if (target.name === "mic") radio.begin();
});
$("#people form").addEventListener("submit", (event) => event.preventDefault());
for (const button of document.querySelectorAll("[data-open]"))
  button.addEventListener("click", () => { $("#menu").close(); open($("#" + button.dataset.open)); });

// ---- settings ----

const setting = (id, use) => {
  const control = $("#" + id), saved = localStorage.getItem("moon-" + id);
  if (saved !== null) control.value = saved;
  control.addEventListener("input", () => { localStorage.setItem("moon-" + id, control.value); use(Number(control.value)); });
  use(Number(control.value));
};
if (phone) { $("#quality").value = "1"; $("#quality option[value='2']").remove(); }
// People who ask for less movement get a still head, unless they choose otherwise.
if (matchMedia("(prefers-reduced-motion: reduce)").matches) $("#motion").value = "0";
function showView() {
  $("#first-person").hidden = $("#view").value !== "1";
  game?._moon_view(Number($("#view").value), Number($("#angle").value), Number($("#motion").value));
}
setting("panels", () => {});
setting("sensitivity", (value) => { sensitivity = value; });
setting("volume", setVolume);

// ---- start ----

// Without this, a picture that no longer moves would be all there is to see.
addEventListener("error", ({ error, message }) => {
  if (!ended && (error instanceof WebAssembly.RuntimeError || /RuntimeError|Aborted/.test(message))) stopWith("The game ran into a problem. Reload the page to go on.");
});

const page = {
  phone, read, show,
  wrist: () => drawWrist({ ...suit, view, chart, signal, tasks: tasks.size, shift, time: new Date() }),
  fail: stopWith,
  loading: (part) => { $("#loading").value = part; },
  voice: radio.receive,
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
  setting("quality", (value) => { $("#quality-hint").hidden = value !== 3; game._moon_quality(value); });
  for (const id of ["view", "angle", "motion"]) setting(id, showView);
} catch (error) {
  console.error(error);
  if (!ended) stopWith("The game could not be loaded. Reload the page to try again, in a current browser.");
}
