#include "terrain.h"

#include "jobs.h"

#include <world.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>

namespace {

constexpr int kCells = 64, kSide = kCells + 1;    // of one piece
constexpr float kSmallest = 32;                    // metres
constexpr int kLevels = 10;                        // the largest is 16 km
constexpr float kHalf = kSmallest * (1 << (kLevels - 1)) / 2;
constexpr int kVertices = kSide * kSide + 4 * kSide;  // with a skirt that hides gaps between levels

struct Vertex {
    float height, coarse;     // coarse: as the next larger piece has it
    std::int8_t slope_x, slope_z;
    std::int8_t bright, unused = 0;
};

float size_of(int level) { return kSmallest * static_cast<float>(1 << level); }

std::uint64_t key_of(int level, int x, int z) {
    return static_cast<std::uint64_t>(level) << 40 | static_cast<std::uint64_t>(x) << 20 | static_cast<std::uint64_t>(z);
}

struct Built {
    std::uint64_t key;
    std::vector<Vertex> vertices;
    float low, high;
};

Built build(int level, int px, int pz) {
    const float size = size_of(level), step = size / kCells;
    const float x0 = -kHalf + static_cast<float>(px) * size, z0 = -kHalf + static_cast<float>(pz) * size;
    static thread_local std::vector<world::Ground> samples;
    constexpr int kWide = kSide + 2;
    samples.resize(kWide * kWide);
    for (int j = 0; j < kWide; ++j)
        for (int i = 0; i < kWide; ++i)
            samples[j * kWide + i] = world::ground(x0 + static_cast<float>(i - 1) * step, z0 + static_cast<float>(j - 1) * step, step);
    const auto at = [&](int i, int j) -> const world::Ground& { return samples[(j + 1) * kWide + i + 1]; };

    Built out{key_of(level, px, pz), std::vector<Vertex>(kVertices), 1e9f, -1e9f};
    for (int j = 0; j < kSide; ++j) {
        for (int i = 0; i < kSide; ++i) {
            Vertex& v = out.vertices[j * kSide + i];
            v.height = at(i, j).height;
            const int oi = i & 1, oj = j & 1;
            v.coarse = !oi && !oj ? v.height : (at(i - oi, j - oj).height + at(i + oi, j + oj).height) / 2;
            const Vec3 n = normalize({at(i - 1, j).height - at(i + 1, j).height, 2 * step, at(i, j - 1).height - at(i, j + 1).height});
            v.slope_x = static_cast<std::int8_t>(std::lround(n.x * 127));
            v.slope_z = static_cast<std::int8_t>(std::lround(n.z * 127));
            v.bright = static_cast<std::int8_t>(std::lround(std::clamp(at(i, j).bright, -1.0f, 1.0f) * 63 + 63));
            out.low = std::min(out.low, v.height);
            out.high = std::max(out.high, v.height);
        }
    }
    for (int k = 0; k < kSide; ++k) {
        const int base = kSide * kSide;
        out.vertices[base + k] = out.vertices[k];
        out.vertices[base + kSide + k] = out.vertices[kCells * kSide + k];
        out.vertices[base + 2 * kSide + k] = out.vertices[k * kSide];
        out.vertices[base + 3 * kSide + k] = out.vertices[k * kSide + kCells];
    }
    out.low -= step * 3;
    return out;
}

std::uint16_t half_float(float value) {  // enough for heights
    union { float f; std::uint32_t u; } bits{value};
    const std::uint32_t sign = bits.u >> 16 & 0x8000;
    const int exponent = static_cast<int>(bits.u >> 23 & 255) - 112;
    if (exponent <= 0) return static_cast<std::uint16_t>(sign);
    return static_cast<std::uint16_t>(sign | exponent << 10 | (bits.u >> 13 & 0x3FF));
}

}  // namespace

struct Terrain::Piece {
    int level, x, z;
    GLuint buffer = 0, array = 0;
    float low = 0, high = 0;
    unsigned used = 0;
    bool asked = false;
    Vec3 corner() const { return {-kHalf + static_cast<float>(x) * size_of(level), 0, -kHalf + static_cast<float>(z) * size_of(level)}; }
};

// The sun moves in this many steps a day, and what lies between two is mixed from both.
constexpr int kSunSteps = 300;

struct Terrain::Shared {
    struct Want {
        int level, x, z;
        float urgency;
    };
    std::mutex mutex;
    std::vector<Want> wanted;
    std::vector<Built> built;

    int map = 0;
    std::vector<float> heights, bright;
    std::vector<std::uint16_t> reach;
    std::vector<std::uint8_t> relief;
    std::atomic<int> rows{0};
    std::atomic<bool> maps_done{false};
    std::atomic<int> reach_done{-1};  // the step that `reach` is for

