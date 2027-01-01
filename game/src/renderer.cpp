#include "renderer.h"

#include "shaders.h"

#include <cave.h>
#include <world.h>

#include <emscripten/html5.h>

#include <cstddef>
#include <string>

namespace {

constexpr std::size_t kMaxPuffs = 3000, kMaxMarks = 24000;
struct Quality {
    float sharpness, most;  // pixels per point: this much of what the screen has, and at most
    int samples, shadow_size, cascades;
    Vec3 shadow_ends;       // the same again for those not used
    bool glow;
};
constexpr Quality kQualities[] = {{0.7f, 1, 0, 1024, 1, {45, 45, 45}, false}, {0.9f, 1.5f, 2, 1024, 2, {18, 90, 90}, true}, {1, 2, 4, 2048, 3, {14, 60, 240}, true}};

std::string with_light(const char* fragment) { return std::string(shaders::kLight) + fragment; }

// A tile of moon dust that repeats: slope in red and green, height in blue, tone in alpha.
std::vector<std::uint8_t> dust_tile(int n) {
    std::vector<float> h(static_cast<std::size_t>(n) * n);
    const auto wrap = [n](int v) { return ((v % n) + n) % n; };
    for (int octave = 0; octave < 6; ++octave) {
        const int cells = 6 << octave;
        const float weight = 0.5f * std::pow(0.6f, static_cast<float>(octave));
        const auto corner = [&](int x, int y) { return world::unit(world::hash(x % cells, y % cells, 500 + static_cast<unsigned>(octave))) - 0.5f; };
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float fx = static_cast<float>(x) * static_cast<float>(cells) / static_cast<float>(n), fy = static_cast<float>(y) * static_cast<float>(cells) / static_cast<float>(n);
                const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
                const float u = world::smooth(0, 1, fx - static_cast<float>(ix)), v = world::smooth(0, 1, fy - static_cast<float>(iy));
                h[y * n + x] += weight * mix(mix(corner(ix, iy), corner(ix + 1, iy), u), mix(corner(ix, iy + 1), corner(ix + 1, iy + 1), u), v);
            }
    }
    for (int k = 0; k < 420; ++k) {  // tiny craters, and the odd pebble
        const auto r = [k](int i) { return world::unit(world::hash(k, i, 600)); };
        const bool pebble = k % 3 == 0;
        const float radius = static_cast<float>(n) / 512 * (pebble ? 1.5f + 3 * r(3) * r(3) : 3 + 26 * std::pow(r(3), 5.0f));
        const float cx = r(1) * static_cast<float>(n), cy = r(2) * static_cast<float>(n);
        const int reach = static_cast<int>(radius * 1.7f) + 1;
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach; x <= reach; ++x) {
                const float px = std::floor(cx) + static_cast<float>(x), py = std::floor(cy) + static_cast<float>(y);
                const float d = std::hypot(px - cx, py - cy) / radius;
                float add = 0;
                if (pebble) add = d < 1 ? 0.02f * radius * std::sqrt(1 - d * d) : 0;
                else if (d < 1) add = 0.018f * radius * (d * d - 1) + 0.0045f * radius;
                else if (d < 1.7f) add = 0.0045f * radius * (1.7f - d) / 0.7f;
                h[wrap(static_cast<int>(py)) * n + wrap(static_cast<int>(px))] += add;
            }
    }
    std::vector<std::uint8_t> out(h.size() * 4);
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
    const float steep = 2.6f * static_cast<float>(n) / 512;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const auto at = [&](int i, int j) { return h[wrap(j) * n + wrap(i)]; };
            auto* p = &out[static_cast<std::size_t>(y * n + x) * 4];
            p[0] = byte(0.5f + (at(x - 1, y) - at(x + 1, y)) * steep);
            p[1] = byte(0.5f + (at(x, y - 1) - at(x, y + 1)) * steep);
            p[2] = byte(0.5f + at(x, y) * 0.6f);
            p[3] = byte(0.5f + at(x, y) * 0.5f + (world::unit(world::hash(x, y, 9)) - 0.5f) * 0.25f);
        }
    return out;
}

