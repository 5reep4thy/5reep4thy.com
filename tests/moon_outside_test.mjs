// Plays what goes on outside in the Moon game besides its tasks: the sky and its events, tools,
// building, the far side, races and matches, with players over real WebSockets. Each part has a
// server of its own, so all run at once.
//   node tests/moon_outside_test.mjs   (Node 18 or newer, after building; needs a C++ compiler)
import assert from "node:assert/strict";
import { account, go, heights, join_in, open, serve, sleep, stay, until } from "./moon_client.mjs";

const parts = [];
const part = (name, run, { event, people = ["Ann", "Ben"] } = {}) => parts.push([name, run, event, people]);
const idle = (p) => { const timer = setInterval(() => p.orbit ? p.state(p.y, { flags: 0 }) : stay(p), 300); return () => clearInterval(timer); };
const floats = (...values) => { const b = Buffer.alloc(4 * values.length); values.forEach((v, i) => b.writeFloatLE(v, 4 * i)); return b; };
const use_tool = (p, x = p.x, y = 0, z = p.z) => p.send(15, floats(x, y, z));
const build = (p, kind, x, z, facing = 64) => p.send(16, kind, floats(x, z), facing);
const me = (p, by = p) => by.crew.find(({ id }) => id === p.id);
const event = (p, kind) => p.events.find((e) => e[0] === kind);
const room = 1, light = 2, turret = 3, antenna = 4;
// The nearest place to (x, z) that is flat enough to build on.
function flat(x, z, radius) {
  const spots = [];
  for (let r = 0; r < 60; r += 6) for (let a = 0; a < 6.2; a += 0.7) spots.push([x + r * Math.cos(a), z + r * Math.sin(a)]);
  const around = spots.map(([px, pz]) => [[px, pz], ...Array.from({ length: 8 }, (_, i) => [px + radius * Math.cos(i * 0.7854), pz + radius * Math.sin(i * 0.7854)])]);
  const ys = heights(around.flat());
  const i = spots.findIndex((_, k) => ys.slice(k * 9, k * 9 + 9).every((y) => Math.abs(y - ys[k * 9]) < 0.3));
  assert.ok(i >= 0, "no flat place");
  return spots[i];
}

