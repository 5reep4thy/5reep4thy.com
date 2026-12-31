// Checks the shape of the Moon game's space station, as both the game and the server know it:
// that one can float into every room and up to everything there, and out only through the hangar.
import { execFileSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), ".."), folder = mkdtempSync(join(tmpdir(), "5reep4thy-com-station-test-"));
try {
  execFileSync("c++", ["-std=c++20", "-O2", "-Wall", "-Wextra", "-I" + join(root, "game/shared"), "-x", "c++", "-", "-o", join(folder, "station")], { stdio: ["pipe", "inherit", "inherit"], input: `
#include <station.h>
#include <cstdio>
#include <deque>
#include <vector>
using namespace station;
// A grid a quarter of a metre wide; a person is a ball of 0.75 m, as in the game.
constexpr float kStep = 0.25f, kBody = 0.75f;
constexpr int kX = 330, kY = 270, kZ = 420;
Spot place(int x, int y, int z) { return {(x - kX / 2) * kStep, (y - kY / 2) * kStep - 3, (z - kZ + 60) * kStep}; }
std::size_t cell(int x, int y, int z) { return (std::size_t(x) * kY + y) * kZ + z; }
float gap(Spot p, const Box& b) {
    const auto out = [](float d, float h) { return std::max(std::abs(d) - h, 0.0f); };
    return std::hypot(out(p.x - b.middle.x, b.half.x), out(p.y - b.middle.y, b.half.y), out(p.z - b.middle.z, b.half.z));
}
int main() {
    int failed = 0;
    const auto check = [&](bool good, const char* what, int i = -1) { if (!good) ++failed, std::printf("FAIL  %s %d\\n", what, i); };
    std::vector<char> full(std::size_t(kX) * kY * kZ), seen(full.size());
    for (const auto& b : solids())
        for (int x = 0; x < kX; ++x) {
            if (std::abs(place(x, 0, 0).x - b.middle.x) > b.half.x + kBody) continue;
            for (int y = 0; y < kY; ++y) {
                if (std::abs(place(0, y, 0).y - b.middle.y) > b.half.y + kBody) continue;
                for (int z = 0; z < kZ; ++z) if (gap(place(x, y, z), b) < kBody) full[cell(x, y, z)] = 1;
            }
        }
    // From where the airlocks lead, without leaving through the hangar's mouth.
    struct Cell { int x, y, z; };
    const auto near = [](Spot s) { return Cell{int(std::lround(s.x / kStep)) + kX / 2, int(std::lround((s.y + 3) / kStep)) + kY / 2, int(std::lround(s.z / kStep)) + kZ - 60}; };
    std::deque<Cell> next{near(kArrival)};
    bool out = false;
    float closest[kThingCount];
    std::fill(std::begin(closest), std::end(closest), 1e9f);
    while (!next.empty()) {
        const auto [x, y, z] = next.front();
        next.pop_front();
        if (x < 0 || y < 0 || z < 0 || x >= kX || y >= kY || z >= kZ) { out = true; continue; }
        if (full[cell(x, y, z)] || seen[cell(x, y, z)]) continue;
        const Spot p = place(x, y, z);
        if (p.z > 10) continue;
        seen[cell(x, y, z)] = 1;
        if (!out && room_at(at(p)) < 0) out = true, std::printf("out at %.1f %.1f %.1f\\n", p.x, p.y, p.z);
        for (int i = 0; i < kThingCount; ++i) closest[i] = std::min(closest[i], distance(p, kThings[i].at));
        for (const auto& [dx, dy, dz] : {Cell{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) next.push_back({x + dx, y + dy, z + dz});
    }
    check(!out, "there is a hole in a wall");
    for (int i = 0; i < int(std::size(kRooms)); ++i) {
        // Its middle, or just above for what has something in it.
        bool reached = false;
        for (const float up : {0.0f, 1.5f}) { const auto c = near({kRooms[i].middle.x, kRooms[i].middle.y + up, kRooms[i].middle.z}); reached = reached || seen[cell(c.x, c.y, c.z)]; }
        check(reached, "a room cannot be reached:", i);
    }
    for (int i = 0; i < kThingCount; ++i) {
        check(closest[i] < kUseDistance - 0.4f, "a thing is out of reach:", i);
        check(indoors(at(kThings[i].at)), "a thing is outside:", i);
    }
    for (const auto& breaker : kBreakers) check(room_at(at(breaker)) < 0, "a breaker is inside");
    for (const auto& port : kPorts) check(indoors(at({port.x, port.y, port.z - 1})) && std::any_of(solids().begin(), solids().end(), [&](const Box& b) { return gap(port, b) < 0.05f; }), "a port is not at a wall");
    check(room_at(at(kCapsule)) == kHangar && room_at(at(kArrival)) == kHangar, "the hangar moved");
    check(room_at(at({0, 0, 30})) < 0 && !indoors(at(kArrival)), "outside counts as inside");
    std::printf("%s%d solids\\n", failed ? "" : "ok    the station: every room and thing can be reached, and there are no holes; ", int(solids().size()));
    return failed ? 1 : 0;
}` });
  execFileSync(join(folder, "station"), { stdio: "inherit" });
} catch {
  process.exitCode = 1;
} finally {
  rmSync(folder, { recursive: true, force: true });
}
