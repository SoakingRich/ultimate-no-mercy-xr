#pragma once
// The menu inside the headset (left thumbstick pressed and held): its settings, its file and its picture. No OpenXR and no Vulkan
// here: arcade_view_openxr.cpp shows the picture and gives it the sticks and buttons.
#include <cstdint>
#include <filesystem>
#include <vector>
namespace arcade_xr_menu {
enum View { TABLE, RINGSIDE, IN_RING, FIRST };
struct Settings {
    int view = TABLE, cut = 2, quality = 0, smooth = 1;      // (VIEW)
    int sound3d = 1, vibration = 2;                                  // (SOUND & FEEL)
    int live_entrances = 1, stage3d = 1, again = 1;                                          // (MATCH)
    int fists = 0, swing = 1, facing = 1, aim = 1, moves = 1, arms = 0, body = 0;      // (FIRST PERSON)
    int play = 1, rise = 1, fling = 1;      // (FIRST PERSON, the ragdoll; play 3, the others only stand there, is for one match)
    bool placed = false; float p[3]{}, yaw = 0, scale = 0.00075f;    // (where the ring stands on the table, in the play area's own space)
};
extern Settings set;
float cut_half(); float cut_high(); float fade_width(); float picture_scale(); float vibration_strength(); float hard_punch(); float soft_punch(); float own_distance();
void load(const std::filesystem::path& file); void save();
constexpr int W = 1200, H = 900;
struct Input { bool up, down, left, right, prev_tab, next_tab, ok, back; };      // (pressed this picture)
enum Did { NOTHING = 0, MOVED = 1, CHANGED = 2, CLOSED = 4, VIEW_CHANGED = 8, PUT_BACK = 16, FELT = 32 };
void open(); int step(const Input& in);
void draw(std::vector<uint32_t>& rgba);      // (W x H, premultiplied, R in the low byte)
}
