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
  await until("what was built", () => a.built.some((t) => t.kind === 3));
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
  a.code = b.code = null;  // the way to the pylon may have led past the terminal
  await until("the code again", () => a.code);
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
  await until("what was built", () => a.built.some((t) => t.kind === 8));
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
part("inside the station: things change for everyone, only up close; the ball scores", "aj", async (a, b) => {
  const inside = (p, x, y, z) => drift(p, x - 40, y + 1499, z - 500);  // so that the middle of the body is there
  assert.ok(a.things.length === 21 && a.things.every((s) => s === 0));
  await until("the ball", () => a.ball);
  a.use(0);
  await to_station(a, b);
  a.use(0);  // the lights are on the command deck
  a.use(99); a.use(255);
  await sleep(200);
  assert.deepEqual([a.used.length, a.things[0]], [0, 0]);
  await Promise.all([inside(a, -3.5, -1.5, -76.5), inside(b, 0, -24, -40)]);
  for (const state of [1, 2, 0]) {
    a.use(0);
    await until("the lights", () => b.things[0] === state);
    await sleep(230);
  }
  await inside(a, 3.5, -1.5, -76.5);
  a.use(1); a.use(1);
  await until("the alarm", () => b.things[1] === 1);
  await sleep(200);
  assert.equal(b.used.filter(([, thing]) => thing === 1).length, 1, "twice at once counts once");
  // Straight at the hoop on the right: a yaw of three quarters is +x.
  const aim = (p) => { const s = Buffer.alloc(19); s.writeFloatLE(p.x, 0); s.writeFloatLE(p.y, 4); s.writeFloatLE(p.z, 8); s.writeUInt16LE(49152, 12); p.send(2, s); };
  b.x = -42; await sleep(100); aim(b); await sleep(100);
  assert.equal(a.used.filter(([, thing]) => thing === 200).length, 0);
  // Back to the middle of the court, wherever the ball went when someone came close to it.
  await until("the ball at rest", () => Math.hypot(...b.ball.slice(3)) < 0.5, 40000);
  let goal = false;
  for (let tries = 0; tries < 8 && !goal; tries++) {
    const [x, y, z] = b.ball;
    await drift(b, x - 1.8, y - 1, z);
    aim(b); b.use(200);
    await until("the throw", () => b.used.some(([id, thing, state]) => id === b.id && thing === 200 && !state));
    goal = await until("a goal", () => b.used.find(([, thing, state]) => thing === 200 && state), 3500).catch(() => null);
    if (!goal) await until("slower", () => Math.hypot(...b.ball.slice(3)) < 1.2, 30000);
  }
  if (goal) {
    assert.deepEqual([goal[0], goal[2]], [b.id, 2]);
    await until("the middle", () => Math.hypot(b.ball[0] + 40, b.ball[1] - 1476, b.ball[2] + 542) < 1.5);
  } else assert.fail("no goal");
  await until("the alarm to stop by itself", () => a.things[1] === 0, 14000);
});
part("mites swarm the station", "ak", async (a, b) => {
  await to_station(a, b);
  await drift(b, -40, 1499, -542);  // in the garden, where nothing gets at them
  const stops = [guard(a), idle(a), idle(b)];
  await until("the task", done(a, 11), 60000);
  assert.equal(b.events.filter((e) => e[0] === 15).length, 0, "bitten through a wall");
  assert.ok(a.events.some((e) => e[0] === 6 && e[2] === 3));
  stops.forEach((stop) => stop());
});


