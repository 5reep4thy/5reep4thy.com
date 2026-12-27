// Plays every kind of task in the Moon game, fights its aliens and flies to its station, with
// players over real WebSockets. Each part has a server of its own, so all run at once.
//   node tests/moon_tasks_test.mjs   (Node 18 or newer, after building; needs a C++ compiler)
import assert from "node:assert/strict";
import { go, guard, heights, join_in, serve, sleep, stay, until, work } from "./moon_client.mjs";

const parts = [];
const part = (name, kinds, run) => parts.push([name, kinds, run]);
const ground = (p) => p.tasks.find((t) => t.kind < 9);  // not the one at the station
const done = (p, kind) => () => p.events.some((e) => e[0] === 1 && e[2] === kind);
const find = (p, kind) => p.tasks.find((t) => t.kind === kind);
// Standing still still has to be said, now and then.
const idle = (p) => { const timer = setInterval(() => p.orbit ? p.state(p.y, { flags: 0 }) : stay(p), 300); return () => clearInterval(timer); };

part("samples are collected one by one", "a", async (a, b) => {
  const stops = [guard(a), guard(b)], task = ground(a);
  const collect = async (p, items) => {
    for (const i of items) {
      await go(p, task.items[i].x, task.items[i].z);
      await work(p, task, i, () => done(p, 1)() || p.tasks.find((t) => t.id === task.id)?.items[i].done, 6000);
    }
  };
  const all = [...task.items.keys()];
  await Promise.all([collect(a, all.filter((i) => i % 2)), collect(b, all.filter((i) => i % 2 === 0))]);
  await until("the task", done(a, 1));
  stops.forEach((stop) => stop());
});
part("the array needs everyone in a circle", "c", async (a, b) => {
  const stops = [guard(a), guard(b)], task = ground(a);
  await Promise.all([go(a, task.items[0].x, task.items[0].z), go(b, task.items[1].x, task.items[1].z)]);
  stops.push(idle(a), idle(b));
  await until("a circle for each", () => ground(a)?.needed === 2);
  await until("the task", done(a, 3), 12000);
  assert.ok(a.built.some((t) => t.kind === 3));
  stops.forEach((stop) => stop());
});
part("a pod comes home on a rover", "d", async (a, b) => {
  const stops = [guard(b)], task = ground(a);
  await go(a, -5, 43);
  a.send(4, 2);
  await until("the driver", () => a.rovers.get(2).seats[0] === a.id);
  await Promise.all([go(a, task.x + 5, task.z, { rover: 2 }), go(b, task.x - 1, task.z)]);
  await work(b, task, 0, () => a.rovers.get(2).cargo === task.id, 8000);
  await go(a, 20, 20, { rover: 2 });
  await until("the task", done(a, 4));
  stops.forEach((stop) => stop());
});
part("the drill draws aliens, which a guard shoots", "e", async (a, b) => {
  const task = ground(a), stops = [guard(b)];
  await Promise.all([go(a, task.x + 1, task.z), go(b, task.x + 4, task.z)]);
  stops.push(idle(b));
  await work(a, task, 0, done(a, 5), 60000);
  assert.ok(b.events.some((e) => e[0] === 6 && e[1] === b.id), "none were shot");
  assert.ok(a.shots.some((s) => s.id === b.id && s.hit));
  assert.ok(b.crew.find((c) => c.id === b.id).score >= 13);
  stops.forEach((stop) => stop());
});
part("only whoever is at the terminal sees the code, and a wrong pylon changes it", "f", async (a, b) => {
  const stops = [guard(a), guard(b)], task = ground(a);
  await Promise.all([go(a, task.x, task.z), go(b, task.items[1].x, task.items[1].z)]);
  stops.push(idle(a));
  await until("the code", () => a.code);
  assert.equal(b.code, null);
  const press = async (i) => {
    await go(b, task.items[i].x, task.items[i].z);
    const wrong = b.events.filter((e) => e[0] === 10).length;
    await work(b, task, i, () => done(b, 6)() || b.events.filter((e) => e[0] === 10).length > wrong || b.tasks.find((t) => t.id === task.id)?.items[i].done, 5000);
    await sleep(150);
  };
  await press(a.code.list[1]);
  assert.ok(b.events.some((e) => e[0] === 10));
  a.code = null;
  const { list } = await until("the new code", () => a.code);
  for (const i of list) await press(i);
  await until("the task", done(a, 6));
  stops.forEach((stop) => stop());
});
part("a nest is hurt only while its generator runs; aliens kill, and friends revive", "g", async (a, b) => {
  const task = ground(a), nest = () => [...b.aliens].find(([, x]) => x.kind === 4), spot = task.items[0];
  const stops = [guard(b)];
  await Promise.all([go(a, spot.x, spot.z), go(b, task.x + 9, task.z)]);
  stops.push(idle(b));
  const fire = setInterval(() => { const n = nest(); if (n && ![...b.aliens.values()].some((x) => x.kind !== 4 && Math.hypot(x.x - b.x, x.z - b.z) < 50)) b.shoot(n[0], n[1]); }, 210);
  await sleep(1500);
  assert.equal(nest()[1].health, 255, "it has a shield");
  await work(a, task, 0, () => nest()?.[1].health < 200, 40000);
  clearInterval(fire);
  stops.forEach((stop) => stop());
  // Nobody shoots now.
  const still = [idle(a), idle(b)];
  const down = await until("someone going down", () => [a, b].find((p) => p.people.get(p.id).down), 60000), other = down === a ? b : a;
  assert.ok(other.events.some((e) => e[0] === 7 && e[1] === down.id));
  down.send(8);
  await until("the SOS", () => other.sos.includes(down.id));
  still.forEach((stop) => stop());
  const guards = [guard(other)];
  const near = { x: other.x, z: other.z };
  await go(other, down.x + 1, down.z);
  assert.ok(Math.hypot(near.x - other.x, near.z - other.z) >= 0);
  await until("quiet", () => (stay(other), stay(down), ![...other.aliens.values()].some((x) => x.kind !== 4 && Math.hypot(x.x - other.x, x.z - other.z) < 40)), 20000);
  await work(other, { id: 255 }, down.id, () => !other.people.get(down.id).down, 8000);
  assert.ok(down.events.some((e) => e[0] === 8 && e[1] === down.id && e[2] === other.id));
  guards.forEach((stop) => stop());
});
part("power cells are carried, and whoever carries cannot shoot", "h", async (a, b) => {
  const task = ground(a), stops = [guard(b)];
  const items = [...task.items.keys()];
  const fetch = async (p, i) => {
    const now = () => p.tasks.find((t) => t.id === task.id);
    await go(p, task.items[i].x, task.items[i].z);
    await work(p, task, i, () => now()?.items[i].holder === p.id, 5000);
    if (p === a && i === 0) {
      const shots = b.shots.filter((s) => s.id === a.id).length;
      a.shoot(0, { x: a.x + 10, y: 0, z: a.z });
      await sleep(200);
      assert.equal(b.shots.filter((s) => s.id === a.id).length, shots);
    }
    await go(p, task.x, task.z);
    await until("the cell", () => done(p, 8)() || now()?.items[i].done);
  };
  for (const i of items) await fetch(i % 2 ? b : a, i);
  await until("the task", done(a, 8));
  assert.ok(a.built.some((t) => t.kind === 8));
  stops.forEach((stop) => stop());
});

