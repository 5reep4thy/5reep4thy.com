// Tests the server's side of the Moon game: who gets in, and what players may do. What there is
// to do in the game is tested in moon_tasks_test.mjs.
//   node tests/moon_test.mjs   (Node 18 or newer, after building; needs a C++ compiler)
import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import { account, go, guard, heights, open, serve, sleep, stay, until, work } from "./moon_client.mjs";

const tests = [];
const test = (name, run) => tests.push([name, run]);
let server, ann, ben, cat, a, b;

test("the profile needs an account, a fair callsign and the site's own header", async () => {
  ann = await account(server.SITE, "ann"), ben = await account(server.SITE, "ben"), cat = await account(server.SITE, "cat");  // one by one, as the server hashes few passwords at once
  const visitor = await (await fetch(server.SITE + "/api/moon")).json();
  assert.deepEqual([visitor.signedIn, visitor.online, visitor.level, visitor.player], [false, 0, 1, undefined]);
  assert.ok((await ann.call("moon")).player.name.length > 3);
  assert.doesNotMatch(JSON.stringify(await ann.call("moon")), /@/);
  assert.equal((await fetch(server.SITE + "/api/moon", { method: "POST", headers: { "X-Site": "1" }, body: "{}" })).status, 401);
  assert.equal((await ann.call("moon", { name: "Ann One", colour: 1 }, {})).status, 403);
  for (const name of ["", "ab", "x".repeat(19), "a@b.com", "<b>hi</b>", " lead", "two  spaces", "Аnn One"])
    assert.equal((await ann.call("moon", { name, colour: 1 })).status, 400, name);
  for (const colour of [-1, 8, 1.5, "1", null]) assert.equal((await ann.call("moon", { name: "Ann One", colour })).status, 400);
  assert.equal(await open(ann), 409);
  assert.equal((await ann.call("moon", { name: "Ann One", colour: 1 })).player.name, "Ann One");
  assert.equal((await ben.call("moon", { name: "ann one", colour: 2 })).status, 409);
  assert.equal((await ben.call("moon", { name: "Ben Two", colour: 2 })).status, 200);
  assert.equal((await cat.call("moon", { name: "Cat Three", colour: 3 })).status, 200);
});
test("the game cannot be joined signed out or from another site", async () => {
  assert.equal(await open({ SITE: server.SITE, cookie: "" }), 401);
  for (const origin of ["https://evil.example", "null", ""]) assert.equal(await open(ann, { origin }), 403, origin);
  const old = await open(cat, { version: 200 });
  await until("goodbye", () => old.goodbye && old.closed);
  assert.match(old.goodbye, /Reload/);
});
test("players see each other, and never an email", async () => {
  [a, b] = await Promise.all([open(ann), open(ben)]);
  await until("both in the crew", () => a.crew.length === 2 && b.crew.length === 2);
  assert.deepEqual(a.crew.map((c) => c.name).sort(), ["Ann One", "Ben Two"]);
  assert.equal((await ann.call("moon")).online, 2);
  assert.equal(a.tasks.length, 4);  // one of them at the station
  assert.equal(new Set(a.tasks.map((t) => t.kind)).size, 4);
  assert.equal(a.tasks.filter((t) => t.kind > 8).length, 1);
  assert.ok(a.shift.left > 800 && a.shift.left === b.shift.left && a.shift.goal >= 4, "one clock for everyone");
  await go(a, a.x + 5, a.z);
  await until("the move", () => Math.abs((b.people.get(a.id)?.x ?? 1e9) - a.x) < 0.1);
});
test("chat is passed on, cleaned and limited", async () => {
  a.say("  hello \u0007\u202Ecrew é 🌍 "); a.say("   "); a.send(3, 3, Buffer.from([0xff, 0xfe, 0x41])); a.say("x".repeat(201));
  await until("the message", () => b.chats.length);
  await sleep(150);
  assert.deepEqual(b.chats, [[a.id, "hello crew é 🌍"]]);
  for (let i = 0; i < 20; i++) b.say("spam " + i);
  await sleep(300);
  assert.ok(a.chats.length >= 4 && a.chats.length <= 8, `${a.chats.length} got through`);
});
test("the radio reaches those it is meant for, and only them", async () => {
  await cat.call("moon", { name: "Cat Three", colour: 3 });
  const c = await open(cat);
  await until("three", () => a.crew.length === 3 && c.crew.length === 3 && b.crew.length === 3);
  const heard = async (from, speech) => {
    for (const p of [a, b, c]) p.voices.length = 0;
    from.talk(speech);
    await sleep(120);
    return [a, b, c].map((p) => p.voices.length).join("");
  };
  assert.equal(await heard(a), "000", "nobody is reached before the page says who");
  a.radio(null);
  const speech = randomBytes(244);
  assert.equal(await heard(a, speech), "011");
  assert.deepEqual([b.voices[0].id, b.voices[0].some, Buffer.compare(b.voices[0].speech, speech)], [a.id, 0, 0]);
  a.radio([c.id]);
  assert.equal(await heard(a), "001");
  assert.equal(c.voices[0].some, 1);
  a.radio(null); b.radio(null, null, [a.id]);
  assert.equal(await heard(a), "001", "b has muted a");
  b.radio(null, [c.id]);
  assert.equal(await heard(a), "001", "b hears only c");
  c.radio(null);
  assert.equal(await heard(c), "110");
  b.radio(null);
  for (const size of [0, 243, 245, 900]) assert.equal(await heard(a, Buffer.alloc(size)), "000", String(size));
  b.voices.length = 0;
  for (let i = 0; i < 60; i++) a.talk();
  await sleep(200);
  assert.ok(b.voices.length >= 25 && b.voices.length <= 36, `${b.voices.length} pieces at once`);
  // Someone who takes the place of a friend who left must not be taken for them.
  a.radio([c.id]);
  const place = c.id;
  c.leave();
  await until("the place", () => a.crew.length === 2);
  const dan = await account(server.SITE, "dan");
  await dan.call("moon", { name: "Dan Four", colour: 4 });
  const d = await open(dan);
  await until("dan", () => d.id === place);
  await sleep(1600);
  a.talk();
  await sleep(150);
  assert.equal(d.voices.length, 0);
  assert.doesNotMatch(server.log, /voice|radio/);
  d.leave();
  await until("two again", () => a.crew.length === 2);
  assert.equal(a.closed, false);
});
test("impossible positions and broken messages are refused", async () => {
  const was = b.people.get(a.id), at = [a.x, a.z];
  for (const [x, z] of [[1500, 900], [NaN, 0], [Infinity, 0], [9000, 0]]) { [a.x, a.z] = [x, z]; a.state(0); await sleep(30); }
  await until("being put back", () => a.placed > 1);
  await sleep(150);
  assert.ok(Math.hypot(b.people.get(a.id).x - was.x, b.people.get(a.id).z - was.z) < 1);
  [a.x, a.z] = at;
  a.send(2); a.send(4); a.send(6, 1); a.send(99); a.send(2, Buffer.alloc(5)); a.send(4, 77);
  stay(a);
  await sleep(150);
  assert.equal(a.closed, false);
});
test("a rover takes a driver and passengers, and only the driver moves it", async () => {
  await Promise.all([go(a, -5, 43), go(b, -5, 49)]);
  a.send(4, 2);
  await until("the driver", () => a.rovers.get(2).seats[0] === a.id);
  b.send(4, 2);
  await until("the passenger", () => a.rovers.get(2).seats[1] === b.id);
  await go(a, 60, 90, { rover: 2 });
  await until("the drive", () => Math.abs(b.rovers.get(2).x - 60) < 0.5);
  assert.ok(Math.abs(b.people.get(b.id).x - 60) < 0.5, "the passenger comes along");
  [b.x, b.z] = [0, 0]; b.state(0, { rover: { x: 0, y: 0, z: 0 } });
  await sleep(150);
  assert.ok(Math.abs(b.rovers.get(2).x - 60) < 0.5);
  a.send(5);
  await until("the passenger taking over", () => b.rovers.get(2).seats[0] === b.id && b.rovers.get(2).seats[1] === 0);
  b.send(5);
  await until("an empty rover", () => b.rovers.get(2).seats.every((s) => s === 0));
  [a.x, a.z] = [60, 92]; [b.x, b.z] = [60, 88]; stay(a); stay(b);
});
test("a mast needs someone at its generator, and stays once it is repaired", async () => {
  const task = a.tasks.find((t) => t.kind === 2), over = () => a.events.some((e) => e[0] === 1 && e[2] === 2);
  const score = (p) => p.crew.find((c) => c.id === p.id).score, before = [score(a), score(b)];
  await Promise.all([go(a, task.x + 1, task.z), go(b, task.items[1].x, task.items[1].z)]);
  const guards = [guard(a), guard(b)], now = () => a.tasks.find((t) => t.id === task.id);
  await work(a, task, 0, () => now().workers === 1);
  await assert.rejects(work(a, task, 0, () => now().progress > 0, 1500), /timed out/);
  await Promise.all([work(a, task, 0, over, 30000), work(b, task, 1, over, 30000)]);
  await until("a new task", () => a.done === 1 && a.tasks.length === 4 && !now());
  await until("the score", () => score(a) >= before[0] + 10 && score(b) >= before[1] + 10);
  assert.ok(a.built.some((t) => t.kind === 2 && Math.hypot(t.x - task.x, t.z - task.z) < 0.1));
  assert.equal(b.shift.done, 1);
  guards.forEach((stop) => stop());
});
test("one account plays once, and signing out or leaving frees the place", async () => {
  const again = await open(ann);
  await until("the old one ending", () => a.goodbye && a.closed);
  assert.match(a.goodbye, /somewhere else/);
  b.leave();
  await until("one left", () => again.crew.length === 1);
  again.leave();
  await sleep(200);
  assert.equal((await ann.call("moon")).online, 0);
});
test("score and progress survive a restart", async () => {
  await server.stop(); await server.start();
  const { player } = await ann.call("moon");
  assert.equal(player.name, "Ann One");
  assert.ok(player.score >= 10);
  assert.equal((await fetch(server.SITE + "/api/moon/board")).status, 401);
  const board = await ann.call("moon/board");
  assert.deepEqual(board.leaders.map((l) => l.score), board.leaders.map((l) => l.score).sort((x, y) => y - x));
  const mine = board.leaders.find((l) => l.you);
  assert.deepEqual([mine.name, mine.score, mine.tasks], ["Ann One", player.score, 1]);
  assert.equal(board.leaders.filter((l) => l.you).length, 1);
  assert.ok(!board.leaders.some((l) => l.name === "Dan Four"), "no score, no place");
  assert.equal((await account(server.SITE, "eve").then((eve) => eve.call("moon/board"))).leaders.some((l) => l.you), false);
  assert.equal(board.achievements.find((x) => x.name === "First shift").count, 1);
  assert.equal(mine.achievements, board.achievements.filter((x) => x.count >= x.goal).length);
  assert.doesNotMatch(JSON.stringify(board), /@/);
  const back = await open(ann);
  await until("the count", () => back.done === 1);
  await until("the mast", () => back.built.length === 1);
  back.leave();
});
test("nothing went wrong inside the server", () => assert.doesNotMatch(server.log, /error/));

let failed = 0;
try {
  server = await serve(18095, "abc");
  for (const [name, run] of tests) {
    try { await run(); console.log("ok    " + name); }
    catch (error) { failed++; console.log("FAIL  " + name + "\n" + error.stack); }
  }
} finally {
  await server?.end();
}
process.exit(failed ? 1 : 0);