GLuint framebuffer(GLuint texture) {
    GLuint id = 0;
    glGenFramebuffers(1, &id);
    glBindFramebuffer(GL_FRAMEBUFFER, id);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    return id;
}

void bind(int unit, GLenum target, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glBindTexture(target, texture);
}

}  // namespace

Renderer::Renderer(bool light) : light_(light), shadow_size_(0), track_size_(light ? 1024 : 2048) {
    EmscriptenWebGLContextAttributes attributes;
    emscripten_webgl_init_context_attributes(&attributes);
    attributes.majorVersion = 2;
    attributes.alpha = attributes.depth = attributes.stencil = attributes.antialias = false;
    attributes.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
    const auto context = emscripten_webgl_create_context("#game", &attributes);
    if (context <= 0) fail("This browser cannot draw the game, which needs WebGL 2. Try a current version of Chrome, Firefox, Safari or Edge, with graphics acceleration on.");
    emscripten_webgl_make_context_current(context);
    hdr_ = emscripten_webgl_enable_extension(context, "EXT_color_buffer_float") || emscripten_webgl_enable_extension(context, "EXT_color_buffer_half_float");
    const bool sharp = emscripten_webgl_enable_extension(context, "EXT_texture_filter_anisotropic");

    sun_ = {std::cos(world::kSunElevation) * std::cos(world::kSunAzimuth), std::sin(world::kSunElevation), std::cos(world::kSunElevation) * std::sin(world::kSunAzimuth)};
    earth_ = normalize({-0.42f, 0.42f, -0.8f});

    ground_ = Program(shaders::kTerrainVertex, with_light(shaders::kTerrainFragment).c_str());
    ground_shadow_ = Program(shaders::kTerrainVertex, shaders::kNothing);
    thing_ = Program(shaders::kThingVertex, with_light(shaders::kThingFragment).c_str());
    thing_shadow_ = Program(shaders::kThingVertex, shaders::kNothing);
    sky_ = Program(shaders::kSkyVertex, shaders::kSkyFragment);
    star_ = Program(shaders::kStarVertex, shaders::kStarFragment);
    beam_ = Program(shaders::kBeamVertex, shaders::kBeamFragment);
    puff_ = Program(shaders::kPuffVertex, shaders::kPuffFragment);
    stamp_ = Program(shaders::kStampVertex, shaders::kStampFragment);
    down_ = Program(shaders::kSkyVertex, shaders::kDownFragment);
    up_pass_ = Program(shaders::kSkyVertex, shaders::kUpFragment);
    final_ = Program(shaders::kSkyVertex, shaders::kFinalFragment);
    glGenVertexArrays(1, &empty_);

    for (int id = 0; id < model::count; ++id) {
        const Shape shape = model::build(static_cast<model::Id>(id));
        Mesh& mesh = meshes_[id];
        mesh.count = static_cast<GLsizei>(shape.indices.size());
        for (const auto& v : shape.vertices) mesh.radius = std::max(mesh.radius, std::hypot(v.x, v.y, v.z));
        glGenVertexArrays(1, &mesh.array);
        glBindVertexArray(mesh.array);
        make_buffer(GL_ARRAY_BUFFER, shape.vertices.data(), static_cast<GLsizeiptr>(shape.vertices.size() * sizeof(MeshVertex)));
        const auto field = [](GLuint at, GLint size, GLenum type, GLboolean normal, GLsizei stride, std::size_t offset) {
            glEnableVertexAttribArray(at);
            glVertexAttribPointer(at, size, type, normal, stride, reinterpret_cast<const void*>(offset));
        };
        field(0, 3, GL_FLOAT, GL_FALSE, sizeof(MeshVertex), 0);
        field(1, 3, GL_BYTE, GL_TRUE, sizeof(MeshVertex), offsetof(MeshVertex, nx));
        field(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(MeshVertex), offsetof(MeshVertex, r));
        field(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(MeshVertex), offsetof(MeshVertex, metal));
        make_buffer(GL_ELEMENT_ARRAY_BUFFER, shape.indices.data(), static_cast<GLsizeiptr>(shape.indices.size() * 4));
        mesh.instances = make_buffer(GL_ARRAY_BUFFER, nullptr, 0, GL_DYNAMIC_DRAW);
        for (GLuint k = 0; k < 4; ++k) {
            field(4 + k, 4, GL_FLOAT, GL_FALSE, sizeof(Instance), k * 16);
            glVertexAttribDivisor(4 + k, 1);
        }
    }
    glBindVertexArray(0);

    const int tile = light ? 256 : 512;
    detail_ = make_texture(GL_RGBA8, tile, tile, GL_RGBA, GL_UNSIGNED_BYTE, dust_tile(tile).data(), GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, GL_REPEAT);
    glGenerateMipmap(GL_TEXTURE_2D);
    if (sharp) glTexParameterf(GL_TEXTURE_2D, 0x84FE /* TEXTURE_MAX_ANISOTROPY_EXT */, light ? 2 : 8);

    glGenFramebuffers(1, &shadow_frame_);
    set_quality(light ? 1 : 2);

    tracks_ = make_texture(GL_R8, track_size_, track_size_, GL_RED, GL_UNSIGNED_BYTE, nullptr, GL_LINEAR, GL_LINEAR, GL_REPEAT);
    tracks_frame_ = framebuffer(tracks_);
    cells_.fill({1 << 20, 0});
    glGenVertexArrays(1, &stamp_array_);
    glBindVertexArray(stamp_array_);
    stamp_buffer_ = make_buffer(GL_ARRAY_BUFFER, nullptr, 0, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Mark), nullptr);
    glVertexAttribDivisor(0, 1);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(Mark), reinterpret_cast<const void*>(offsetof(Mark, wheel)));
    glVertexAttribDivisor(1, 1);

    glGenVertexArrays(1, &puff_array_);
    glBindVertexArray(puff_array_);
    puff_buffer_ = make_buffer(GL_ARRAY_BUFFER, nullptr, 0, GL_DYNAMIC_DRAW);
    for (GLuint k = 0; k < 2; ++k) {
        glEnableVertexAttribArray(k);
        glVertexAttribPointer(k, 4, GL_FLOAT, GL_FALSE, 32, reinterpret_cast<const void*>(static_cast<std::size_t>(k) * 16));
    }

    std::vector<float> stars;
    for (int i = 0; i < 5200; ++i) {
        const auto r = [i](int k) { return world::unit(world::hash(i, k, 700)); };
        const float y = r(1) * 2 - 1, a = r(2) * 2 * kPi, flat = std::sqrt(1 - y * y);
        const float bright = 0.1f + 2.6f * std::pow(r(3), 14.0f) + 0.3f * r(4) * r(4), warm = r(5);
        for (const float v : {flat * std::cos(a), y, flat * std::sin(a), bright, mix(0.72f, 1.0f, warm), mix(0.84f, 0.9f, warm), mix(1.0f, 0.72f, warm)}) stars.push_back(v);
    }
    glGenVertexArrays(1, &stars_);
    glBindVertexArray(stars_);
    make_buffer(GL_ARRAY_BUFFER, stars.data(), static_cast<GLsizeiptr>(stars.size() * 4));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 28, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<const void*>(std::size_t{16}));
    glBindVertexArray(0);
}