part("the sun moves; meteors fall near people and leave something to take", async (a, b, _, high) => {
  const first = await until("the sky", () => a.sky);
  assert.ok(first.time >= 0 && first.time < 1);
  await go(a, 110, 20);
  const stop = idle(a);
  // Someone far above, on a jetpack, where a blast on the ground does not reach.
  await go(high, -110, 40);
  const ground = heights([[high.x, high.z]])[0];
  for (let up = 0; up <= 60; up += 3) high.state(ground + up, { flags: 0 }), await sleep(85);
  const hover = setInterval(() => high.state(ground + 60, { flags: 0 }), 300);
  await until("the shower", () => a.sky.event === 1 && a.sky.stage === 2);
  await until("meteors", () => a.strikes.length > 5, 15000);
  for (const s of a.strikes) assert.ok(Math.hypot(s.x, s.z) > 45 && s.ms > 1000, "one fell on the base, or without warning");
  await until("its end", () => a.sky.stage === 0, 20000);
  assert.equal(b.health, 100, "hurt at the base");
  assert.equal(high.health, 100, "hurt 60 m up");
  clearInterval(hover);
  const find = a.finds.find((f) => f.kind === 1), before = a.stock;
  assert.ok(find, "no meteorite");
  a.send(19, find.number);
  await sleep(200);
  if (Math.hypot(a.x - find.x, a.z - find.z) > 6) assert.ok(a.finds.some((f) => f.number === find.number), "taken from afar");
  stop();
  await go(a, find.x, find.z);
  a.send(19, find.number);
  await until("the find", () => event(a, 18) && !b.finds.some((f) => f.number === find.number));
  await until("the stock", () => a.stock >= before + 5);
}, { event: "m", people: ["Ann", "Ben", "Cal"] });
part("a solar flare silences the radio, except near an antenna", async (a, b) => {
  const [x, z] = flat(150, 20, 2);
  await Promise.all([go(a, x - 4, z), go(b, -120, 20)]);
  const stops = [idle(a), idle(b)];
  await until("the flare", () => a.sky.event === 2 && a.sky.stage === 2);
  await sleep(300);
  a.say("too far");
  await sleep(300);
  assert.equal(b.chats.length, 0);
  build(a, antenna, x, z);
  await until("the antenna", () => b.parts.some((p) => p.kind === antenna));
  stops.pop()();
  await go(b, -70, 20);
  stops.push(idle(b));
  await sleep(600);
  a.say("over the antenna");
  await until("a message", () => b.chats.some(([, text]) => text === "over the antenna"));
  await until("its end", () => a.sky.stage === 0, 20000);
  stops.forEach((stop) => stop());
}, { event: "f" });
part("a moonquake opens a crack with geodes around it", async (a) => {
  await go(a, 90, 0);
  await until("the quake", () => a.finds.some((f) => f.kind === 3));
  const crack = a.finds.find((f) => f.kind === 3), geodes = a.finds.filter((f) => f.kind === 2);
  assert.equal(geodes.length, 5);
  await go(a, crack.x, crack.z);
  a.send(19, crack.number);
  await go(a, geodes[0].x, geodes[0].z);
  a.send(19, geodes[0].number);
  await until("a geode", () => a.finds.filter((f) => f.kind === 2).length === 4);
  assert.ok(a.finds.some((f) => f.kind === 3), "the crack was taken");
}, { event: "q" });
part("one tool each, from the rack; each does its work and then rests", async (a, b) => {
  a.send(14, 1);
  use_tool(a);
  await sleep(200);
  assert.deepEqual([me(a).tool, a.scans.length], [0, 0], "a tool from afar");
  await go(a, -8, 12);
  a.send(14, 9);
  a.send(14, 1);
  await until("the scanner", () => me(a, b).tool === 1);
  use_tool(a); use_tool(a);
  await until("the scan", () => b.scans.length);
  await sleep(200);
  assert.equal(b.scans.length, 1, "no rest in between");
  a.send(14, 2);
  await until("the hook", () => me(a, b).tool === 2);
  use_tool(a, a.x + 200, 5, a.z);
  use_tool(a, a.x + 30, 5, a.z);
  const hook = await until("the rope", () => b.toolsUsed.find((t) => t.tool === 2));
  assert.ok(Math.abs(hook.x - a.x - 30) < 0.1, "it reached too far");
  a.send(14, 3);
  await until("the kit", () => me(a, b).tool === 3);
  use_tool(a);
  await until("the kit's work", () => b.toolsUsed.some((t) => t.tool === 3));
});
part("building: from the stock, where there is room, and only the owner takes it down", async (a, b, server) => {
  assert.equal(a.stock, 60);
  build(a, room, a.x + 3, a.z);
  await until("a reason", () => a.notes.some((n) => n.includes("around the base")));
  const [x, z] = flat(100, -60, 6);
  await Promise.all([go(a, x + 5, z), go(b, x, z + 6)]);
  await sleep(450);
  build(a, room, x + 60, z);
  await sleep(450);
  assert.equal(a.parts.length, 0, "built from afar");
  build(a, room, x, z);
  await until("the room", () => b.parts.length === 1);
  assert.ok(event(b, 22) && a.stock === 0);
  const [it] = b.parts;
  assert.ok(Math.hypot(it.x - x, it.z - z) < 0.1 && it.facing === 64 && it.owner === me(a).account);
  await sleep(450);
  build(a, light, x + 9, z);
  await until("a reason", () => a.notes.some((n) => n.includes("stock is too low")));
  await go(a, x, z);
  a.send(14, 3);
  await until("a tool in the room", () => me(a, b).tool === 3);
  b.send(17, it.number);
  await until("a reason", () => b.notes.some((n) => n.includes("Only whoever built it")));
  // It is still there after the server starts again.
  await server.stop();
  await server.start();
  const c = await open(await (async () => { const who = await account(server.SITE, "Cat"); await who.call("moon", { name: "Cat Crew", colour: 3 }); return who; })());
  await until("the room again", () => c.parts.length === 1);
  const again = await open(a.who);
  await until("the world", () => again.placed && again.snapshots);
  await go(again, x + 4, z);
  again.send(17, c.parts[0].number);
  await until("half of it back", () => c.parts.length === 0 && c.stock === 30);
  await sleep(450);
  build(again, antenna, x, z);
  await until("the antenna", () => c.parts.some((p) => p.kind === antenna) && c.stock === 0);
});
part("a race: countdown, every gate in order, and the best time is kept", async (a, b) => {
  const gates = [[60, 105], [215, 150], [330, 60], [350, -110], [215, -215], [30, -250], [-150, -205], [-235, -40], [-180, 120], [-50, 150], [60, 105]];
  const seats = new Map();
  await Promise.all([[a, 2], [b, 3]].map(async ([p, rover]) => {
    const at = p.rovers.get(rover);
    await go(p, at.x + 1, at.z);
    p.send(4, rover);
    await until("a seat", () => p.rovers.get(rover).seats[0] === p.id);
    seats.set(p, rover);
  }));
  a.send(18);
  await sleep(200);
  assert.ok(!a.race?.stage, "a race called from elsewhere");
  await Promise.all([go(a, 50, 95, { rover: 2 }), go(b, 66, 96, { rover: 3 })]);
  b.send(18);
  await until("the countdown", () => a.race?.stage === 1);
  await until("the start", () => a.race.stage === 2, 15000);
  assert.equal(a.race.racers.length, 2);
  const keep = setInterval(() => b.state(heights([[b.x, b.z]])[0], { rover: { x: b.x, y: 1, z: b.z } }), 500);
  await go(a, ...gates[3], { rover: 2 });  // this one counts only after those before it
  assert.ok(a.race.racers.find((r) => r.id === a.id).gates <= 1);
  for (const gate of gates) await go(a, ...gate, { rover: 2 });
  await until("the finish", () => event(b, 20)?.[1] === a.id);
  clearInterval(keep);
  const { ms } = await until("the time", () => b.race.racers.find((r) => r.id === a.id && r.ms));
  assert.ok(ms > 30000 && ms < 200000);
  const { races } = await b.who.call("moon/board");
  assert.deepEqual(races.map((r) => [r.name, r.ms, r.you]), [["Ann Crew", ms, false]]);
  await until("the points", () => me(a).score === 15);
});

