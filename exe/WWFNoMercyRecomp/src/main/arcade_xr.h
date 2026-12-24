#pragma once
// What the OpenXR backend (arcade_view_openxr.cpp) and the game's main.cpp share.
#include <cstddef>
#include <cstdint>
struct ArcadeXrPad { bool connected; bool button[15]; int16_t axis[6]; };   // (SDL_GameControllerButton / SDL_GameControllerAxis order)
bool arcade_xr_away();      // the picture was in the headset and no longer is
void arcade_xr_motor(bool on);             // the game's Rumble Pak, player 1's
bool arcade_xr_hold_match();               // the VR menu is up: nothing in the match moves
bool arcade_xr_live_entrances();           // a Royal Rumble goes on while a new man runs in
struct ArcadeXrEars { bool on; float ref; float at[2][3]; };   // (the two loudspeakers from the head, metres: right, up, ahead; ref: where it's as loud as ever)
void arcade_xr_ears(const ArcadeXrEars& e); void arcade_xr_sound(int16_t* buf, size_t frames, uint32_t rate);
void arcade_xr_hum(float charge, bool on);      // (hulking up: a hum that climbs with the charge; full, a choir)
void arcade_xr_pad(ArcadeXrPad& out);      // the Touch controllers, as a gamepad
bool arcade_xr_tabletop();                 // the ring's on the table now: the game mustn't leave out what its own camera can't see
bool arcade_match_paused();                // (main.cpp: its pause menu's up)
int arcade_entrance_step();                // (main.cpp: 1..24 while the men walk out to the ring, else 0)
bool arcade_in_match();                    // (main.cpp: the game's mode, read from its memory)