void Renderer::set_quality(int level) {
    level = std::clamp(level, 0, 2);
    if (level == quality_) return;
    quality_ = level;
    const Quality& q = kQualities[level];
    cascades_used_ = q.cascades, shadow_ends_ = q.shadow_ends;
    scale_ = 1, width_ = 0;  // so that resize() starts afresh
    shadow_size_ = light_ ? std::min(q.shadow_size, 1024) : q.shadow_size;
    glDeleteTextures(1, &shadow_map_);
    glGenTextures(1, &shadow_map_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadow_map_);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, shadow_size_, shadow_size_, 3);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
}

void Renderer::resize() {
    double css_width = 0, css_height = 0;
    emscripten_get_element_css_size("#game", &css_width, &css_height);
    dpr_ = static_cast<float>(std::min(emscripten_get_device_pixel_ratio(), static_cast<double>(kQualities[quality_].most))) * kQualities[quality_].sharpness * scale_;
    const int width = std::max(16, static_cast<int>(css_width * dpr_)), height = std::max(16, static_cast<int>(css_height * dpr_));
    if (width == width_ && height == height_) return;
    width_ = width, height_ = height;
    emscripten_set_canvas_element_size("#game", width, height);

    const GLenum internal = hdr_ ? GL_RGBA16F : GL_RGBA8, type = hdr_ ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    glDeleteFramebuffers(1, &sharp_frame_);
    glDeleteRenderbuffers(1, &sharp_color_);
    glDeleteRenderbuffers(1, &sharp_depth_);
    glDeleteFramebuffers(1, &scene_frame_);
    glDeleteTextures(1, &scene_);
    GLint samples = 0;
    glGetInternalformativ(GL_RENDERBUFFER, internal, GL_SAMPLES, 1, &samples);  // the largest comes first
    samples = std::min(samples, light_ ? std::min(kQualities[quality_].samples, 2) : kQualities[quality_].samples);
    glGenFramebuffers(1, &sharp_frame_);
    glBindFramebuffer(GL_FRAMEBUFFER, sharp_frame_);
    glGenRenderbuffers(1, &sharp_color_);
    glBindRenderbuffer(GL_RENDERBUFFER, sharp_color_);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, internal, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, sharp_color_);
    glGenRenderbuffers(1, &sharp_depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, sharp_depth_);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sharp_depth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        if (!hdr_) fail("The graphics driver could not set up the picture. Reload the page to try again.");
        hdr_ = false;
        width_ = 0;
        return resize();
    }
    scene_ = make_texture(internal, width, height, GL_RGBA, type, nullptr, GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE);
    scene_frame_ = framebuffer(scene_);
    int w = width, h = height;
    for (auto& level : bloom_) {
        glDeleteFramebuffers(1, &level.frame);
        glDeleteTextures(1, &level.texture);
        w = std::max(1, w / 2), h = std::max(1, h / 2);
        level.width = w, level.height = h;
        level.texture = make_texture(internal, w, h, GL_RGBA, type, nullptr, GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE);
        level.frame = framebuffer(level.texture);
    }
}