const port = { x: -58, y: 1500, z: -493 }, ahead = [0, 0, 0, 1];
async function to_station(a, b) {
  for (const p of [a, b]) {
    await go(p, -35, 41);
    p.send(4, 101);
    await until("a seat", () => p.rovers.get(101).seats.includes(p.id));
  }
  const from = a.rovers.get(101), at = { x: from.x, y: from.y, z: from.z };
  const fly = async (x, y, z, rover = {}) => {
    const start = { ...at }, steps = Math.ceil(Math.max(1, Math.hypot(x - at.x, y - at.y, z - at.z) / 14));
    for (let i = 1; i <= steps; i++) {
      for (const [k, to] of [["x", x], ["y", y], ["z", z]]) at[k] = start[k] + (to - start[k]) * i / steps;
      a.state(at.y, { rover: { ...at, turn: ahead, ...rover } });
      await sleep(95);
    }
  };
  a.state(at.y, { rover: { ...at, y: at.y + 900 } });
  await sleep(150);
  assert.ok(b.rovers.get(101).y < at.y + 1, "it jumped");
  await fly(-38, 1500, 44);
  a.send(5);  // nobody gets out up here
  await fly(port.x, port.y, port.z + 5.2, { speed: 9 });
  await fly(port.x, port.y, port.z + 5.2, { speed: 1, turn: [0, 0.38, 0, 0.92] });
  await sleep(150);
  assert.equal(b.rovers.get(101).cargo, 0, "docked too fast or askew");
  assert.ok(b.rovers.get(101).seats.includes(a.id));
  await fly(port.x + 0.5, port.y, port.z + 5.2, { speed: 1 });
  await until("docking", () => b.rovers.get(101).cargo === 1);
  a.send(5); b.send(5);
  await until("the station", () => a.orbit && b.orbit);
}
// Straight through walls, which only the game itself knows.
async function drift(p, x, y, z) {
  const from = [p.x, p.y, p.z], steps = Math.ceil(Math.hypot(x - p.x, y - p.y, z - p.z) / 1.8) || 1;
  for (let i = 1; i <= steps; i++) {
    [p.x, p.y, p.z] = [x, y, z].map((to, k) => from[k] + (to - from[k]) * i / steps);
    p.state(p.y, { flags: 0 });
    await sleep(80);
  }
}
part("a rocket docks when slow and straight; cargo is brought into the hub", "ai", async (a, b) => {
  await to_station(a, b);
  const task = find(a, 9), now = () => a.tasks.find((t) => t.id === task.id);
  const fetch = async (p, items) => {
    for (const i of items) {
      await drift(p, task.items[i].x, task.items[i].y, task.items[i].z);
      await work(p, task, i, () => now()?.items[i].holder === p.id, 5000);
      await drift(p, -40, 1500, -500);
      await until("the crate", () => done(p, 9)() || now()?.items[i].done);
    }
  };
  const all = [...task.items.keys()];
  await Promise.all([fetch(a, all.filter((i) => i % 2)), fetch(b, all.filter((i) => i % 2 === 0))]);
  await until("the task", done(a, 9));
  b.send(9);
  await until("the capsule", () => !b.orbit && Math.hypot(b.x, b.z) < 20);
  await drift(a, port.x, port.y, port.z + 5);
  a.send(4, 101);
  await until("a seat", () => a.rovers.get(101).seats[0] === a.id);
  a.send(10);
  await until("undocking", () => a.rovers.get(101).cargo === 0);
});
part("the breakers have to be on together", "aj", async (a, b) => {
  await to_station(a, b);
  const task = find(a, 10), at = (p, i) => drift(p, task.items[i].x, task.items[i].y, task.items[i].z), on = (i) => () => done(a, 10)() || find(a, 10)?.items[i].done;
  await Promise.all([at(a, 0), at(b, 1)]);
  await Promise.all([work(a, task, 0, on(0)), work(b, task, 1, on(1))]);
  assert.ok(!done(a, 10)(), "two of three are not enough");
  const stop = [setInterval(() => { b.working = [task.id, 1]; b.state(b.y, { flags: 0 }); }, 300)];
  await at(a, 2);
  await work(a, task, 2, on(2));
  stop.forEach(clearInterval);
  await until("too late for the first, or done", () => done(a, 10)() || !find(a, 10).items[0].done, 16000);
  assert.ok(done(a, 10)() || find(a, 10).items[1].done);
});
part("mites swarm the station", "ak", async (a, b) => {
  await to_station(a, b);
  const stops = [guard(a), guard(b), idle(a), idle(b)];
  await until("the task", done(a, 11), 60000);
  assert.ok(a.events.some((e) => e[0] === 6 && e[2] === 3));
  stops.forEach((stop) => stop());
});

let failed = 0;
const only = process.argv[2];
// Signing up is slow on purpose, so the parts start one after another.
await Promise.all(parts.filter(([name]) => !only || name.includes(only)).map(async ([name, kinds, run], i) => {
  let server;
  try {
    await sleep(i * 250);
    server = await serve(18110 + i, kinds);
    const a = await join_in(server, "Ann"), b = await join_in(server, "Ben", 2);
    // Tasks are made for as many as there were when they opened.
    await until("two people", () => b.crew.length === 2);
    await run(a, b);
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
