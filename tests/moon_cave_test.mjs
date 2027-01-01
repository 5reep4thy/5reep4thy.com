// Checks the Moon game's tunnels: their shape, as both the game and the server know it, and then
// with players on a real server that light, signal, the door and what is found work together.
//   node tests/moon_cave_test.mjs   (Node 18 or newer, after building; needs a C++ compiler)
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { go, join_in, serve, sleep, until } from "./moon_client.mjs";

const root = join(dirname(fileURLToPath(import.meta.url)), ".."), folder = mkdtempSync(join(tmpdir(), "5reep4thy-com-cave-test-"));
const run = (...args) => execFileSync(join(folder, "cave"), args.map(String), { encoding: "utf8", maxBuffer: 1 << 26 });
execFileSync("c++", ["-std=c++20", "-O2", "-Wall", "-Wextra", "-I" + join(root, "game/shared"), "-x", "c++", "-", "-o", join(folder, "cave")], { stdio: ["pipe", "inherit", "inherit"], input: `
#include <cave.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>
using namespace cave;
constexpr float kStep = 0.5f;
constexpr int kX = int(kWide / kStep), kZ = int(kLong / kStep);
struct Cell { int x, z; };
Place where(Cell c) { return {kWest + (c.x + 0.5f) * kStep, kNorth + (c.z + 0.5f) * kStep}; }
Cell cell(Place p) { return {int((p.x - kWest) / kStep), int((p.z - kNorth) / kStep)}; }
std::vector<int> from;
std::vector<char> room;
// Everywhere that can be walked to, and from where.
void walk(Place start, bool door, Place shut, float around) {
    from.assign(std::size_t(kX) * kZ, -2);
    std::deque<Cell> next{cell(start)};
    from[next[0].z * kX + next[0].x] = -1;
    while (!next.empty()) {
        const Cell c = next.front();
        next.pop_front();
        for (const auto [dx, dz] : {Cell{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const Cell n{c.x + dx, c.z + dz};
            if (n.x < 0 || n.z < 0 || n.x >= kX || n.z >= kZ || from[n.z * kX + n.x] != -2 || !room[n.z * kX + n.x]) continue;
            const Place p = where(n);
            if ((!door && past_door(p.x, p.z) != 0) || distance(p, shut) < around) continue;
            from[n.z * kX + n.x] = c.z * kX + c.x;
            next.push_back(n);
        }
    }
}
int steps(Place to) {
    int n = 0, at = cell(to).z * kX + cell(to).x;
    if (from[at] == -2) return -1;
    for (; at >= 0; at = from[at]) ++n;
    return n;
}
int main(int argc, char** argv) {
    room.resize(std::size_t(kX) * kZ);
    for (int z = 0; z < kZ; ++z) for (int x = 0; x < kX; ++x) { const Place p = where({x, z}); room[z * kX + x] = at(p.x, p.z).inside >= 1.45f; }
    if (argc > 5) {  // a way: from x z to x z, door
        walk({float(std::atof(argv[1])), float(std::atof(argv[2]))}, std::atoi(argv[5]), {}, 0);
        std::vector<Place> way;
        for (int at = cell({float(std::atof(argv[3])), float(std::atof(argv[4]))}).z * kX + cell({float(std::atof(argv[3])), float(std::atof(argv[4]))}).x; at >= 0; at = from[at]) way.push_back(where({at % kX, at / kX}));
        for (std::size_t i = way.size(); i-- > 0;) std::printf("%f %f %f\\n", way[i].x, at(way[i].x, way[i].z).floor, way[i].z);
        return 0;
    }
    int failed = 0;
    const auto check = [&](bool good, const char* what, int i = -1) { if (!good) ++failed, std::printf("FAIL  %s %d\\n", what, i); };
    for (int x = 0; x < kX; ++x) check(!room[x] && !room[(kZ - 1) * kX + x], "open at the edge", x);
    for (int z = 0; z < kZ; ++z) check(!room[z * kX] && !room[z * kX + kX - 1], "open at the side", z);
    float steepest = 0;
    for (int z = 1; z < kZ - 1; ++z)
        for (int x = 1; x < kX - 1; ++x) {
            if (!room[z * kX + x]) continue;
            const Place p = where({x, z});
            const Here h = at(p.x, p.z);
            check(h.roof - h.floor >= kTall && h.floor < kTop - 50, "too low to stand");
            steepest = std::max(steepest, std::abs(at(p.x + kStep, p.z).floor - h.floor) / kStep);
        }
    check(steepest < 0.8f, "too steep to walk", int(steepest * 100));
    const Place start = place(kThings[0]), heart = place(kThings[kThingCount - 1]);
    walk(start, false, {}, 0);
    for (int i = 0; i < kThingCount; ++i) check(steps(place(kThings[i])) > 0, "cannot be reached alone", i);
    for (const auto& plate : kPlates) check(steps(plate) > 0, "a plate cannot be reached");
    const int alone = steps(heart);
    walk(start, true, {}, 0);
    const int together = steps(heart);
    check(together > 0 && together < alone * 0.75f, "the door saves too little", alone - together);
    // The door leaves no gap beside it: with the long way shut as well, there is no way.
    walk(start, false, {kStart.x + 290, kStart.z - 90}, 14);
    check(steps(heart) < 0, "a gap beside the door");
    // Along the short way each post reaches the next, and the last one the heart.
    const int chain[] = {0, 2, 3, 4, 5, 6, kThingCount - 1};
    for (int i = 0; i + 1 < int(std::size(chain)); ++i)
        check(distance(place(kThings[chain[i]]), place(kThings[chain[i + 1]])) < kPostSignal + (i == 5 ? kSuitSignal : kPostSignal), "the signal does not get across", i);
    check(distance(start, place(kThings[2])) > kSuitSignal + kPostSignal, "there is signal without any post");
    // Whoever is pushed out of the rock ends up where they can stand.
    for (int i = 0; i < 4000; ++i) {
        float x = kWest + world::unit(world::hash(i, 1, 5)) * kWide, z = kNorth + world::unit(world::hash(i, 2, 5)) * kLong;
        const float in = at(x, z).inside;
        if (in < 0.3f || in >= 1.45f) continue;
        push_out(x, z, true);
        check(at(x, z).inside > 1.2f, "stuck in the rock", i);
    }
    std::printf("%d failed; %d m alone, %d m together\\n", failed, alone / 2, together / 2);
    return failed ? 1 : 0;
}` });