bool Renderer::underground() const { return eye_.y < cave::kTop; }

void Renderer::begin(Vec3 eye, Vec3 ahead, float zoom) {
    resize();
    eye_ = eye, ahead_ = normalize(ahead), zoom_ = zoom;
    right_ = normalize(cross(ahead_, {0, 1, 0}));
    up_ = cross(right_, ahead_);
    bend_ = world::smooth(80, 700, eye.y) * std::max(eye.y, 0.0f) / (6500.0f * 6500.0f);
    view_ = perspective(zoom_, static_cast<float>(width_) / static_cast<float>(height_), 0.12f, 16000) * look(ahead_, {0, 1, 0});
    for (auto& mesh : meshes_) mesh.wanted.clear();
    lamps_.clear();
    beams_.clear();
}

void Renderer::add(model::Id id, const Mat4& p, Vec3 tint, float glow) {
    const auto& m = p.m;
    meshes_[id].wanted.push_back({{m[0], m[4], m[8], m[12] - eye_.x, m[1], m[5], m[9], m[13] - eye_.y, m[2], m[6], m[10], m[14] - eye_.z}, {tint.x, tint.y, tint.z, glow}});
}

void Renderer::add(const Puff& puff) {
    if (puffs_.size() < (quality_ ? kMaxPuffs : kMaxPuffs / 4)) puffs_.push_back(puff);
}

void Renderer::add(const Mark& mark) {
    if (marks_.size() < kMaxMarks) marks_.push_back(mark);
    else marks_[next_mark_++ % kMaxMarks] = mark;
    fresh_.push_back(mark);
}

bool Renderer::on_screen(Vec3 world, float& x, float& y) const {
    Vec3 p = world - eye_;
    p.y -= bend_ * (p.x * p.x + p.z * p.z);
    const float w = view_.m[3] * p.x + view_.m[7] * p.y + view_.m[11] * p.z + view_.m[15];
    const Vec3 clip = point(view_, p);
    x = clip.x / std::max(std::abs(w), 1e-4f) * 0.5f + 0.5f;
    y = 0.5f - clip.y / std::max(std::abs(w), 1e-4f) * 0.5f;
    return w > 0;
}

