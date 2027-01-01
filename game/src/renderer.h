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

// The helmet around a player who looks out of their own eyes, and how they feel. Each from 0 to 1.
struct Glass {
    float faint = 0, visor = 0, fog = 0, cracks = 0;
};

// Draws a frame: shadows, ground, things, sky, then glow and exposure. Everything is given
// in world coordinates.
class Renderer {
public:
    explicit Renderer(bool light);  // light: for phones

    // Towards the sun, which is under the horizon at night.
    void set_sun(Vec3 sun) { sun_ = sun; }
    float sunny() const;    // how much of it shines where the camera is
    float night() const { return 1 - sunny(); }
    Vec3 earth() const;     // towards it
    float ambient() const;  // what light there is besides

    void begin(Vec3 eye, Vec3 ahead, float zoom, float roll = 0);
    void add(model::Id id, const Mat4& place, Vec3 tint = {1, 1, 1}, float glow = 1);
    // Something the player does not see, but whose shadow they do, such as their own head.
    void add_shadow(model::Id id, const Mat4& place);
    // In the player's hands: x to the right, y up and z towards them. Never goes into a wall.
    void add_held(model::Id id, const Mat4& place, Vec3 tint = {1, 1, 1}, float glow = 1);
    // The screen on their wrist, this wide and high from its middle, and the picture on it.
    void add_screen(const Mat4& place, float width, float height);
    GLuint screen_picture() const { return screen_picture_; }
    void add(const Lamp& lamp) { lamps_.push_back(lamp); }
    void add(const Beam& beam) { beams_.push_back(beam); }
    void add(const Puff& puff);
    void add(const Mark& mark);
    void end(const Terrain& terrain, float dt, double time, const Glass& glass);

    // Where a place is on the canvas, from 0 to 1. False if it is behind the camera.
    bool on_screen(Vec3 world, float& x, float& y) const;
    Vec3 eye() const { return eye_; }
    bool underground() const;
    void set_scale(float scale) { scale_ = scale; }
    // 0 is fast, 1 balanced, 2 best, 3 realistic: how sharp the picture is, its shadows, edges and glow.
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
        std::vector<Instance> wanted, shadows, held;
    };
    void resize();
    void draw_things(const Frustum& frustum, bool nearest, float smallest);
    void draw_batch(Mesh& mesh, const std::vector<Instance>& which);
    void draw_held();
    void draw_corners();
    void draw_shadows(const Terrain& terrain);
    void set_light(const Program& program) const;
    void update_tracks();
    void stamp(const Mark* marks, std::size_t count, bool everywhere);
    void draw_puffs(float dt);
    void finish(float dt, double time, const Glass& glass);
    bool real() const { return quality_ == 3; }

    const bool light_;
    bool hdr_ = false;
    int largest_ = 4096;  // that the graphics card can draw on, in pixels
    int width_ = 0, height_ = 0, quality_ = -1, cascades_used_ = 3;
    Vec3 shadow_ends_;
    float bend_ = 0, far_mix_ = 0;
    float scale_ = 1, dpr_ = 1;
    Vec3 eye_, ahead_, right_, up_, sun_, earth_;
    float zoom_ = 1;
    Mat4 view_, held_view_;
    bool screen_on_ = false;
    Mat4 screen_;
    std::array<Mat4, 3> cascades_;
    std::array<float, 3> texels_{}, deep_{};

    std::array<Mesh, model::count> meshes_;
    std::vector<Instance> visible_;
    std::vector<Lamp> lamps_;
    std::vector<Beam> beams_;
    std::vector<Puff> puffs_;

    // The second of each is for the realistic picture, and made when that is first wanted.
    std::array<Program, 2> ground_, thing_, final_;
    Program corner_, smooth_, exposure_, screen_pass_;
    Program ground_shadow_, thing_shadow_, sky_, star_, beam_, puff_, stamp_, down_, up_pass_;
    GLuint empty_ = 0, stars_ = 0, puff_array_ = 0, puff_buffer_ = 0, stamp_array_ = 0, stamp_buffer_ = 0;
    GLuint detail_ = 0, shadow_map_ = 0, shadow_frame_ = 0, tracks_ = 0, tracks_frame_ = 0;
    GLuint sharp_frame_ = 0, sharp_color_ = 0, sharp_depth_ = 0, scene_ = 0, scene_frame_ = 0;
    GLuint depth_ = 0, depth_frame_ = 0, plain_ = 0, exposure_texture_ = 0, exposure_frame_ = 0, screen_picture_ = 0;
    std::array<GLuint, 2> corners_{}, corners_frame_{};
    bool exposed_ = false;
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