    void shade(int step);
};

// Shadows reach away from the sun, one line of places at a time: at each place, how high up is
// it still dark because of what is further along?
void Terrain::Shared::shade(int step) {
    const auto sun = world::sun(static_cast<float>(step) / kSunSteps);
    const int n = map;
    const float texel = kMapSize / static_cast<float>(n);
    const bool by_x = std::abs(sun.x) >= std::abs(sun.z);
    const float main = by_x ? sun.x : sun.z, flat = std::hypot(sun.x, sun.z);
    const float shift = (by_x ? sun.z : sun.x) / std::abs(main), drop = std::max(sun.y, 0.02f) / flat * (flat / std::abs(main)) * texel;
    const int to_sun = main > 0 ? 1 : -1;
    const auto place = [&](int along, int across) { return static_cast<std::size_t>(by_x ? across * n + along : along * n + across); };
    std::vector<float> top(static_cast<std::size_t>(n)), before(static_cast<std::size_t>(n));
    reach.resize(heights.size());
    for (int k = 0; k < n; ++k) {
        const int i = to_sun > 0 ? n - 1 - k : k;
        std::swap(top, before);
        for (int j = 0; j < n; ++j) {
            float dark = -1000;
            if (k) {
                const float from = std::clamp(static_cast<float>(j) + shift, 0.0f, static_cast<float>(n - 1));
                const int a = static_cast<int>(from), b = std::min(a + 1, n - 1);
                dark = mix(before[static_cast<std::size_t>(a)], before[static_cast<std::size_t>(b)], from - static_cast<float>(a)) - drop;
            }
            reach[place(i, j)] = half_float(dark);
            top[static_cast<std::size_t>(j)] = std::max(heights[place(i, j)], dark);
        }
    }
    reach_done = step;
}

Terrain::Terrain() : shared_(std::make_shared<Shared>()) {
    // Two bytes of position and one that says whether it is on the skirt.
    std::vector<std::array<std::uint8_t, 4>> grid;
    for (int j = 0; j < kSide; ++j)
        for (int i = 0; i < kSide; ++i) grid.push_back({static_cast<std::uint8_t>(i), 0, static_cast<std::uint8_t>(j), 0});
    for (const auto edge : {0, 1, 2, 3})
        for (int k = 0; k < kSide; ++k) {
            const auto a = static_cast<std::uint8_t>(k), b = static_cast<std::uint8_t>(edge % 2 ? kCells : 0);
            grid.push_back(edge < 2 ? std::array<std::uint8_t, 4>{a, 1, b, 0} : std::array<std::uint8_t, 4>{b, 1, a, 0});
        }
    grid_ = make_buffer(GL_ARRAY_BUFFER, grid.data(), static_cast<GLsizeiptr>(grid.size() * 4));

    std::vector<std::uint16_t> indices;
    const auto quad = [&](int a, int b, int c, int d) {
        for (const int v : {a, b, c, c, b, d}) indices.push_back(static_cast<std::uint16_t>(v));
    };
    for (int j = 0; j < kCells; ++j)
        for (int i = 0; i < kCells; ++i) quad(j * kSide + i, (j + 1) * kSide + i, j * kSide + i + 1, (j + 1) * kSide + i + 1);
    const int skirt = kSide * kSide;
    for (int k = 0; k < kCells; ++k) {
        quad(k, k + 1, skirt + k, skirt + k + 1);
        quad(kCells * kSide + k, skirt + kSide + k, kCells * kSide + k + 1, skirt + kSide + k + 1);
        quad(k * kSide, skirt + 2 * kSide + k, (k + 1) * kSide, skirt + 2 * kSide + k + 1);
        quad(k * kSide + kCells, (k + 1) * kSide + kCells, skirt + 3 * kSide + k, skirt + 3 * kSide + k + 1);
    }
    index_count_ = static_cast<GLsizei>(indices.size());
    glBindVertexArray(0);
    indices_ = make_buffer(GL_ELEMENT_ARRAY_BUFFER, indices.data(), static_cast<GLsizeiptr>(indices.size() * 2));

    // The map of heights, a few rows at a time, then what follows from it.
    Shared& s = *shared_;
    s.map = jobs::threads() ? 1024 : 512;
    const auto cells = static_cast<std::size_t>(s.map) * static_cast<std::size_t>(s.map);
    s.heights.resize(cells);
    s.bright.resize(cells);
    constexpr int kRows = 16;
    for (int row = 0; row < s.map; row += kRows) {
        jobs::add([shared = shared_, row] {
            Shared& s = *shared;
            const float texel = kMapSize / static_cast<float>(s.map);
            for (int j = row; j < row + kRows; ++j)
                for (int i = 0; i < s.map; ++i) {
                    const auto g = world::ground((static_cast<float>(i) + 0.5f) * texel - kMapSize / 2, (static_cast<float>(j) + 0.5f) * texel - kMapSize / 2, texel);
                    s.heights[j * s.map + i] = g.height;
                    s.bright[j * s.map + i] = g.bright;
                }
            if (s.rows.fetch_add(kRows) + kRows < s.map) return;

            // The last one done goes on.
            const int n = s.map;
            s.relief.resize(s.heights.size() * 4);
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const auto h = [&](int x, int z) { return s.heights[std::clamp(z, 0, n - 1) * n + std::clamp(x, 0, n - 1)]; };
                    const Vec3 normal = normalize({h(i - 1, j) - h(i + 1, j), 2 * texel, h(i, j - 1) - h(i, j + 1)});
                    const float light = std::max(0.0f, dot(normal, normalize({0.6f, 0.62f, 0.35f})));
                    const float tone = (0.62f + 0.16f * s.bright[j * n + i]) * light * 1.25f;
                    const float x = (static_cast<float>(i) + 0.5f) * texel - kMapSize / 2, z = (static_cast<float>(j) + 0.5f) * texel - kMapSize / 2;
                    const float inside = 1 - 0.7f * world::smooth(world::kRadius, world::kRadius + 250, std::hypot(x, z));
                    const float v = std::clamp(tone * inside, 0.0f, 1.0f) * 255;
                    auto* p = &s.relief[static_cast<std::size_t>(j * n + i) * 4];
                    p[0] = static_cast<std::uint8_t>(v * 0.93f), p[1] = static_cast<std::uint8_t>(v * 0.96f), p[2] = static_cast<std::uint8_t>(v), p[3] = 255;
                }
            s.maps_done = true;
        });
    }
}