void Renderer::draw_things(const Frustum& frustum, bool nearest, float smallest) {
    for (auto& mesh : meshes_) {
        visible_.clear();
        for (const auto& i : mesh.wanted) {
            const float size = std::max({std::hypot(i.rows[0], i.rows[4], i.rows[8]), std::hypot(i.rows[1], i.rows[5], i.rows[9]), std::hypot(i.rows[2], i.rows[6], i.rows[10])});
            const float radius = mesh.radius * size;
            if (radius > smallest && frustum.sees({i.rows[3], i.rows[7] - (nearest ? bend_ * (i.rows[3] * i.rows[3] + i.rows[11] * i.rows[11]) : 0), i.rows[11]}, radius, nearest)) visible_.push_back(i);
        }
        if (visible_.empty()) continue;
        glBindVertexArray(mesh.array);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.instances);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(visible_.size() * sizeof(Instance)), visible_.data(), GL_DYNAMIC_DRAW);
        glDrawElementsInstanced(GL_TRIANGLES, mesh.count, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(visible_.size()));
    }
}

void Renderer::draw_shadows(const Terrain& terrain) {
    glBindFramebuffer(GL_FRAMEBUFFER, shadow_frame_);
    glViewport(0, 0, shadow_size_, shadow_size_);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.6f, 3);
    const Mat4 from_sun = look(-sun_, {0, 1, 0});
    const Vec3 side{from_sun.m[0], from_sun.m[4], from_sun.m[8]}, top{from_sun.m[1], from_sun.m[5], from_sun.m[9]};
    for (int c = 0; c < cascades_used_; ++c) {
        // A square around where the camera looks, moved in whole texels so that edges stay still.
        const float half = (&shadow_ends_.x)[c] * 0.92f, texel = 2 * half / static_cast<float>(shadow_size_);
        Vec3 center = Vec3{ahead_.x, 0, ahead_.z} * (half * 0.6f);
        const Vec3 fixed = eye_ + center;
        center = center - side * std::remainder(dot(fixed, side), texel) - top * std::remainder(dot(fixed, top), texel);
        const float deep = std::max(half * 2.5f, 120.0f);
        cascades_[c] = orthographic(half, -deep, deep) * from_sun * move(-center);
        texels_[c] = texel;
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadow_map_, 0, c);
        glClear(GL_DEPTH_BUFFER_BIT);
        const Frustum frustum(cascades_[c]);
        ground_shadow_.use();
        ground_shadow_.set("view", cascades_[c]);
        terrain.draw(ground_shadow_, frustum, eye_, false);
        thing_shadow_.use();
        thing_shadow_.set("view", cascades_[c]);
        draw_things(frustum, false, texel * 1.5f);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
}

void Renderer::set_light(const Program& p) const {
    p.set("sun", sun_);
    p.set("earth", earth_);
    p.set("day", underground() ? 0.0f : 1.0f);
    p.set("camera", eye_);
    glUniformMatrix4fv(p.at("cascade"), 3, GL_FALSE, cascades_[0].m);
    p.set("cascadeEnd", shadow_ends_);
    p.set("cascadeTexel", Vec3{texels_[0], texels_[1], texels_[2]});
    p.set("worldSize", Terrain::kMapSize);
    p.set("detail", 0);
    p.set("shadows", 1);
    p.set("farShadow", 2);
    p.set("tracks", 3);
    const int n = std::min(static_cast<int>(lamps_.size()), 6);
    p.set("lamps", n);
    if (!n) return;
    Vec3 at[6], to[6], color[6];
    float shape[12];
    for (int i = 0; i < n; ++i) at[i] = lamps_[i].at - eye_, to[i] = lamps_[i].to, color[i] = lamps_[i].color, shape[i * 2] = lamps_[i].cone, shape[i * 2 + 1] = lamps_[i].power;
    glUniform3fv(p.at("lampAt"), n, &at[0].x);
    glUniform3fv(p.at("lampTo"), n, &to[0].x);
    glUniform3fv(p.at("lampColor"), n, &color[0].x);
    glUniform2fv(p.at("lampShape"), n, shape);
}