let failed = 0;
const test = async (name, body) => {
  try { await body(); console.log("ok    " + name); } catch (error) { failed++; console.log(`FAIL  ${name}\n${error.stack}\n${error.stdout ?? ""}`); }
};
// By their numbers in cave::kThings; x and z as in the world.
const at = (x, z) => [150 + x, 150 + z];
const things = { lift: at(0, 0), far: at(300, 95), post1: at(77, 22), post2: at(129, -14), post3: at(171, 30), post4: at(200, 82), side: at(61, -60), heart: at(275, 48) };
const heart = 18, crystal = 8;
// Walks there through the tunnels. `door` says whether to go through it.
async function walk(p, [x, z], door = false) {
  const way = run(p.x, p.z, x, z, door ? 1 : 0, 0).trim().split("\n").map((line) => line.split(" ").map(Number));
  assert.ok(way.length > 1 || Math.hypot(p.x - x, p.z - z) < 1, "there is no way");
  const refused = p.placed;
  for (let i = 0; i < way.length; i = i === way.length - 1 ? way.length : Math.min(i + 9, way.length - 1)) {
    [p.x, p.y, p.z] = way[i];
    p.state(p.y);
    await sleep(90);
  }
  assert.equal(p.placed, refused, "a legal move was refused");
}
const down = async (p) => {
  await go(p, 151, 151);
  p.use(0);
  await until("the lift", () => p.cave);
  assert.ok(p.y < -590);
};
const score = (p) => p.crew.find((c) => c.id === p.id).score;