Terrain::~Terrain() = default;

const std::vector<std::uint8_t>& Terrain::relief() const { return shared_->relief; }
int Terrain::relief_size() const { return shared_->map; }
bool Terrain::ready() const { return far_shadow_[0] && missing_ == 0; }
float Terrain::loaded() const {
    const float maps = static_cast<float>(shared_->rows) / static_cast<float>(shared_->map);
    return 0.5f * std::min(maps, 1.0f) + 0.5f * static_cast<float>(pieces_.size()) / static_cast<float>(pieces_.size() + missing_);
}

Terrain::Piece* Terrain::find(int level, int x, int z) {
    auto& slot = pieces_[key_of(level, x, z)];
    if (!slot) slot = std::make_unique<Piece>(Piece{level, x, z});
    slot->used = frame_;
    if (slot->array) return slot.get();
    ++missing_;
    const float half = size_of(level) / 2;
    const Vec3 c = slot->corner();
    const float away = std::hypot(c.x + half - camera_.x, c.z + half - camera_.z);
    std::lock_guard lock(shared_->mutex);
    if (!slot->asked) {
        slot->asked = true;
        shared_->wanted.push_back({level, x, z, 0});
        jobs::add([shared = shared_] {
            std::unique_lock lock(shared->mutex);
            if (shared->wanted.empty()) return;
            const auto next = std::max_element(shared->wanted.begin(), shared->wanted.end(), [](const auto& a, const auto& b) { return a.urgency < b.urgency; });
            const auto want = *next;
            shared->wanted.erase(next);
            lock.unlock();
            auto built = build(want.level, want.x, want.z);
            lock.lock();
            shared->built.push_back(std::move(built));
        });
    }
    for (auto& want : shared_->wanted)
        if (want.level == level && want.x == x && want.z == z) want.urgency = half * 2 / std::max(away, 1.0f);
    return slot.get();
}

void Terrain::choose(int level, int x, int z) {
    const Piece* piece = find(level, x, z);
    if (!piece->array) return;
    const float size = size_of(level);
    const Vec3 c = piece->corner();
    const float dx = std::max({c.x - camera_.x, 0.0f, camera_.x - c.x - size}), dz = std::max({c.z - camera_.z, 0.0f, camera_.z - c.z - size});
    const float dy = std::max({piece->low - camera_.y, 0.0f, camera_.y - piece->high});
    if (level > 0 && dx * dx + dy * dy + dz * dz < size * size * split_ * split_) {
        bool all = true;
        for (int k = 0; k < 4; ++k) all &= find(level - 1, x * 2 + (k & 1), z * 2 + (k >> 1))->array != 0;
        if (all) {
            for (int k = 0; k < 4; ++k) choose(level - 1, x * 2 + (k & 1), z * 2 + (k >> 1));
            return;
        }
    }
    chosen_.push_back(piece);
}