void Renderer::stamp(const Mark* marks, std::size_t count, bool everywhere) {
    if (!count) return;
    glBindVertexArray(stamp_array_);
    glBindBuffer(GL_ARRAY_BUFFER, stamp_buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count * sizeof(Mark)), marks, GL_DYNAMIC_DRAW);
    const GLint shift = stamp_.at("shift");
    // The map repeats, so what lies over one edge continues at the opposite one.
    for (int x = -1; x <= 1; ++x)
        for (int z = -1; z <= 1; ++z) {
            if (!everywhere && (x || z)) continue;
            glUniform2f(shift, static_cast<float>(x), static_cast<float>(z));
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(count));
        }
}

void Renderer::update_tracks() {
    constexpr float kArea = kTrackCells * kTrackCell;
    const int cx = static_cast<int>(std::floor(eye_.x / kTrackCell)), cz = static_cast<int>(std::floor(eye_.z / kTrackCell));
    track_x_ = (static_cast<float>(cx) + 0.5f) * kTrackCell, track_z_ = (static_cast<float>(cz) + 0.5f) * kTrackCell;
    glBindFramebuffer(GL_FRAMEBUFFER, tracks_frame_);
    glViewport(0, 0, track_size_, track_size_);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_MAX);
    stamp_.use();
    stamp_.set("area", track_x_, track_z_, kArea, 0);
    glEnable(GL_SCISSOR_TEST);
    std::vector<Mark> again;
    for (int z = cz - kTrackCells / 2 + 1; z <= cz + kTrackCells / 2; ++z)
        for (int x = cx - kTrackCells / 2 + 1; x <= cx + kTrackCells / 2; ++x) {
            const int ix = ((x % kTrackCells) + kTrackCells) % kTrackCells, iz = ((z % kTrackCells) + kTrackCells) % kTrackCells;
            auto& cell = cells_[static_cast<std::size_t>(iz * kTrackCells + ix)];
            if (cell == std::pair{x, z}) continue;
            cell = {x, z};
            const auto edge = [&](int i) { return i * track_size_ / kTrackCells; };
            glScissor(edge(ix), edge(iz), edge(ix + 1) - edge(ix), edge(iz + 1) - edge(iz));
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            again.clear();
            const float x0 = static_cast<float>(x) * kTrackCell, z0 = static_cast<float>(z) * kTrackCell;
            for (const auto& m : marks_)
                if (m.x > x0 - 0.5f && m.x < x0 + kTrackCell + 0.5f && m.z > z0 - 0.5f && m.z < z0 + kTrackCell + 0.5f) again.push_back(m);
            stamp(again.data(), again.size(), true);
        }
    glDisable(GL_SCISSOR_TEST);
    std::erase_if(fresh_, [&](const Mark& m) { return std::max(std::abs(m.x - track_x_), std::abs(m.z - track_z_)) > kArea * 0.48f; });
    stamp(fresh_.data(), fresh_.size(), true);
    fresh_.clear();
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::draw_puffs(float dt) {
    std::vector<float> data;
    for (auto& p : puffs_) {
        p.age += dt;
        if (p.falls) p.speed.y -= world::kGravity * dt;
        p.at += p.speed * dt;
        if (p.falls && p.speed.y < 0 && p.at.y < (p.at.y < cave::kTop ? cave::at(p.at.x, p.at.z).floor : world::ground(p.at.x, p.at.z, 1).height)) p.age = p.life;
        if (p.age >= p.life) continue;
        const float t = p.age / p.life;
        const Vec3 at = p.at - eye_;
        for (const float v : {at.x, at.y, at.z, p.size + p.grow * p.age, p.color.x, p.color.y, p.color.z, p.alpha * (1 - t * t)}) data.push_back(v);
    }
    std::erase_if(puffs_, [](const Puff& p) { return p.age >= p.life; });
    if (data.empty()) return;
    puff_.use();
    puff_.set("view", view_);
    puff_.set("pixels", zoom_ * static_cast<float>(height_));
    glBindVertexArray(puff_array_);
    glBindBuffer(GL_ARRAY_BUFFER, puff_buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * 4), data.data(), GL_DYNAMIC_DRAW);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(data.size() / 8));
}

