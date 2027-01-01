#pragma once

#include <cstdint>

// What the page around the game does for it: menus, text, sound and input. The other half
// is web/games/moon/moon.js.
namespace ui {

// Each frame, from the page.
struct Input {
    float right = 0, forward = 0;    // -1 to 1
    float look_x = 0, look_y = 0;    // radians since the last frame
    float held = 0, pressed = 0;     // bits below
    float zoom = 0;
    float playing = 0;               // 0 while a menu or the chat has the keyboard
};
enum Held { sprint = 1, jump = 2, use_held = 4, brake = 8, shoot = 16, sight = 32 };
enum Pressed { use = 1, lamp = 2, camera = 4, wave = 8, point_out = 16, sos = 32, wrist = 64, tool = 128 };

// What the player can do right now with the use key.
enum class Prompt { none, collect, repair, load, bring_rover, drive, ride, leave, wait_for_others, hold_still,
                    generator, run_drill, press_pylon, read_code, take, bring, flip, revive, down, capsule, board, aboard, wait_for_power, landed,
                    turn_key, lever, guide, dig, thing, stop_looking, ball, cave,  // cave: by the kind of cave::kThings, plus 8 if on or on the surface
                    rack, pick, build, far };  // rack: the tool one gets; build: 1 if it cannot stand there; far: by the kind, plus 8 if on, plus 16 if it lacks something

struct Frame {
    float oxygen, fuel, speed, heading, x, z, mode, prompt, prompt_value, progress;
    float jet, motor, steps, effort, connected, labels;
    float health, down, target, up, port, closing, angle, side;  // port: how far, or -1; angle in radians
    float first, sighted, range, power, wait, building;  // 1 in first person, 2 looking at the wrist; how far what one aims at is, or -1; times enlarged; seconds until the tool is ready; an outpost::Part
};
enum class Kind { task = 1, landmark, person, rover, ping, base, item, alien, sos, pylon, station, helper, breaker, site, lever, thing, cave, scan, gate, find, far, rack };
struct Label {
    float kind, id, screen_x, screen_y, distance, visible, x, z;
};

void fail(const char* why);
void read(Input& input);
void show(const Frame& frame, const Label* labels);
void loading(float part);
void ready(const std::uint8_t* relief, int size);
void message(const char* json);
void voice(int id, bool only_some, const char* speech, int size);
bool on_phone();
// Draws the screen of the computer on the player's wrist into a texture.
void draw_wrist(unsigned texture);

}  // namespace ui
