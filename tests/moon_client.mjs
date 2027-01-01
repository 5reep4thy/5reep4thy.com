// Players and a server for the tests of the Moon game.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { randomBytes, randomUUID } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import { connect } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const tools = mkdtempSync(join(tmpdir(), "5reep4thy-com-moon-ground-"));
process.on("exit", () => rmSync(tools, { recursive: true, force: true }));
export const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
export async function until(what, check, ms = 5000) {
  for (const end = Date.now() + ms; Date.now() < end; await sleep(20)) { const got = check(); if (got) return got; }
  assert.fail("timed out waiting for " + what);
}

// The same terrain as the server, along a straight walk.
execFileSync("c++", ["-std=c++20", "-O2", "-I" + join(root, "game/shared"), "-x", "c++", "-", "-o", join(tools, "ground")], { input: `
#include <world.h>
#include <cstdio>
#include <cstdlib>
int main(int c, char** v) { for (int i = 1; i + 1 < c; i += 2) std::printf("%f\\n", world::height(std::atof(v[i]), std::atof(v[i + 1]))); }` });
export const heights = (points) => execFileSync(join(tools, "ground"), points.flat().map(String), { encoding: "utf8" }).trim().split("\n").map(Number);

// `kinds` are the tasks that may open, as in SITE_MOON_TASKS, and `event` what comes out of the sky at once, as in SITE_MOON_EVENT.
export async function serve(port, kinds, event) {
  const data = mkdtempSync(join(tmpdir(), "5reep4thy-com-moon-test-"));
  const self = { SITE: `http://127.0.0.1:${port}`, data, log: "", child: null,
    async start() {
      const env = { ...process.env, SITE_DATA: data, SITE_PORT: String(port), SITE_SIGNUP: "open", ...(kinds ? { SITE_MOON_TASKS: kinds } : {}), ...(event ? { SITE_MOON_EVENT: event } : {}) };
      const child = self.child = spawn(join(root, "build/5reep4thy-com-backend"), { cwd: root, env });
      await new Promise((resolve, reject) => {
        let out = "";
        child.stdout.on("data", (chunk) => { self.log += chunk; out += chunk; if (out.includes("Serving")) resolve(); });
        child.stderr.on("data", (chunk) => process.stderr.write(chunk));
        child.on("exit", (code) => reject(new Error("server exited: " + code)));
      });
    },
    stop: () => new Promise((resolve) => { self.child.removeAllListeners("exit"); self.child.on("exit", resolve); self.child.kill(); }),
    async end() { await self.stop(); rmSync(data, { recursive: true, force: true }); },
  };
  await self.start();
  return self;
}

export async function account(SITE, name) {
  const self = { SITE, cookie: "", async call(path, body, headers = { "X-Site": "1" }) {
    const res = await fetch(`${SITE}/api/${path}`, body === undefined ? { headers: { cookie: self.cookie } }
      : { method: "POST", headers: { ...headers, cookie: self.cookie }, body: JSON.stringify(body) });
    const set = res.headers.get("set-cookie");
    if (set) self.cookie = set.split(";")[0];
    return { status: res.status, ...(await res.json()) };
  } };
  assert.equal((await self.call("signup", { email: `${name}@example.com`, password: "orbit " + randomUUID() })).status, 201);
  return self;
}

