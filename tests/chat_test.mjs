// End-to-end test of the relay for the Guudam messenger.
//   node tests/chat_test.mjs   (Node 18 or newer, after building)
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import { mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { connect } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const KEY = randomBytes(16).toString("hex");
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
async function until(what, check) {
  for (const end = Date.now() + 5000; Date.now() < end; await sleep(10)) { const got = check(); if (got) return got; }
  assert.fail("timed out waiting for " + what);
}

const size = (folder) => readdirSync(folder, { withFileTypes: true }).reduce((n, f) => n + (f.isDirectory() ? size(join(folder, f.name)) : statSync(join(folder, f.name)).size), 0);

async function serve(port, key, data = mkdtempSync(join(tmpdir(), "5reep4thy-com-chat-test-")), on = true) {
  if (on) writeFileSync(join(data, "chat-switch"), "on\n");
  const self = { port, data, log: "" };
  const child = spawn(join(root, "build/5reep4thy-com-backend"), { cwd: root, env: { ...process.env, SITE_DATA: data, SITE_PORT: String(port), SITE_CHAT_KEY: key } });
  child.stdout.on("data", (chunk) => (self.log += chunk));
  child.stderr.on("data", (chunk) => (self.log += chunk));
  self.stop = () => new Promise((resolve) => { child.on("exit", resolve); child.kill(); });
  self.end = async () => { await self.stop(); rmSync(data, { recursive: true, force: true }); };
  await until("the server", () => self.log.includes("Serving"));
  return self;
}

// A phone. Resolves to the HTTP status if it is refused.
function phone(port, key = KEY) {
  const self = { got: [], answers: [], closed: false };
  return new Promise((resolve, reject) => {
    const socket = connect(port, "127.0.0.1", () => socket.write(`GET /api/chat HTTP/1.1\r\nHost: 127.0.0.1:${port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n`
      + `Sec-WebSocket-Key: ${randomBytes(16).toString("base64")}\r\nSec-WebSocket-Version: 13\r\nX-Chat-Key: ${key}\r\n\r\n`));
    const frame = (opcode, payload) => {
      const mask = randomBytes(4), n = payload.length;
      const head = n < 126 ? Buffer.from([0x80 | opcode, 0x80 | n]) : Buffer.from([0x80 | opcode, 0x80 | 126, n >> 8, n & 255]);
      if (!socket.destroyed) socket.write(Buffer.concat([head, mask, Buffer.from(payload.map((b, i) => b ^ mask[i % 4]))]));
    };
    self.raw = (bytes) => frame(2, bytes);
    self.listen = (address) => frame(2, Buffer.concat([Buffer.from([1]), address]));
    self.ignore = (address) => frame(2, Buffer.concat([Buffer.from([2]), address]));
    self.pass = async (address, packet) => {
      const tag = randomBytes(4);
      frame(2, Buffer.concat([Buffer.from([3]), tag, address, packet]));
      return (await until("an answer", () => self.answers.find((a) => a.tag.equals(tag)))).passed;
    };
    self.leave = () => socket.destroy();
    let buffer = Buffer.alloc(0), ready = false, parts = [];
    socket.on("data", (chunk) => {
      buffer = Buffer.concat([buffer, chunk]);
      if (!ready) {
        const end = buffer.indexOf("\r\n\r\n");
        if (end < 0) return;
        const status = Number(buffer.toString("latin1", 9, 12));
        if (status !== 101) { socket.destroy(); return resolve(status); }
        buffer = buffer.subarray(end + 4);
        ready = true;
        resolve(self);
      }
      while (buffer.length >= 2) {
        let n = buffer[1] & 127, at = 2;
        if (n === 126) { if (buffer.length < 4) return; n = buffer.readUInt16BE(2); at = 4; }
        if (buffer.length < at + n) return;
        const last = buffer[0] & 0x80, piece = Buffer.from(buffer.subarray(at, at + n));
        let opcode = buffer[0] & 15, m = piece;
        buffer = buffer.subarray(at + n);
        if (opcode < 8) {  // a message can come in several frames
          parts.push(piece);
          if (!last) continue;
          opcode = 2; m = Buffer.concat(parts); parts = [];
        }
        if (opcode === 9) frame(10, m);
        if (opcode === 8) { frame(8, m); self.closed = true; }
        if (opcode === 2 && m[0] === 3) self.got.push({ address: m.subarray(1, 33), packet: m.subarray(33) });
        if (opcode === 2 && m[0] === 4) self.answers.push({ tag: m.subarray(1, 5), passed: m[5] });
      }
    });
    socket.on("close", () => (self.closed = true)).on("error", reject);
  });
}

const tests = [];
const test = (name, run) => tests.push([name, run]);
let server;

test("only phones with the key get in", async () => {
  assert.equal(await phone(server.port, "wrong"), 401);
  assert.equal(await phone(server.port, ""), 401);
});
test("a packet reaches whoever listens, unchanged, and nobody else", async () => {
  const [a, b, c] = await Promise.all([phone(server.port), phone(server.port), phone(server.port)]);
  const address = randomBytes(32), packet = randomBytes(4096);
  b.listen(address); c.listen(randomBytes(32));
  await sleep(50);
  assert.equal(await a.pass(address, packet), 1);
  await until("the packet", () => b.got.length);
  assert.ok(b.got[0].packet.equals(packet) && b.got[0].address.equals(address));
  assert.equal(a.got.length + c.got.length, 0);
  for (const p of [a, b, c]) p.leave();
});
test("nothing is kept for someone who is away", async () => {
  const a = await phone(server.port), b = await phone(server.port), address = randomBytes(32);
  assert.equal(await a.pass(address, randomBytes(4096)), 0);
  b.listen(address);
  await sleep(150);
  assert.equal(b.got.length, 0);
  assert.equal(await a.pass(address, randomBytes(4096)), 1);
  b.ignore(address);
  await sleep(50);
  assert.equal(await a.pass(address, randomBytes(4096)), 0);
  b.listen(address);
  await sleep(50);
  b.leave();
  await sleep(100);
  assert.equal(await a.pass(address, randomBytes(4096)), 0);
  a.leave();
});
test("anything but a whole packet ends the connection", async () => {
  for (const bytes of [Buffer.from([9]), Buffer.alloc(0), Buffer.concat([Buffer.from([3]), randomBytes(36 + 100)]), Buffer.concat([Buffer.from([1]), randomBytes(31)]), Buffer.alloc(4200, 3)]) {
    const a = await phone(server.port);
    a.raw(bytes);
    await until("the end", () => a.closed);
    a.leave();
  }
});
test("a flood is held back", async () => {
  const a = await phone(server.port), b = await phone(server.port), address = randomBytes(32);
  b.listen(address);
  await sleep(50);
  const passed = await Promise.all(Array.from({ length: 600 }, () => a.pass(address, randomBytes(4096))));
  const through = passed.filter(Boolean).length;
  assert.ok(through >= 1 && through < 600, `${through} of 600`);
  await until("those that got through", () => b.got.length === through);
  a.leave(); b.leave();
});
test("nothing was logged or stored", async () => {
  assert.equal(server.log.trim().split("\n").length, 1, server.log);
  assert.equal(size(server.data), server.before);
});
test("without a key there is no relay", async () => {
  const off = await serve(18099, "");
  assert.equal(await phone(off.port, ""), 404);
  await off.end();
});

test("admins turn it on and off, which disconnects everyone and outlasts a restart", async () => {
  const data = mkdtempSync(join(tmpdir(), "5reep4thy-com-chat-test-")), email = "pat@example.com", password = randomBytes(12).toString("hex");
  const admin = (args, input = "") => assert.equal(spawnSync(join(root, "build/5reep4thy-com-backend"), args, { cwd: root, env: { ...process.env, SITE_DATA: data }, input }).status, 0);
  admin(["add-user", email], `${password}\n${password}\n`);
  let site = await serve(18099, KEY, data, false), cookie = "";
  const call = async (path, body, headers = { "X-Site": "1" }) => {
    const res = await fetch(`http://127.0.0.1:18099/api/${path}`, body ? { method: "POST", headers: { ...headers, cookie }, body: JSON.stringify(body) } : { headers: { cookie } });
    if (res.headers.get("set-cookie")) cookie = res.headers.get("set-cookie").split(";")[0];
    return [res.status, (await res.json()).on];
  };
  assert.equal(await phone(18099), 503, "off until an admin turns it on");
  assert.equal(await phone(18099, "wrong"), 401, "only phones with the key learn that it is off");
  assert.equal((await call("chat/switch"))[0], 401);
  assert.equal((await call("chat/switch", { on: true }))[0], 401);
  assert.equal((await call("login", { email, password }))[0], 200);
  assert.equal((await call("chat/switch"))[0], 403);
  assert.equal((await call("chat/switch", { on: true }))[0], 403);
  admin(["make-admin", email]);
  assert.equal((await call("chat/switch", { on: true }, {}))[0], 403, "no X-Site header");
  for (const body of [{}, { on: "true" }, { on: 1 }]) assert.equal((await call("chat/switch", body))[0], 400);
  assert.deepEqual(await call("chat/switch"), [200, false]);
  assert.ok(!readdirSync(data).includes("chat-switch"));

  assert.deepEqual(await call("chat/switch", { on: true }), [200, true]);
  const [a, b] = await Promise.all([phone(18099), phone(18099)]), address = randomBytes(32);
  b.listen(address);
  await sleep(50);
  assert.equal(await a.pass(address, randomBytes(4096)), 1);
  assert.deepEqual(await call("chat/switch", { on: false }), [200, false]);
  await until("both to be disconnected", () => a.closed && b.closed);
  assert.equal(await phone(18099), 503);
  await site.stop();
  assert.equal(readFileSync(join(data, "chat-switch"), "utf8"), "off\n");
  site = await serve(18099, KEY, data, false);
  assert.equal(await phone(18099), 503);
  assert.deepEqual(await call("chat/switch", { on: true }), [200, true]);
  await site.stop();
  site = await serve(18099, KEY, data, false);
  const c = await phone(18099);
  assert.ok(c.got, "still on after a restart");
  c.leave();
  await site.end();
});

server = await serve(18098, KEY);
server.before = size(server.data);
let failed = 0;
for (const [name, run] of tests) {
  try { await run(); console.log("ok  " + name); } catch (error) { failed++; console.error("FAILED  " + name + "\n", error); }
}
await server.end();
process.exit(failed ? 1 : 0);
