#pragma once

#include "gl.h"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

// The ground, from under your feet to the mountains 8 km away: square pieces, each split in
// four as you come near. They are worked out on the other processor cores.
class Terrain {
public:
    static constexpr float kMapSize = 8192;  // metres covered by the maps below

    Terrain();
    ~Terrain();

    // Picks the pieces for this frame and asks for missing ones.
    void update(Vec3 camera, float quality);
    // Where the shadows of hills reach at this time of day, from 0 to 1. Worked out a little ahead.
    void follow_sun(float time);
    // Draws them with the program in use, which needs `origin`, `morph` and `spacing`.
    void draw(const Program& program, const Frustum& frustum, Vec3 camera, bool nearest = true, float bend = 0) const;

    bool ready() const;         // enough is there to show
    float loaded() const;       // 0 to 1
    // From the one to the other, `between` of the way.
    GLuint far_shadow() const { return far_shadow_[now_]; }
    GLuint next_far_shadow() const { return far_shadow_[next_]; }
    float between() const { return between_; }
    // A drawing of the whole world from above, once ready.
    const std::vector<std::uint8_t>& relief() const;
    int relief_size() const;

private:
    struct Piece;
    struct Shared;
    using Key = std::uint64_t;

    Piece* find(int level, int x, int z);
    void choose(int level, int x, int z);

    std::shared_ptr<Shared> shared_;
    std::unordered_map<Key, std::unique_ptr<Piece>> pieces_;
    std::vector<const Piece*> chosen_;
    Vec3 camera_;
    float split_ = 2;
    unsigned frame_ = 0;
    std::size_t missing_ = 1;
    GLuint grid_ = 0, indices_ = 0;
    std::array<GLuint, 2> far_shadow_{};
    std::array<int, 2> shows_{-1, -1};  // which step of the sun
    std::size_t now_ = 0, next_ = 0;
    float between_ = 0;
    bool shading_ = false;
    GLsizei index_count_ = 0;
};