// A small WebSocket client, as Node 18 has none. Resolves to the HTTP status if it is refused.
export function open({ SITE, cookie }, { origin = SITE, version = 6 } = {}) {
  const PORT = Number(new URL(SITE).port);
  const p = { x: 0, y: 0, z: 0, orbit: 0, health: 100, aliens: new Map(), shots: [], sos: [], built: [], code: null, shift: null, id: 0, crew: [], people: new Map(), rovers: new Map(), tasks: [], chats: [], events: [], voices: [], earned: [], bearings: null, things: [], used: [], ball: null, cave: false, open: false, caveThings: [], caveUsed: [], signal: null, pings: [], found: 0, sky: null, strikes: [], finds: [], stock: 0, parts: [], notes: [], scans: [], toolsUsed: [], turrets: [], race: null, match: null, far: [], farUsed: [], placed: 0, goodbye: null, closed: false, snapshots: 0, working: [0, 0] };
  return new Promise((resolve, reject) => {
    const socket = connect(PORT, "127.0.0.1", () => socket.write(`GET /api/moon/play HTTP/1.1\r\nHost: 127.0.0.1:${PORT}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n`
      + `Sec-WebSocket-Key: ${randomBytes(16).toString("base64")}\r\nSec-WebSocket-Version: 13\r\n${origin ? `Origin: ${origin}\r\n` : ""}Cookie: ${cookie}\r\n\r\n`));
    let buffer = Buffer.alloc(0), ready = false;
    const frame = (opcode, payload) => {
      const mask = randomBytes(4), head = payload.length < 126 ? Buffer.from([0x80 | opcode, 0x80 | payload.length])
        : Buffer.from([0x80 | opcode, 0x80 | 126, payload.length >> 8, payload.length & 255]);
      if (!socket.destroyed) socket.write(Buffer.concat([head, mask, Buffer.from(payload.map((b, i) => b ^ mask[i % 4]))]));
    };
    p.send = (...bytes) => frame(2, Buffer.concat(bytes.map((b) => typeof b === "number" ? Buffer.from([b]) : b)));
    p.leave = () => socket.destroy();
    p.say = (text) => { const b = Buffer.from(text); p.send(3, b.length, b); };
    p.talk = (speech = Buffer.alloc(244, 7)) => p.send(11, speech);
    // Who to talk to and whom to hear, as player ids, or null for everyone.
    p.radio = (talk, hear = null, muted = []) => {
      const b = Buffer.alloc(8), bits = (ids) => ids.reduce((all, id) => (all | 1 << id - 1) >>> 0, 0);
      b.writeUInt32LE(bits(talk ?? []), 0); b.writeUInt32LE(bits(hear ?? muted), 4);
      p.send(12, (talk ? 0 : 1) | (hear ? 0 : 2), b);
    };
    p.use = (thing) => p.send(13, thing);
    p.shoot = (id, at) => { const b = Buffer.alloc(12); b.writeFloatLE(at.x, 0); b.writeFloatLE(at.y, 4); b.writeFloatLE(at.z, 8); p.send(7, id, b); };
    p.state = (y, { flags = 1, rover } = {}) => {
      const b = Buffer.alloc(19);
      b.writeFloatLE(p.x, 0); b.writeFloatLE(y, 4); b.writeFloatLE(p.z, 8);
      b[16] = flags | (p.working[0] ? 16 : 0); b[17] = p.working[0]; b[18] = p.working[1];
      if (!rover) return p.send(2, b);
      const r = Buffer.alloc(23);
      r.writeFloatLE(rover.x, 0); r.writeFloatLE(rover.y, 4); r.writeFloatLE(rover.z, 8); 
      (rover.turn ?? [0, 0, 0, 1]).forEach((v, i) => r.writeInt16LE(Math.round(v * 32767), 12 + 2 * i)); r.writeInt16LE((rover.speed ?? 0) * 100, 20);
      p.send(2, b, r);
    };
    const read = (b) => {
      let at = 1;
      const u8 = () => b[at++], f32 = () => (at += 4, b.readFloatLE(at - 4)), u32 = () => (at += 4, b.readUInt32LE(at - 4)), i16 = () => (at += 2, b.readInt16LE(at - 2)), u16 = () => (at += 2, b.readUInt16LE(at - 2));
      const text = () => { const n = u8(); at += n; return b.toString("utf8", at - n, at); };
      switch (b[0]) {
        case 1: p.id = u8(); p.found = b.readUInt16LE(at); break;
        case 2: p.crew = Array.from({ length: u8() }, () => ({ id: u8(), colour: u8(), tool: u8(), score: u32(), account: u32(), name: text() })); break;
        case 3: {
          p.snapshots++; u32(); p.people.clear();
          for (let n = u8(); n--;) { const id = u8(), x = f32(), y = f32(), z = f32(); at += 4; const flags = u8(); at += 2; const health = u8(); if (id === p.id) p.health = health; p.people.set(id, { x, y, z, flags, health, down: !!(flags & 64), orbit: !!(flags & 128) }); }
          for (let n = u8(); n--;) { const id = u8(), x = f32(), y = f32(), z = f32(); at += 11; p.rovers.set(id, { x, y, z, cargo: u8(), seats: [u8(), u8(), u8(), u8()] }); }
          p.aliens.clear();
          for (let n = u8(); n--;) p.aliens.set(u8(), { kind: u8(), x: i16() / 10, y: i16() / 10, z: i16() / 10, yaw: u8(), health: u8(), biting: u8() });
          break;
        }
        case 4: p.done = u32(); p.level = u8(); at += 2;
          p.tasks = Array.from({ length: u8() }, () => ({ id: u8(), kind: u8(), x: f32(), y: f32(), z: f32(), progress: u8(), needed: u8(), workers: u8(), carrier: u8(),
            items: Array.from({ length: u8() }, () => ({ x: f32(), y: f32(), z: f32(), done: u8(), holder: u8() })) })); break;
        case 5: p.chats.push([u8(), text()]); break;
        case 6: p.events.push([u8(), u8(), u8()]); break;
        case 7: p.x = f32(); p.y = f32(); p.z = f32(); { const where = u8(); p.orbit = where === 1 ? 1 : 0; p.cave = where === 2; } p.placed++; break;
        case 8: p.pings.push([u8(), f32(), f32()]); break;
        case 9: p.goodbye = text(); break;
        case 10: p.shots.push({ id: u8(), hit: u8(), x: f32(), y: f32(), z: f32() }); break;
        case 11: p.sos.push(u8()); break;
        case 12: p.shift = { left: b.readUInt16LE(at), done: b[at + 2], goal: b[at + 3] }; at += 4; break;
        case 13: p.code = { task: u8(), list: Array.from({ length: u8() }, u8) }; break;
        case 14: p.built = Array.from({ length: u8() }, () => ({ kind: u8(), x: f32(), z: f32() })); break;
        case 15: p.voices.push({ id: u8(), some: u8(), speech: b.subarray(at) }); break;
        case 16: p.earned.push([u8(), text()]); break;
        case 17: p.bearings = { task: u8(), list: Array.from({ length: u8() }, () => ({ id: u8(), far: (at += 2, b.readUInt16LE(at - 2)), way: u8() })) }; break;
        case 18: p.things = Array.from({ length: u8() }, u8); break;
        case 19: p.used.push([u8(), u8(), u8()]); break;
        case 20: p.ball = Array.from({ length: 6 }, f32); break;
        case 21: p.open = !!u8(); p.caveThings = Array.from({ length: u8() }, u8); break;
        case 22: p.caveUsed.push([u8(), u8()]); break;
        case 23: p.signal = { base: !!u8(), linked: u32() }; break;
        case 24: p.sky = { time: f32(), event: u8(), stage: u8(), left: u16(), x: f32(), z: f32() }; break;
        case 25: p.strikes.push({ x: f32(), z: f32(), ms: u16() }); break;
        case 26: p.finds = Array.from({ length: u8() }, () => ({ number: u8(), kind: u8(), x: f32(), z: f32() })); break;
        case 27: p.stock = u32(); p.parts = Array.from({ length: u8() }, () => ({ number: u8(), kind: u8(), x: f32(), z: f32(), facing: u8(), owner: u32() })); break;
        case 28: p.notes.push(text()); break;
        case 29: p.scans.push({ id: u8(), list: Array.from({ length: u8() }, () => ({ what: u8(), x: f32(), z: f32() })) }); break;
        case 30: p.toolsUsed.push({ id: u8(), tool: u8(), x: f32(), y: f32(), z: f32() }); break;
        case 31: p.turrets.push({ part: u8(), x: f32(), y: f32(), z: f32() }); break;
        case 32: p.race = { stage: u8(), time: u16() / 10, racers: Array.from({ length: u8() }, () => ({ id: u8(), gates: u8(), ms: u32() })) }; break;
        case 33: p.match = { stage: u8(), left: u16(), goals: [u8(), u8()], teams: [u32(), u32()] }; break;
        case 34: p.far = Array.from({ length: u8() }, u8); break;
        case 35: p.farUsed.push([u8(), u8()]); break;
      }
      assert.equal(at <= b.length, true, "short message " + b[0]);
    };
    socket.on("data", (chunk) => {
      buffer = Buffer.concat([buffer, chunk]);
      if (!ready) {
        const end = buffer.indexOf("\r\n\r\n");
        if (end < 0) return;
        const status = Number(buffer.toString("latin1", 9, 12));
        if (status !== 101) { socket.destroy(); return resolve(status); }
        ready = true; buffer = buffer.subarray(end + 4); p.send(1, version); resolve(p);
      }
      for (;;) {
        if (buffer.length < 2) return;
        const small = buffer[1] & 127, head = small < 126 ? 2 : 4;
        if (buffer.length < head) return;
        const size = small < 126 ? small : buffer.readUInt16BE(2);
        if (buffer.length < head + size) return;
        const body = buffer.subarray(head, head + size), opcode = buffer[0] & 15;
        buffer = buffer.subarray(head + size);
        if (opcode === 2) read(Buffer.from(body));
        else if (opcode === 9) frame(10, Buffer.from(body));
        else if (opcode === 8) { frame(8, Buffer.from(body)); socket.end(); }
      }
    });
    socket.on("close", () => { p.closed = true; }).on("error", reject);
  });
}