void Terrain::follow_sun(float time) {
    Shared& s = *shared_;
    if (!s.maps_done) return;
    const float steps = time * kSunSteps;
    const int want = static_cast<int>(steps) % kSunSteps, after = (want + 1) % kSunSteps;
    if (const int done = s.reach_done; done >= 0) {
        // In place of the one that is no longer needed.
        const std::size_t to = shows_[0] == (done == want ? after : want) ? 1 : 0;
        if (!far_shadow_[to]) far_shadow_[to] = make_texture(GL_R16F, s.map, s.map, GL_RED, GL_HALF_FLOAT, s.reach.data(), GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE);
        else glBindTexture(GL_TEXTURE_2D, far_shadow_[to]), glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s.map, s.map, GL_RED, GL_HALF_FLOAT, s.reach.data());
        shows_[to] = done;
        s.reach_done = -1, shading_ = false;
    }
    const auto find = [&](int step) { return shows_[0] == step ? 0 : shows_[1] == step ? 1 : -1; };
    const int a = find(want), b = find(after);
    if (a >= 0) now_ = static_cast<std::size_t>(a), next_ = b >= 0 ? static_cast<std::size_t>(b) : now_, between_ = b >= 0 ? steps - std::floor(steps) : 0;
    if (shading_ || (a >= 0 && b >= 0)) return;
    shading_ = true;
    jobs::add([shared = shared_, step = a < 0 ? want : after] { shared->shade(step); });
}

void Terrain::update(Vec3 camera, float quality) {
    ++frame_;
    camera_ = camera;
    split_ = quality;
    jobs::run_for(ready() ? 6 : 30);

    std::vector<Built> built;
    {
        std::lock_guard lock(shared_->mutex);
        // Not too many in one frame, or sending them to the graphics card would show.
        const std::size_t take = std::min<std::size_t>(shared_->built.size(), ready() ? 6 : 40);
        built.assign(std::make_move_iterator(shared_->built.begin()), std::make_move_iterator(shared_->built.begin() + static_cast<std::ptrdiff_t>(take)));
        shared_->built.erase(shared_->built.begin(), shared_->built.begin() + static_cast<std::ptrdiff_t>(take));
    }
    for (const auto& b : built) {
        const auto it = pieces_.find(b.key);
        if (it == pieces_.end()) continue;
        Piece& p = *it->second;
        p.low = b.low, p.high = b.high;
        glGenVertexArrays(1, &p.array);
        glBindVertexArray(p.array);
        glBindBuffer(GL_ARRAY_BUFFER, grid_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_UNSIGNED_BYTE, GL_FALSE, 4, nullptr);
        p.buffer = make_buffer(GL_ARRAY_BUFFER, b.vertices.data(), static_cast<GLsizeiptr>(b.vertices.size() * sizeof(Vertex)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<const void*>(offsetof(Vertex, slope_x)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_);
        glBindVertexArray(0);
    }

    chosen_.clear();
    missing_ = 0;
    choose(kLevels - 1, 0, 0);

    // Forget what has not been used for a while.
    constexpr std::size_t kKeep = 700;
    if (pieces_.size() > kKeep && frame_ % 60 == 0) {
        for (auto it = pieces_.begin(); it != pieces_.end();) {
            Piece& p = *it->second;
            if (p.array && frame_ - p.used > 300) {
                glDeleteBuffers(1, &p.buffer);
                glDeleteVertexArrays(1, &p.array);
                it = pieces_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

void Terrain::draw(const Program& program, const Frustum& frustum, Vec3 camera, bool nearest, float bend) const {
    const GLint origin = program.at("origin"), morph = program.at("morph"), spacing = program.at("spacing");
    for (const Piece* p : chosen_) {
        const float size = size_of(p->level);
        const Vec3 corner = p->corner() - camera;
        const float middle = (p->low + p->high) / 2, tall = (p->high - p->low) / 2;
        Vec3 center{corner.x + size / 2, middle - camera.y, corner.z + size / 2};
        const float away = std::hypot(center.x, center.z);
        center.y -= bend * away * away;
        if (!frustum.sees(center, std::sqrt(size * size / 2 + tall * tall) + bend * size * (size + 2 * away), nearest)) continue;
        glBindVertexArray(p->array);
        glUniform3f(origin, corner.x, corner.y, corner.z);
        const float end = p->level == kLevels - 1 ? 1e9f : size * 2 * split_;
        glUniform2f(morph, end * 0.7f, end * 0.98f);
        glUniform1f(spacing, size / kCells);
        glDrawElements(GL_TRIANGLES, index_count_, GL_UNSIGNED_SHORT, nullptr);
    }
    glBindVertexArray(0);
}