void Renderer::end(const Terrain& terrain, float dt, double time, float faint) {
    std::sort(lamps_.begin(), lamps_.end(), [&](const Lamp& a, const Lamp& b) { return length(a.at - eye_) < length(b.at - eye_); });
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const bool below = underground();
    update_tracks();
    if (!below) draw_shadows(terrain);

    glBindFramebuffer(GL_FRAMEBUFFER, sharp_frame_);
    glViewport(0, 0, width_, height_);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    bind(0, GL_TEXTURE_2D, detail_);
    bind(1, GL_TEXTURE_2D_ARRAY, shadow_map_);
    bind(2, GL_TEXTURE_2D, terrain.far_shadow());
    bind(3, GL_TEXTURE_2D, tracks_);
    const Frustum frustum(view_);
    thing_.use();
    thing_.set("view", view_), thing_.set("bend", bend_);
    set_light(thing_);
    draw_things(frustum, true, 0);
    ground_.use();
    ground_.set("view", view_), ground_.set("bend", bend_);
    set_light(ground_);
    ground_.set("trackArea", track_x_, track_z_, kTrackCells * kTrackCell, 1.0f / static_cast<float>(track_size_));
    if (!below) terrain.draw(ground_, frustum, eye_, true, bend_);

    glBindVertexArray(empty_);
    glDepthMask(GL_FALSE);
    sky_.use();
    sky_.set("right", right_), sky_.set("up", up_), sky_.set("ahead", ahead_);
    sky_.set("slope", static_cast<float>(width_) / static_cast<float>(height_) / zoom_, 1 / zoom_);
    sky_.set("sun", sun_), sky_.set("earth", earth_), sky_.set("time", static_cast<float>(time));
    if (!below) glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    star_.use();
    star_.set("view", view_), star_.set("earth", earth_), star_.set("dpr", dpr_);
    glBindVertexArray(stars_);
    if (!below) glDrawArrays(GL_POINTS, 0, 5200);
    glBindVertexArray(empty_);
    beam_.use();
    beam_.set("view", view_);
    for (const auto& b : beams_) {
        Vec3 at = b.at - eye_;
        at.y -= bend_ * (at.x * at.x + at.z * at.z);
        beam_.set("at", at), beam_.set("size", b.width, b.height), beam_.set("glow", b.color.x, b.color.y, b.color.z, b.power);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    draw_puffs(dt);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    finish(time, faint);
}

void Renderer::finish(double time, float faint) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, sharp_frame_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scene_frame_);
    glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(empty_);
    const bool glow = kQualities[quality_].glow;
    if (glow) {
        down_.use();
        down_.set("source", 0);
        GLuint source = scene_;
        int w = width_, h = height_;
        for (std::size_t i = 0; i < bloom_.size(); ++i) {
            glBindFramebuffer(GL_FRAMEBUFFER, bloom_[i].frame);
            glViewport(0, 0, bloom_[i].width, bloom_[i].height);
            bind(0, GL_TEXTURE_2D, source);
            down_.set("texel", 1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h));
            down_.set("first", i == 0 ? 1.0f : 0.0f);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            source = bloom_[i].texture, w = bloom_[i].width, h = bloom_[i].height;
        }
        up_pass_.use();
        up_pass_.set("source", 0);
        up_pass_.set("strength", 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        for (std::size_t i = bloom_.size() - 1; i > 0; --i) {
            glBindFramebuffer(GL_FRAMEBUFFER, bloom_[i - 1].frame);
            glViewport(0, 0, bloom_[i - 1].width, bloom_[i - 1].height);
            bind(0, GL_TEXTURE_2D, bloom_[i].texture);
            up_pass_.set("texel", 1.0f / static_cast<float>(bloom_[i].width), 1.0f / static_cast<float>(bloom_[i].height));
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        glDisable(GL_BLEND);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width_, height_);
    final_.use();
    final_.set("scene", 0), final_.set("bloom", 1), final_.set("glow", glow ? 0.085f : 0.0f);
    final_.set("faint", faint), final_.set("time", static_cast<float>(std::fmod(time, 10.0)));
    bind(0, GL_TEXTURE_2D, scene_);
    bind(1, GL_TEXTURE_2D, bloom_[0].texture);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}
