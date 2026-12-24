// The VR menu: see arcade_xr_menu.h.
#include "arcade_xr_menu.h"
#include "arcade_xr_font.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
namespace arcade_xr_menu {
Settings set;
namespace {
std::filesystem::path path_;
int tab, row, sheet;      // (sheet: which of the two Controls pictures)
float slid;               // (how far a long page is scrolled)
enum { VIEW, PERSON, MATCH, SOUND, CONTROLS, TABS_N };
const char* const TABS[TABS_N] = { "View", "First person", "Match", "Sound & feel", "Controls" };
// (off: why it does nothing just now, or null. It can be changed all the same. head: a heading above it)
struct Row { const char* name; const char* help; int* value; std::vector<const char*> options; int did; const char* (*off)() = nullptr; const char* head = nullptr; };
const char* not_first() { return set.view == FIRST ? nullptr : "Used when View mode is First person."; }
const char* not_fists() { return not_first() ? not_first() : set.fists ? nullptr : "Needs Fighting: Fists."; }
const char* not_doll() { return not_fists() ? not_fists() : set.play ? nullptr : "Ragdoll power is Off."; }
const std::vector<Row>& rows(int t) {
    static const std::vector<Row> R[TABS_N] = {
        { { "View mode", "The last three are life-size. First person: you are your wrestler.", &set.view, { "Table", "Ringside", "In the ring", "First person" }, VIEW_CHANGED },
          { "Arena", "How much of the arena is shown around the ring.", &set.cut, { "Ring only", "To the barricades", "Front row", "More crowd", "Whole arena" }, 0 },
          { "Auto resolution", "Makes the picture less sharp to keep the motion smooth, only while it has to.", &set.smooth, { "Off", "On" }, 0 },
          { "Picture quality", "Lower it if the motion still isn't smooth.", &set.quality, { "Best", "Balanced", "Fastest" }, 0 },
          { "Put the ring here", "The ring comes to where you are looking now.", nullptr, {}, PUT_BACK } },
        { { "Fighting", "Buttons: your hands won't show. Fists: your own hands punch, grab and block.", &set.fists, { "Buttons", "Fists" }, 0, not_first },
          { "Hard punch speed", "How fast a punch must be to set off your wrestler's big attack.", &set.swing, { "Easy", "Normal", "Hard" }, 0, not_fists },
          { "Auto-facing", "Turns your view to keep your opponent in front of you: in quick fades, or smoothly. It waits while you choose between several by looking.", &set.facing, { "Off", "Quick turns", "Smooth" }, 0, not_first },
          { "Target", "With several opponents: push the right stick right to switch, or just look at one.", &set.aim, { "Right stick", "Who you look at" }, 0, not_first },
          { "Moves done to you", "Diorama: you watch from outside. Extreme: your view rides on your wrestler's head. Intense!", &set.moves, { "Stay put", "Diorama", "Extreme", "Extreme + spin" }, 0, not_first },
          { "Weapons", "In the ring: three lie there at the start of the match, and all are allowed.", &set.arms, { "At ringside", "3 in the ring, all legal" }, 0, not_first },
          { "See your wrestler", "How far your head must be from his before his body shows: 35, 55 or 80 cm.", &set.body, { "Near", "Medium", "Far" }, 0, not_first },
          { "Ragdoll power", "Hulk up: hold both grips and shake your fists for the power to lift and throw men. Practice goes back to Hulk up after the match.", &set.play, { "Off", "Hulk up", "Always", "Practice (nobody fights)" }, 0, not_fists, "Ragdoll" },
          { "Getting Up After Ragdoll", "How a wrestler you have thrown gets back on his feet.", &set.rise, { "Slow, wobbly", "Normal", "Snaps up" }, 0, not_doll },
          { "Throw distance", "How far he flies.", &set.fling, { "Real", "Far", "Silly" }, 0, not_doll } },
        { { "Wrestler Entrances", "3D: the stage stands in your room, as small or as big as your View mode.", &set.stage3d, { "On the screen", "3D" }, 0 },
          { "Keep Gameplay during RR Entrances", "Royal Rumble. Off: everyone stops while a new wrestler runs in, as in the original.", &set.live_entrances, { "Off", "On" }, 0 },
          { "Return as next RR Entrant", "Royal Rumble. Thrown out, you come back as the next wrestler to walk in.", &set.again, { "Off", "On" }, 0 } },
        { { "3D sound", "The sound comes from where the ring is.", &set.sound3d, { "Off", "On" }, 0 },
          { "Vibration", "What the controllers do when you hit or get hit.", &set.vibration, { "Off", "Light", "Medium", "Strong" }, FELT } },
        {} };
    return R[t];
}
void sheet_for_him() { sheet = set.view == FIRST && set.fists; }
void sane() {
    if (set.play == 3) set.play = 1;
    for (int t = 0; t < CONTROLS; t++) for (const Row& r : rows(t)) if (r.value) *r.value = std::clamp(*r.value, 0, int(r.options.size()) - 1);
    if (!(set.scale >= 0.0002f && set.scale <= 0.02f)) set.scale = 0.00075f;
    for (float v : { set.p[0], set.p[1], set.p[2], set.yaw }) if (!std::isfinite(v)) set.placed = false;
}

// ---- drawing ----------------------------------------------------------------------------------------------------------
std::vector<uint32_t>* px; int top_ = 0, end_ = H;      // (only drawn between these lines: a scrolled page)
struct Col { float r, g, b; };
const Col INK{ 0.95f, 0.96f, 0.98f }, DIM{ 0.66f, 0.69f, 0.75f }, RED{ 0.86f, 0.16f, 0.17f }, CARD{ 0.15f, 0.16f, 0.20f }, BACK{ 0.075f, 0.08f, 0.105f }, LINE{ 0.42f, 0.45f, 0.52f };
void dot(int x, int y, Col c, float a) {
    if (x < 0 || y < top_ || x >= W || y >= end_ || a <= 0) return;
    uint32_t& d = (*px)[size_t(y) * W + size_t(x)]; a = std::min(a, 1.0f); float v[4]; for (int i = 0; i < 4; i++) v[i] = float(d >> (8 * i) & 255) / 255;
    const float s[4] = { c.r * a, c.g * a, c.b * a, a }; uint32_t o = 0; for (int i = 0; i < 4; i++) o |= uint32_t(std::min(1.0f, s[i] + v[i] * (1 - a)) * 255 + 0.5f) << (8 * i); d = o;
}
// (a box with round corners, filled or an outline `line` wide: by its distance, so every edge is smooth)
void box(float x, float y, float w, float h, float r, Col c, float a = 1, float line = 0) {
    const float cx = x + w / 2, cy = y + h / 2;
    for (int j = int(y) - 1; j <= int(y + h) + 1; j++) for (int i = int(x) - 1; i <= int(x + w) + 1; i++) {
        const float qx = std::fabs(float(i) + 0.5f - cx) - w / 2 + r, qy = std::fabs(float(j) + 0.5f - cy) - h / 2 + r;
        const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
        float k = std::clamp(0.5f - d, 0.0f, 1.0f); if (line > 0) k = std::min(k, std::clamp(0.5f + d + line, 0.0f, 1.0f)); dot(i, j, c, k * a);
    }
}
void disc(float x, float y, float r, Col c, float a = 1, float line = 0) { box(x - r, y - r, 2 * r, 2 * r, r, c, a, line); }
void stroke(float x0, float y0, float x1, float y1, float w, Col c) {
    const float dx = x1 - x0, dy = y1 - y0, n = std::max(dx * dx + dy * dy, 1e-3f);
    for (int j = int(std::min(y0, y1) - w) - 1; j <= int(std::max(y0, y1) + w) + 1; j++) for (int i = int(std::min(x0, x1) - w) - 1; i <= int(std::max(x0, x1) + w) + 1; i++) {
        const float px_ = float(i) + 0.5f - x0, py_ = float(j) + 0.5f - y0, t = std::clamp((px_ * dx + py_ * dy) / n, 0.0f, 1.0f); dot(i, j, c, std::clamp(w / 2 + 0.5f - std::hypot(px_ - dx * t, py_ - dy * t), 0.0f, 1.0f));
    }
}
float wide(const XrFont& f, const char* s) { float w = 0; for (; *s; s++) w += f.g[std::clamp(int(uint8_t(*s)) - 32, 0, 94)].adv; return w; }
// (align: 0 from x on, 1 about x, 2 up to x; y: the letters' top)
void text(const XrFont& f, float x, float y, const char* s, Col c, int align = 0) {
    x -= wide(f, s) * float(align) / 2;
    for (; *s; s++) { const XrGlyph& g = f.g[std::clamp(int(uint8_t(*s)) - 32, 0, 94)]; const int ox = int(std::lround(x)) + g.x, oy = int(y) + g.y;
        for (int j = 0; j < g.h; j++) for (int i = 0; i < g.w; i++) dot(ox + i, oy + j, c, float(f.px[g.at + uint32_t(j * g.w + i)]) / 255); x += g.adv; }
}
void arrow(float x, float y, int way, Col c) { stroke(x + 7.0f * float(-way), y - 12, x + 5.0f * float(way), y, 5, c); stroke(x + 5.0f * float(way), y, x + 7.0f * float(-way), y + 12, 5, c); }

// (the body letters, or the small ones where those are too wide; y: the top of the body letters)
void fit(float x, float y, float room, const char* s, Col c, int align = 0) { if (wide(xrf_body, s) <= room) text(xrf_body, x, y, s, c, align); else text(xrf_small, x, y + 7, s, c, align); }
// (up to two lines, broken between words)
void help(float x, float y, float room, const std::string& s, Col c) {
    std::string line; int n = 0; size_t at = 0;
    while (at < s.size()) { size_t e = s.find(' ', at); if (e == std::string::npos) e = s.size(); const std::string w = s.substr(at, e - at), t = line.empty() ? w : line + ' ' + w;
        if (!line.empty() && n == 0 && wide(xrf_small, t.c_str()) > room) { text(xrf_small, x, y, line.c_str(), c); n = 1; line = w; } else line = t; at = e + 1; }
    text(xrf_small, x, y + 34 * float(n), line.c_str(), c);
}
// What the hands do with Fighting: Fists.
void gestures() {
    static const char* const T[][2] = { { "Soft punch that touches him", "Light strike" }, { "Hard punch", "Strong strike" }, { "Any punch while you run", "Running attack" },
        { "One grip, on his head or chest", "Light grapple" }, { "Both grips, on his head or chest", "Strong grapple" }, { "Swing a hand while you hold him", "A move, by the direction" },
        { "Both forearms up before your face", "Block" }, { "Both hands high, or arms out wide", "Taunt" }, { "Grip at a weapon, then swing it", "Pick it up, hit with it" },
        { "Hold both grips, shake both fists", "Hulk up" }, { "Hulked up: grip him, lift, let go", "Throw him" }, { "Slap the mat by a pin, as referee", "Count" } };
    float y = 218; for (auto& t : T) { text(xrf_small, 130, y, t[0], INK); text(xrf_small, 690, y, t[1], DIM); stroke(130, y + 36, W - 130, y + 36, 1, CARD); y += 43; }
    const struct { float x; Col c; const char* s; } H_[] = { { 130, { 0.90f, 0.16f, 0.14f }, "Red: punches do nothing now" }, { 580, { 0.25f, 0.50f, 1.0f }, "Blue: blocking" }, { 840, { 1.0f, 0.78f, 0.20f }, "Gold: grappling" } };
    for (auto& k : H_) { disc(k.x + 12, 770, 12, k.c); text(xrf_small, k.x + 36, 754, k.s, INK); }
}
// The two controllers, each control joined by a line to what it does.
void controls() {
    struct L { float x, y; int side, at; const char *what, *key; };      // (where on the picture; the label's column and line)
    const float lx = 470, rx = 730, cy = 420;
    for (int h = 0; h < 2; h++) {
        const float x = h ? rx : lx, o = h ? 1.0f : -1.0f;
        box(x - 38, cy + 20, 76, 230, 36, CARD); box(x - 38, cy + 20, 76, 230, 36, LINE, 1, 3);                       // the handle
        box(x - 42 - o * 6, cy - 178, 84, 62, 24, CARD); box(x - 42 - o * 6, cy - 178, 84, 62, 24, LINE, 1, 3);      // the trigger
        disc(x, cy - 50, 102, CARD); disc(x, cy - 50, 102, LINE, 1, 3);                                             // the face
        disc(x - o * 34, cy - 72, 36, BACK); disc(x - o * 34, cy - 72, 36, INK, 1, 3); disc(x - o * 34, cy - 72, 17, LINE);   // the stick
        const char* up = h ? "B" : "Y"; const char* lo = h ? "A" : "X";
        disc(x + o * 46, cy - 92, 21, BACK); disc(x + o * 46, cy - 92, 21, INK, 1, 3); text(xrf_small, x + o * 46, cy - 108, up, INK, 1);
        disc(x + o * 30, cy - 36, 21, BACK); disc(x + o * 30, cy - 36, 21, INK, 1, 3); text(xrf_small, x + o * 30, cy - 52, lo, INK, 1);
        box(x - o * 38 - 9, cy + 62, 18, 74, 9, INK);                                                               // the grip
        if (!h) { box(x - 14, cy + 4, 28, 16, 8, INK); }                                                           // the menu button
    }
    const L T[] = {
        { lx - 6, cy - 166, 0, 0, "Duck, reverse, pin", "Trigger (L)" }, { lx - 68, cy - 92, 0, 1, "Special, finisher", "Y" }, { lx - 52, cy - 36, 0, 2, "Hold + stick: taunts", "X" },
        { lx + 18, cy - 40, 0, 3, "Walk. Click: menu", "Stick" }, { lx - 16, cy + 12, 0, 4, "Pause, skip", "Menu (Start)" }, { lx + 30, cy + 98, 0, 5, "Z button", "Grip" },
        { rx + 6, cy - 166, 1, 0, "Block, pick a man up", "Trigger (R)" }, { rx + 68, cy - 92, 1, 1, "Strike", "B" }, { rx + 52, cy - 36, 1, 2, "Grapple, select", "A" },
        { rx - 18, cy - 40, 1, 3, "Down: run, climb, dive", "Stick" }, { rx - 30, cy + 98, 1, 5, "Hold: move the ring", "Grip" } };
    for (const L& l : T) {
        const float y = 166 + float(l.at) * 98, e = l.side ? 866.0f : 334.0f; stroke(l.x, l.y, e, y + 26, 2.5f, RED); disc(l.x, l.y, 5, RED);
        text(xrf_body, l.side ? e + 12 : e - 12, y - 4, l.key, INK, l.side ? 0 : 2);
        text(xrf_small, l.side ? e + 12 : e - 12, y + 36, l.what, DIM, l.side ? 0 : 2);
    }
    text(xrf_small, 878, 166 + 3 * 98 + 68, "Up: ropes, tag", DIM); text(xrf_small, 878, 166 + 3 * 98 + 100, "Left: pick up a weapon", DIM);
    text(xrf_small, W / 2, 776, "Both grips: turn (and size) the ring.   First person: right grip + stick turns you", INK, 1);
}
} // namespace

float cut_half() { static const float V[] = { 320, 560, 685, 1000, 4000 }; return V[set.cut] + fade_width(); }      // (the fade begins past what was asked for)
float cut_high() { static const float V[] = { 640, 640, 640, 900, 4000 }; return V[set.cut]; }
float fade_width() { return 70; }
float picture_scale() { static const float V[] = { 1.0f, 0.82f, 0.66f }; return V[set.quality]; }
float hard_punch() { static const float V[] = { 3.8f, 4.6f, 5.6f }; return V[set.swing]; }      // (metres a second)
float soft_punch() { return 1.1f; }
float own_distance() { static const float V[] = { 0.35f, 0.55f, 0.80f }; return V[set.body]; }      // (metres)
float vibration_strength() { static const float V[] = { 0, 0.3f, 0.6f, 1.0f }; return V[set.vibration]; }

static const struct { const char* name; int Settings::* v; } KEYS[] = { { "view", &Settings::view }, { "show", &Settings::cut }, { "quality", &Settings::quality }, { "smooth", &Settings::smooth }, { "body", &Settings::body },
    { "ragdoll", &Settings::play }, { "get_up", &Settings::rise }, { "throws", &Settings::fling }, { "sound3d", &Settings::sound3d }, { "vibration", &Settings::vibration }, { "live_entrances", &Settings::live_entrances }, { "stage3d", &Settings::stage3d }, { "facing", &Settings::facing }, { "fists", &Settings::fists }, { "hard_punch", &Settings::swing }, { "moves", &Settings::moves }, { "aim", &Settings::aim }, { "weapons", &Settings::arms }, { "rumble_again", &Settings::again } };
void load(const std::filesystem::path& file) {
    path_ = file; std::ifstream f(file); std::string k;
    while (f >> k) {
        if (k == "ring") { set.placed = bool(f >> set.p[0] >> set.p[1] >> set.p[2] >> set.yaw >> set.scale); if (!set.placed) f.clear(); continue; }
        int v = 0; if (!(f >> v)) { f.clear(); continue; }
        if (k == "own") set.body = v < 2 ? 0 : v < 4 ? 1 : 2;      // (up to 0.25: five distances)
        for (auto& e : KEYS) if (k == e.name) set.*e.v = v;
    }
    sane();
}
void save() {      // (a new file put in the old one's place: never half a file)
    if (path_.empty()) return;
    auto t = path_; t += ".new"; { std::ofstream f(t, std::ios::trunc); for (auto& e : KEYS) f << e.name << ' ' << set.*e.v << '\n'; if (set.placed) f << "ring " << set.p[0] << ' ' << set.p[1] << ' ' << set.p[2] << ' ' << set.yaw << ' ' << set.scale << '\n'; if (!f) return; }
    std::error_code e; std::filesystem::rename(t, path_, e); if (e) fprintf(stderr, "[xr] the settings weren't kept: %s\n", e.message().c_str());
}
void open() { row = 0; slid = 0; sheet_for_him(); }
int step(const Input& in) {
    int did = NOTHING;
    if (in.back) return CLOSED;
    if (in.prev_tab || in.next_tab) { tab = (tab + (in.next_tab ? 1 : TABS_N - 1)) % TABS_N; row = 0; slid = 0; sheet_for_him(); return MOVED; }
    const auto& R = rows(tab); if (R.empty()) { if (in.left || in.right || in.ok) { sheet ^= 1; did |= MOVED; } return did; }
    if (in.up || in.down) { row = (row + (in.down ? 1 : int(R.size()) - 1)) % int(R.size()); did |= MOVED; }
    const Row& r = R[size_t(row)]; const int n = int(r.options.size());
    if (!r.value) { if (in.ok) did |= r.did | CHANGED; return did; }
    if (in.right || in.ok || in.left) { const int was = *r.value; *r.value = in.ok ? (was + 1) % n : std::clamp(was + (in.right ? 1 : -1), 0, n - 1); if (*r.value != was) { did |= r.did | CHANGED; if (r.value == &set.view && set.view == FIRST) set.fists = 1; } }      // (First person begins with Fists; Buttons can be chosen after)
    return did;
}
static bool s_button() { return tab != CONTROLS && !rows(tab)[size_t(row)].value; }
void draw(std::vector<uint32_t>& rgba) {
    rgba.assign(size_t(W) * H, 0); px = &rgba;
    box(6, 6, W - 12, H - 12, 44, BACK, 0.94f); box(6, 6, W - 12, H - 12, 44, LINE, 0.7f, 3);
    float x = 56; const float tabs[TABS_N] = { 130, 250, 160, 250, 200 };
    for (int i = 0; i < TABS_N; i++) { if (i == tab) box(x, 46, tabs[i], 68, 34, RED); text(xrf_body, x + tabs[i] / 2, 59, TABS[i], i == tab ? INK : DIM, 1); x += tabs[i] + 16; }
    stroke(56, 136, W - 56, 136, 2, LINE);
    if (tab == CONTROLS) { text(xrf_body, W / 2, 152, sheet ? "Fists" : "Buttons", INK, 1); arrow(W / 2 - 100, 172, -1, INK); arrow(W / 2 + 100, 172, 1, INK); if (sheet) gestures(); else controls(); }
    else {
        const auto& R = rows(tab); constexpr float TOP = 152, ROOM = 574, HEAD = 58; const float step = R.size() > 5 ? 82.0f : 98.0f, tall = step - 14, in = (tall - 42) / 2;
        std::vector<float> at; float all = 14; for (const Row& r : R) { if (r.head) all += HEAD; at.push_back(all); all += step; }
        const Row& s = R[size_t(row)]; const float a = at[size_t(row)];      // (the chosen one in sight, with its heading and a bit of its neighbours)
        slid = std::min(slid, a - 14 - (s.head ? HEAD : 0) - (row ? 40.0f : 0.0f)); slid = std::max(slid, a + tall + (row + 1 < int(R.size()) ? 40.0f : 10.0f) - ROOM); slid = std::clamp(slid, 0.0f, std::max(0.0f, all - ROOM));
        top_ = int(TOP) - 8; end_ = int(TOP + ROOM);
        for (size_t i = 0; i < R.size(); i++) {
            const float y = TOP + at[i] - slid; const bool on = int(i) == row; const Row& r = R[i]; Col ink = on ? INK : DIM; if (r.off && r.off()) { const float k = on ? 0.62f : 0.55f; ink = { ink.r * k, ink.g * k, ink.b * k }; }
            if (r.head) { text(xrf_body, 60, y - HEAD + 8, r.head, INK); stroke(76 + wide(xrf_body, r.head), y - HEAD + 30, W - 56, y - HEAD + 30, 2, LINE); }
            if (!r.value) { box(330, y, W - 660, tall, tall / 2, on ? RED : CARD); if (!on) box(330, y, W - 660, tall, tall / 2, LINE, 1, 3); text(xrf_body, W / 2, y + in, r.name, INK, 1); continue; }      // (something to do, not a setting: a button)
            box(50, y, W - 100, tall, 22, CARD, on ? 1.0f : 0.45f); if (on) box(50, y, W - 100, tall, 22, RED, 1, 4);
            fit(84, y + in, 610, r.name, ink); fit(920, y + in, 370, r.options[size_t(*r.value)], ink, 1);
            if (on) { if (*r.value > 0) arrow(716, y + tall / 2, -1, INK); if (*r.value + 1 < int(r.options.size())) arrow(1124, y + tall / 2, 1, INK); }
        }
        top_ = 0; end_ = H;
        if (all > ROOM) { box(1162, TOP + 6, 8, ROOM - 12, 4, CARD); box(1162, TOP + 6 + (ROOM - 12) * slid / all, 8, (ROOM - 12) * ROOM / all, 4, LINE); }
        const char* off = s.off ? s.off() : nullptr; const std::string say = tab == VIEW && !row && set.view == FIRST ? set.fists ? "You are your wrestler, and fight with your own hands. To use buttons instead, see the next page." : "You are your wrestler. The settings for it are on the next page." : s.help;
        help(84, 740, W - 168, off ? std::string(off) + ' ' + say : say, INK);
    }
    stroke(56, 822, W - 56, 822, 2, LINE);
    text(xrf_small, W / 2, 836, tab == CONTROLS ? "L / R trigger: other pages     Left stick: Buttons or Fists     B: close" : s_button() ? "L / R trigger: other pages     Left stick: choose     A: do it     B: close" : "L / R trigger: other pages     Left stick: choose and change     A: next     B: close", DIM, 1);
}
}
