#pragma once

#include "renderer.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

// Something solid: an upright cylinder.
struct Solid {
    float x, z, radius, top;
};

// Rocks, the base and the landmarks. The same for everyone, so none of it is ever sent.
class Scenery {
public:
    Scenery();
    void set_level(int level);  // the base grows with it
    // What players built: where it is solid, and where no rocks lie any more (y is how far around).
    void set_built(std::vector<Solid> solids, std::vector<Vec3> clear) { built_ = std::move(solids), clear_ = std::move(clear); }
    void draw(Renderer& renderer, Vec3 around, int quality);

    // Pushes a round thing out of whatever it is in. True if it touched something.
    bool push_out(Vec3& at, float radius, float step_height, Vec3* normal = nullptr);
    // The highest thing to stand on that is not above `y`.
    float floor(float x, float z, float y);

private:
    struct Rock {
        Vec3 at;
        float radius;
        int shape;
        Mat4 place;
    };
    struct Layer {
        float cell, range;
        int most;
        float smallest, largest;
        std::uint32_t seed;
        std::unordered_map<std::uint64_t, std::vector<Rock>> cells;
    };
    struct Part {
        model::Id id;
        Mat4 place;
        Vec3 at;
        Vec3 tint;
        int level;
    };
    const std::vector<Rock>& rocks(Layer& layer, int x, int z);
    template <class F>
    void each_solid(float x, float z, F use);
    void add_landmarks();

    Layer boulders_, pebbles_;
    std::vector<Part> parts_;
    std::vector<std::pair<Solid, int>> solids_;  // with the level they appear at
    int level_ = 1;
    std::vector<Solid> built_;
    std::vector<Vec3> clear_;
    bool cleared(const Rock& rock) const;
};