try {
  await test("every place in the tunnels can be reached, and the door keeps shut", () => console.log("      " + run().trim()));
  const server = await serve(18093, "a");
  try {
    const a = await join_in(server, "asha", 1), b = await join_in(server, "ben", 2), c = await join_in(server, "cleo", 3);
    const linked = (p, other) => !!(p.signal.linked >>> (other.id - 1) & 1);
    await test("the lift goes down only from its head", async () => {
      a.use(0);
      await sleep(300);
      assert.equal(a.cave, false);
      await Promise.all([down(a), down(b)]);
      await until("the achievement", () => a.earned.some(([id, name]) => id === a.id && name === "Into the dark"));
      a.send(8, Buffer.alloc(8));  // pointing out does nothing down here
      const placed = a.placed, was = [a.x, a.y, a.z];
      [a.x, a.z] = at(20, 60);  // solid rock
      a.state(a.y);
      await until("being put back", () => a.placed > placed);
      [a.x, a.y, a.z] = was;
    });
    await test("the signal ends without posts, and comes back with them", async () => {
      assert.ok(a.signal.base && linked(a, b) && linked(a, c));
      await walk(a, things.side);
      await until("silence", () => !a.signal.base && a.signal.linked === 0 && !linked(c, a));
      const heard = c.chats.length, voices = c.voices.length;
      a.say("is anyone there");
      a.radio(null);
      a.talk();
      a.send(8);
      await until("hearing oneself", () => a.chats.some(([id, text]) => id === a.id && text === "is anyone there"));
      await sleep(300);
      assert.deepEqual([c.chats.length, c.voices.length], [heard, voices]);
      // Someone in between passes it on.
      await walk(b, at(46, -26));
      await until("the chain", () => a.signal.base && linked(c, a));
      a.say("now it works");
      await until("the message", () => c.chats.some(([, text]) => text === "now it works"));
      await walk(b, things.post1);
      await until("silence again", () => !a.signal.base && !b.signal.base);
      b.use(2);
      await until("the post", () => b.signal.base && b.caveThings[2] === 1);
    });
    await test("what one finds counts for everyone in touch", async () => {
      const before = [score(a), score(b)];
      a.use(crystal);
      await until("the crystal", () => a.caveThings[crystal] === 1);
      await until("the points", () => score(a) === before[0] + 2);
      assert.equal(score(b), before[1], "b was out of reach");
      a.use(crystal);
      await sleep(300);
      assert.equal(score(a), before[0] + 2, "once only");
    });
    await test("two let each other through the door", async () => {
      await Promise.all([walk(b, things.post4), walk(a, things.post2).then(async () => { a.use(3); await walk(a, things.post3); a.use(4); await walk(a, things.post4); a.use(5); })]);
      await until("the base, all the way", () => a.signal.base && b.signal.base);
      const before = [score(a), score(b)], outer = at(222 - 8.5, 69 + 4.25), inner = at(222 + 8.5, 69 - 4.25);
      assert.equal(a.open, false);
      await walk(b, outer);
      await until("the door", () => a.open);
      await walk(a, inner, true);
      await walk(b, at(205, 78));
      await sleep(200);
      assert.equal(a.open, true, "a holds it from the other side");
      await walk(b, at(255, 56), true);
      await walk(a, things.heart);
      await until("it to close", () => !a.open);
      a.use(heart);
      await until("the heart", () => a.earned.some(([id, name]) => id === a.id && name === "Heart of the Moon"));
      await until("the points", () => score(a) === before[0] + 10);
      a.use(heart);
      await sleep(300);
      assert.equal(score(a), before[0] + 10);
    });
    await test("the far lift goes up, but not down", async () => {
      await walk(a, things.far);
      a.use(1);
      await until("the surface", () => !a.cave && a.y > -300);
      a.use(1);
      await sleep(300);
      assert.equal(a.cave, false);
      b.send(9);  // out of oxygen
      await until("the base", () => !b.cave && Math.hypot(b.x, b.z) < 20);
    });
    for (const p of [a, b, c]) p.leave();
  } finally {
    await server.end();
  }
} finally {
  rmSync(folder, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