// The missions for two places at once. Here p stands at A and q at B.
const both = (p) => () => p.tasks.find((t) => t.kind > 11)?.workers === 2;
part("each relay shows the other site's order, and the sites take turns", "l", async (a, b) => {
  const task = find(a, 12), stops = [guard(a), guard(b)], now = () => a.tasks.find((t) => t.id === task.id);
  await go(a, task.x, task.z);
  stops.push(idle(a));
  await until("a code", () => a.code);
  await go(a, task.items[2].x, task.items[2].z);
  await work(a, task, 2, () => a.events.some((e) => e[0] === 10), 1200).then(() => assert.fail("it counted alone"), () => {});
  assert.equal(now().items.filter((i) => i.done).length, 0, "nobody is at the other site");
  await go(b, task.items[1].x, task.items[1].z);
  stops.push(idle(b));
  await until("both", both(a));
  await until("the other code", () => b.code);
  const press = async (p, which, first) => {
    const i = first + which - 1;
    await go(p, task.items[i].x, task.items[i].z);
    await work(p, task, i, () => done(a, 12)() || now()?.items[i].done, 4000);
  };
  // B out of turn.
  const early = 5 + a.code.list[0] - 1;
  await go(b, task.items[early].x, task.items[early].z);
  await work(b, task, early, () => a.events.some((e) => e[0] === 10), 4000);
  a.code = b.code = null;
  await until("new codes", () => a.code && b.code);
  for (let i = 0; i < 3; i++) {
    await press(a, b.code.list[i], 2);
    await press(b, a.code.list[i], 5);
  }
  await until("the task", done(a, 12));
  assert.ok(a.earned.some(([id, name]) => id === a.id && name === "Long distance call"));
  assert.ok(b.earned.some(([id, name]) => id === b.id && name === "First shift"));
  stops.forEach((stop) => stop());
});
part("two keys count only when turned together", "m", async (a, b) => {
  const task = find(a, 13), stops = [guard(a), guard(b)], count = (kind) => a.events.filter((e) => e[0] === kind).length;
  await Promise.all([go(a, task.x, task.z), go(b, task.items[1].x, task.items[1].z)]);
  stops.push(idle(a), idle(b));
  await until("both", both(a));
  const together = async () => {
    const before = count(17);
    await Promise.all([work(a, task, 0, () => count(17) > before, 5000), work(b, task, 1, () => count(17) > before, 5000)]);
    await sleep(3300);
  };
  await together();
  assert.ok(Math.abs(find(a, 13).progress - 85) < 3);
  await work(a, task, 0, () => count(16), 4000);  // alone
  await until("the start again", () => find(a, 13).progress === 0);
  await sleep(3300);
  await together(); await together(); await together();
  await until("the task", done(a, 13));
  stops.forEach((stop) => stop());
});
part("the crane is moved from one site and seen from the other", "n", async (a, b) => {
  const task = find(a, 14), stops = [guard(a), guard(b)], now = () => a.tasks.find((t) => t.id === task.id);
  await Promise.all([go(a, task.x, task.z), go(b, task.items[4].x, task.items[4].z)]);
  stops.push(idle(b));
  await until("both", both(a));
  for (let load = 0; load < 3; load++) {
    const placed = () => a.events.filter((e) => e[0] === 17).length > load;
    while (!placed()) {
      const { items } = now(), dx = items[5].x - items[4].x, dz = items[5].z - items[4].z;
      if (Math.hypot(dx, dz) < 1.2) { stay(a); await sleep(100); continue; }
      const lever = Math.abs(dx) > Math.abs(dz) ? (dx > 0 ? 1 : 3) : dz > 0 ? 2 : 0, axis = lever % 2 ? "x" : "z", from = Math.abs(lever % 2 ? dx : dz);
      await work(a, task, lever, () => done(a, 14)() || Math.abs(now().items[5][axis] - now().items[4][axis]) < 0.7, from * 500 + 3000);
      await sleep(250);
    }
  }
  await until("the task", done(a, 14));
  stops.forEach((stop) => stop());
});
part("only the survey post knows where the probes are", "o", async (a, b) => {
  const task = find(a, 15), stops = [guard(a), guard(b)], probe = task.items[1];
  await go(b, probe.x, probe.z);
  await work(b, task, 1, () => find(b, 15).items[1].done, 3500).then(() => assert.fail("nobody was at the post"), () => {});
  await go(b, probe.x, probe.z + 20);
  stops.push(idle(b));
  await go(a, task.x, task.z);
  stops.push(idle(a));
  const { list } = await until("bearings", () => a.bearings?.list.length && a.bearings);
  assert.deepEqual([list[0].id, list[0].way], [b.id, 0], "the probe is to the north");
  assert.ok(Math.abs(list[0].far - 20) < 3);
  assert.equal(b.bearings, null);
  stops.splice(2, 1)[0]();
  for (const i of [1, 2, 3]) {
    await go(b, task.items[i].x, task.items[i].z);
    await work(b, task, i, () => done(b, 15)() || find(b, 15)?.items[i].done, 6000);
  }
  await until("the task", done(a, 15));
  assert.ok(a.crew.find((c) => c.id === a.id).score >= 20 && b.crew.find((c) => c.id === b.id).score >= 20, "both have a share");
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
    const a = await join_in(server, "Ann");
    assert.ok(a.tasks.every((t) => t.kind < 12), "a mission for two is open for one");
    const b = await join_in(server, "Ben", 2);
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