// Moves at just under the speed limit, alone or driving a rover.
export async function go(p, x, z, { rover } = {}) {
  const from = rover ? p.rovers.get(rover) : p, start = [from.x, from.z];
  const steps = Math.max(1, Math.ceil(Math.hypot(x - start[0], z - start[1]) / 3.6));
  const points = Array.from({ length: steps }, (_, i) => [start[0] + (x - start[0]) * (i + 1) / steps, start[1] + (z - start[1]) * (i + 1) / steps]);
  const ys = heights(points), refused = p.placed;
  for (let i = 0; i < steps; i++) {
    const [px, pz] = points[i];
    [p.x, p.z] = [px, pz];
    p.state(ys[i], rover ? { rover: { x: px, y: ys[i] + 0.6, z: pz } } : {});
    await sleep(85);
  }
  if (!p.people.get(p.id)?.down) assert.equal(p.placed, refused, "a legal move was refused");
}
export const stay = (p) => p.state(heights([[p.x, p.z]])[0]);
export async function work(p, task, item, done, ms = 60000) {
  p.working = [task.id, item];
  const y = p.orbit ? p.y : heights([[p.x, p.z]])[0];
  try { return await until("work", () => (p.state(y), done()), ms); } finally { p.working = [0, 0]; p.state(y); }
}

// Someone with an account and a callsign, in the game.
export async function join_in(server, name, colour = 1) {
  const who = await account(server.SITE, name);
  assert.equal((await who.call("moon", { name: name + " Crew", colour })).status, 200);
  const p = await open(who);
  p.who = who;
  await until("the world", () => p.placed && p.snapshots && p.tasks.length);
  return p;
}
// Shoots whatever comes near, as fast as the laser goes, until told to stop.
export function guard(p, reach = 100) {
  const timer = setInterval(() => {
    let best, near = reach;
    for (const [id, a] of p.aliens) {
      const far = Math.hypot(a.x - p.x, a.z - p.z, p.orbit ? a.y - p.y : 0);
      if (a.kind !== 4 && far < near) [best, near] = [[id, a], far];
    }
    if (best) p.shoot(best[0], best[1]);
  }, 210);
  return () => clearInterval(timer);
}