// Rockets go straight there, as only the game itself knows what is in the way.
async function board(...people) {
  for (const p of people) {
    await go(p, -35, 41);
    p.send(4, 101);
    await until("a seat", () => p.rovers.get(101).seats.includes(p.id));
  }
}
async function fly(p, ...stops) {
  const at = { ...p.rovers.get(101) };
  for (const [x, y, z, speed = 90] of stops) {
    const start = { ...at }, steps = Math.ceil(Math.max(1, Math.hypot(x - at.x, y - at.y, z - at.z) / 14));
    for (let i = 1; i <= steps; i++) {
      for (const [k, to] of [["x", x], ["y", y], ["z", z]]) at[k] = start[k] + (to - start[k]) * i / steps;
      p.state(at.y, { rover: { x: at.x, y: at.y, z: at.z, speed } });
      await sleep(95);
    }
  }
}
async function drift(p, x, y, z, yaw = 0) {
  const from = [p.x, p.y, p.z], steps = Math.ceil(Math.hypot(x - p.x, y - p.y, z - p.z) / 1.8) || 1;
  for (let i = 1; i <= steps; i++) {
    [p.x, p.y, p.z] = [x, y, z].map((to, k) => from[k] + (to - from[k]) * i / steps);
    const s = Buffer.alloc(19);
    s.writeFloatLE(p.x, 0); s.writeFloatLE(p.y, 4); s.writeFloatLE(p.z, 8); s.writeUInt16LE(yaw, 12);
    p.send(2, s);
    await sleep(80);
  }
}
part("a match in the ball court: two teams, a countdown and goals", async (a, b) => {
  await board(a, b);
  await fly(a, [-38, 1500, 44], [-58, 1500, -487.8], [-57.5, 1500, -487.8, 1]);
  await until("docking", () => b.rovers.get(101).cargo === 1);
  a.send(5); b.send(5);
  await until("the station", () => a.orbit && b.orbit);
  a.send(13, 20);
  await sleep(200);
  assert.ok(!a.match?.stage, "called from elsewhere");
  await Promise.all([drift(a, -46, 1475, -542), drift(b, -36.4, 1481.3, -542)]);
  b.send(13, 20);
  const { teams } = await until("the match", () => a.match?.stage === 1 && a.match);
  assert.deepEqual(teams, [1 << a.id - 1, 1 << b.id - 1]);
  await until("the start", () => a.match.stage === 2, 8000);
  const stop = idle(b);
  // Ann is in the west, and throws into the east hoop: a yaw of three quarters is +x.
  for (let tries = 0, goals = 0; tries < 14 && !event(a, 21); tries++) {
    await until("a ball at rest", () => event(a, 21) || Math.hypot(...a.ball.slice(3)) < 1.2, 30000);
    await drift(a, a.ball[0] - 1.8, a.ball[1] - 1, a.ball[2], 49152);
    a.use(200);
    if (await until("a goal", () => event(a, 21) || a.match.goals[0] > goals, 3500).catch(() => false)) goals = a.match.goals[0];
  }
  assert.equal(event(b, 21)?.[2], 1, "the west did not win");
  await until("the points", () => me(a).score === 10 && me(b).score === 0);
  // Nobody wins one that everyone leaves.
  b.send(13, 20);
  await until("another match", () => a.match.stage === 2, 8000);
  stop();
  await Promise.all([a, b].map((p) => { p.send(9); return until("home", () => !p.orbit); }));
  await until("its end", () => a.match.stage === 0, 20000);
  assert.equal(a.events.filter((e) => e[0] === 21).length, 1);
});
part("the far side is out of touch until the reactor runs and all three dishes point home", async (a, b, server, c) => {
  const middle = [3600, -3600], use = async (p, i) => { await sleep(230); p.send(20, i); await sleep(150); };
  await board(a, b);
  await fly(a, [-38, 700, 44]);
  // After a stall of the network, what was flown meanwhile comes all at once.
  await sleep(700);
  for (let i = 1; i <= 7; i++) a.state(700, { rover: { x: -38 + 11 * i, y: 700, z: 44 } });
  await until("the rocket to catch up", () => (a.state(700, { rover: { x: 39, y: 700, z: 44 } }), Math.abs(b.rovers.get(101).x - 39) < 1));
  await fly(a, [3600, 700, -3558], [3600, 5.4, -3558]);
  a.send(5); b.send(5);
  await until("the ground", () => a.rovers.get(101).seats.every((id) => !id));
  const at = (i) => [[9, -3], [150, 60], [-130, 110], [-20, -170]][i].map((v, k) => v + middle[k]);
  for (const p of [a, b]) [p.x, p.z] = [3600, -3550], stay(p);
  a.say("hello home");
  await sleep(300);
  assert.equal(c.chats.length, 0, "heard without a link");
  await go(a, ...at(1));
  await use(a, 1);
  await until("a reason", () => a.notes.some((n) => n.includes("no power")));
  await go(b, ...at(0));
  await use(b, 0);
  await until("the power", () => a.far[0] === 1);
  await use(a, 1);
  await Promise.all([go(a, ...at(3)), go(b, ...at(2))]);
  await use(b, 2); await use(a, 3);
  await until("a reason", () => a.notes.some((n) => n.includes("jammed")));
  assert.deepEqual(a.far.slice(0, 4), [1, 1, 1, 0]);
  await go(b, at(3)[0] + 4, at(3)[1]);
  await use(a, 3);
  await until("the link", () => event(c, 19));
  await until("the points", () => me(a).score === 15 && me(b).score === 15);
  await sleep(500);
  a.say("hello home");
  await until("a message", () => c.chats.some(([, text]) => text === "hello home"));
  await go(a, middle[0] - 14, middle[1] + 6);
  await use(a, 4);
  await until("home", () => Math.hypot(a.x, a.z) < 30);
}, { people: ["Ann", "Ben", "Cat"] });

let failed = 0;
const only = process.argv[2];
// Signing up is slow on purpose, so the parts start one after another.
await Promise.all(parts.filter(([name]) => !only || name.includes(only)).map(async ([name, run, sky, people], i) => {
  let server;
  try {
    await sleep(i * 250);
    server = await serve(18150 + i, undefined, sky);
    const crew = [];
    for (const [k, person] of people.entries()) crew.push(await join_in(server, person, k + 1));
    await until("everyone", () => crew.every((p) => p.crew.length === crew.length));
    await run(crew[0], crew[1], server, ...crew.slice(2));
    assert.doesNotMatch(server.log, /error/);
    console.log("ok    " + name);
  } catch (error) {
    failed++;
    console.log("FAIL  " + name + "\n" + error.stack);
  } finally {
    await server?.end();
  }
}));
process.exit(failed ? 1 : 0);
