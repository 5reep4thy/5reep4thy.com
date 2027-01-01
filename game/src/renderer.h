#pragma once

#include "gl.h"
#include "models.h"
#include "terrain.h"

#include <array>
#include <vector>

struct Lamp {
    Vec3 at, to;
    float cone = 0.9f, power = 1;  // the cosine of its half angle; -2, with no `to`, shines all round
    Vec3 color{1, 0.93f, 0.8f};
};
struct Beam {
    Vec3 at;
    float width = 1, height = 100;
    Vec3 color;
    float power = 1;
};
struct Puff {
    Vec3 at, speed;
    float size = 0.1f, grow = 0, life = 1;
    Vec3 color;
    float alpha = 0.5f, age = 0;
    bool falls = true;
};
struct Mark {
    float x, z, yaw, length;  // length: half of it, for wheels
    float wheel;              // 0 is a boot
};

// Draws a frame: shadows, ground, things, sky, then glow and exposure. Everything is given
// in world coordinates.
class Renderer {
public:
    explicit Renderer(bool light);  // light: for phones

    void begin(Vec3 eye, Vec3 ahead, float zoom);
    void add(model::Id id, const Mat4& place, Vec3 tint = {1, 1, 1}, float glow = 1);
    void add(const Lamp& lamp) { lamps_.push_back(lamp); }
    void add(const Beam& beam) { beams_.push_back(beam); }
    void add(const Puff& puff);
    void add(const Mark& mark);
    void end(const Terrain& terrain, float dt, double time, float faint);

    // Where a place is on the canvas, from 0 to 1. False if it is behind the camera.
    bool on_screen(Vec3 world, float& x, float& y) const;
    Vec3 eye() const { return eye_; }
    bool underground() const;
    void set_scale(float scale) { scale_ = scale; }
    // 0 is fast, 1 balanced, 2 best: how sharp the picture is, its shadows, edges and glow.
    void set_quality(int level);
    int width() const { return width_; }
    int height() const { return height_; }

private:
    struct Instance {
        float rows[12];
        float tint[4];
    };
    struct Mesh {
        GLuint array = 0, instances = 0;
        GLsizei count = 0;
        float radius = 0;
        std::vector<Instance> wanted;
    };
    void resize();
    void draw_things(const Frustum& frustum, bool nearest, float smallest);
    void draw_shadows(const Terrain& terrain);
    void set_light(const Program& program) const;
    void update_tracks();
    void stamp(const Mark* marks, std::size_t count, bool everywhere);
    void draw_puffs(float dt);
    void finish(double time, float faint);

    const bool light_;
    bool hdr_ = false;
    int width_ = 0, height_ = 0, quality_ = -1, cascades_used_ = 3;
    Vec3 shadow_ends_;
    float bend_ = 0;
    float scale_ = 1, dpr_ = 1;
    Vec3 eye_, ahead_, right_, up_, sun_, earth_;
    float zoom_ = 1;
    Mat4 view_;
    std::array<Mat4, 3> cascades_;
    std::array<float, 3> texels_{};

    std::array<Mesh, model::count> meshes_;
    std::vector<Instance> visible_;
    std::vector<Lamp> lamps_;
    std::vector<Beam> beams_;
    std::vector<Puff> puffs_;

    Program ground_, ground_shadow_, thing_, thing_shadow_, sky_, star_, beam_, puff_, stamp_, down_, up_pass_, final_;
    GLuint empty_ = 0, stars_ = 0, puff_array_ = 0, puff_buffer_ = 0, stamp_array_ = 0, stamp_buffer_ = 0;
    GLuint detail_ = 0, shadow_map_ = 0, shadow_frame_ = 0, tracks_ = 0, tracks_frame_ = 0;
    GLuint sharp_frame_ = 0, sharp_color_ = 0, sharp_depth_ = 0, scene_ = 0, scene_frame_ = 0;
    struct Level {
        GLuint texture = 0, frame = 0;
        int width = 0, height = 0;
    };
    std::array<Level, 5> bloom_;
    int shadow_size_, track_size_;

    static constexpr int kTrackCells = 12;
    static constexpr float kTrackCell = 4;
    std::array<std::pair<int, int>, kTrackCells * kTrackCells> cells_;
    std::vector<Mark> marks_, fresh_;  // marks_ goes round once full
    std::size_t next_mark_ = 0;
    float track_x_ = 0, track_z_ = 0;
};
