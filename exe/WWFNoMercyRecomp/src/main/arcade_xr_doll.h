#pragma once
// The ragdoll playground's physics: one wrestler as 15 stiff parts held together at the joints. No OpenXR, no Vulkan and nothing of the
// game's here: arcade_view_openxr.cpp gives it the matrices the game draws him with and the player's hands, and draws him with what it
// gives back. (Tried without the game: b/dolltest.cpp.)
//
// Lengths are metres in the game's own axes (y up). A part's matrix is the game's: a point of the model's standing pose (row vector, game
// units, arms straight down, z to the front) x matrix = its place in the ring. All parts share that pose, so with him standing straight
// every part has the same turn, and a joint is one point that both its parts have. Joints and how far they bend were measured from the
// game's own animations (b/skel.py, b/limits.py).
//
// Position based (small steps; each step: move, put joints, limits, floor and hands right, and take the speed from how far it moved).
#include <algorithm>
#include <cmath>
#include <cstring>
namespace arcade_xr_doll {
struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
struct Q { float x = 0, y = 0, z = 0, w = 1; };
inline Q operator*(Q a, Q b) { return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z }; }
inline Q inv(Q q) { return { -q.x, -q.y, -q.z, q.w }; }
inline Q norm(Q q) { const float n = 1 / std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return { q.x * n, q.y * n, q.z * n, q.w * n }; }
inline V3 turn(Q q, V3 v) { const V3 u{ q.x, q.y, q.z }, t = cross(u, v) * 2; return v + t * q.w + cross(u, t); }
inline V3 as_vector(Q q) { if (q.w < 0) q = { -q.x, -q.y, -q.z, -q.w }; const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z); const float k = s < 1e-5f ? 2.0f : 2 * std::atan2(s, q.w) / s; return { q.x * k, q.y * k, q.z * k }; }
inline Q as_turn(V3 v) { const float a = len(v); if (a < 1e-6f) return {}; const float s = std::sin(a / 2) / a; return { v.x * s, v.y * s, v.z * s, std::cos(a / 2) }; }
inline Q turned_by(Q q, V3 v) { return norm(as_turn(v) * q); }
inline float smooth(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }

enum : int { PELVIS, CHEST, HEAD, L_THIGH, L_SHIN, L_FOOT, R_THIGH, R_SHIN, R_FOOT, L_UPPER, L_FORE, L_HAND, R_UPPER, R_FORE, R_HAND, PARTS };
struct PartShape { V3 mid; float mass, spread; int balls; float ball[3][4]; };      // (spread: how hard it is to turn, metres; evenly round, a little more than real, which keeps him calm. ball: x y z and radius, what touches the floor and what a hand takes hold of)
inline const PartShape SHAPE[PARTS] = {
    { { 0, 14, 0 }, 13, 0.13f, 3, { { 8, 8, 0, 10 }, { -8, 8, 0, 10 }, { 0, 20, 0, 11 } } },
    { { 0, 48, 2 }, 17, 0.15f, 3, { { 9, 54, 2, 10 }, { -9, 54, 2, 10 }, { 0, 40, 2, 12 } } },
    { { 0, 76, 0 }, 5, 0.11f, 1, { { 0, 77, 0, 10 } } },
    { { 9.5f, -12, 0 }, 8, 0.17f, 2, { { 9.5f, 0, 0, 8 }, { 9.5f, -31, 0, 6 } } }, { { 9, -52, 0 }, 4, 0.15f, 2, { { 9.5f, -34, 0, 6 }, { 9, -72, 0, 5 } } }, { { 9, -82, 5 }, 2, 0.09f, 2, { { 9, -84, 13, 4 }, { 9, -84, -3, 4 } } },
    { { -9.5f, -12, 0 }, 8, 0.17f, 2, { { -9.5f, 0, 0, 8 }, { -9.5f, -31, 0, 6 } } }, { { -9, -52, 0 }, 4, 0.15f, 2, { { -9.5f, -34, 0, 6 }, { -9, -72, 0, 5 } } }, { { -9, -82, 5 }, 2, 0.09f, 2, { { -9, -84, 13, 4 }, { -9, -84, -3, 4 } } },
    { { 22, 42, 0 }, 3.2f, 0.13f, 2, { { 21, 54, 0, 6 }, { 24, 31, 0, 5 } } }, { { 24, 18, 0 }, 2.2f, 0.11f, 2, { { 24, 27, 0, 4.5f }, { 24, 10, 0, 4 } } }, { { 24, -1, 0 }, 1.4f, 0.07f, 1, { { 24, -2, 0, 5 } } },
    { { -22, 42, 0 }, 3.2f, 0.13f, 2, { { -21, 54, 0, 6 }, { -24, 31, 0, 5 } } }, { { -24, 18, 0 }, 2.2f, 0.11f, 2, { { -24, 27, 0, 4.5f }, { -24, 10, 0, 4 } } }, { { -24, -1, 0 }, 1.4f, 0.07f, 1, { { -24, -2, 0, 5 } } } };
// (a joint bends in its first part's axes: lo..hi as a turn about x, y, z; or, cone > 0, the second part's own "down" stays within cone of `way`, and turns about itself by twist)
struct Joint { int a, b; V3 at, lo, hi; float cone = 0; V3 way{}; float twist = 0; };
inline const Joint JOINT[] = {
    { PELVIS, CHEST, { 0, 31, 0 }, { -0.4f, -0.6f, -0.45f }, { 0.9f, 0.6f, 0.45f } }, { CHEST, HEAD, { 0, 65, 0 }, { -0.9f, -0.9f, -0.5f }, { 0.7f, 0.9f, 0.5f } },
    { PELVIS, L_THIGH, { 7, 7, 0 }, {}, {}, 1.15f, { 0.22f, -0.6f, 0.77f }, 0.6f }, { L_THIGH, L_SHIN, { 9.5f, -31, 0 }, { 0.02f, -0.04f, -0.04f }, { 2.3f, 0.04f, 0.04f } }, { L_SHIN, L_FOOT, { 9, -74, 0 }, { -0.5f, -0.25f, -0.25f }, { 0.7f, 0.25f, 0.25f } },
    { PELVIS, R_THIGH, { -7, 7, 0 }, {}, {}, 1.15f, { -0.22f, -0.6f, 0.77f }, 0.6f }, { R_THIGH, R_SHIN, { -9.5f, -31, 0 }, { 0.02f, -0.04f, -0.04f }, { 2.3f, 0.04f, 0.04f } }, { R_SHIN, R_FOOT, { -9, -74, 0 }, { -0.5f, -0.25f, -0.25f }, { 0.7f, 0.25f, 0.25f } },
    { CHEST, L_UPPER, { 19, 56, 0 }, {}, {}, 1.75f, { 0.75f, -0.15f, 0.62f }, 1.2f }, { L_UPPER, L_FORE, { 24, 29, 0 }, { -2.2f, -0.6f, -0.15f }, { -0.03f, 0.6f, 0.15f } }, { L_FORE, L_HAND, { 24, 7, 0 }, { -0.8f, -0.6f, -0.6f }, { 0.6f, 0.6f, 0.6f } },
    { CHEST, R_UPPER, { -19, 56, 0 }, {}, {}, 1.75f, { -0.75f, -0.15f, 0.62f }, 1.2f }, { R_UPPER, R_FORE, { -24, 29, 0 }, { -2.2f, -0.6f, -0.15f }, { -0.03f, 0.6f, 0.15f } }, { R_FORE, R_HAND, { -24, 7, 0 }, { -0.8f, -0.6f, -0.6f }, { 0.6f, 0.6f, 0.6f } } };

struct World { float unit = 0.0109f, top = 90, half = 280, ropes = 232, wall = 470; };      // (metres a game unit; the mat's height and half its width, game units; where the ropes are; how far out he can get)
struct Hand { bool holds = false; int part = 0; V3 local{}, at{}, was{}, speed{}; float from = 0, arm = 0; };      // (at: where it is, metres; speed: metres a second; from: how high it was when it took hold; arm: a held arm's length from the shoulder, straight)
enum Phase { STANDS, LIMP, RISES, SETTLES, BRACED };      // (BRACED: on his feet, held or hit: his muscles keep him by the game's pose, weaker where he's held)
enum Blow { SHOVE, LIGHT, STRONG, DROP };
struct Doll {
    Phase phase = STANDS; float age = 0, still = 0, size = 0.0109f; World w; Hand hand[2]; float rise_time = 0.9f, throw_far = 1.6f, lift_at = 1e9f, lie = 0.8f, wobbly = 0, stiff_legs = 0, sway = 0, lean_long = 0; float soft[PARTS]{};      // (lift_at: how high a hand has to be to lift him off his feet, metres; wobbly: how long his legs are weak for yet)
    V3 p[PARTS], v[PARTS], o[PARTS], p0[PARTS], tp[PARTS]; Q q[PARTS], q0[PARTS], tq[PARTS];
    V3 off(int i, V3 model) const { return (model - SHAPE[i].mid) * size; }      // (a point of the model's, from the part's middle, metres)
    V3 place(int i, V3 model) const { return p[i] + turn(q[i], off(i, model)); }
    static void apart(const float* m, int i, float unit, V3& p_, Q& q_, float& size_) {
        const float s = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]); size_ = s * unit; float R[3][3]; for (int r = 0; r < 3; r++) { const float* a = m + r * 4; const float n = std::max(1e-6f, std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])); for (int c = 0; c < 3; c++) R[c][r] = a[c] / n; }
        const float t = R[0][0] + R[1][1] + R[2][2]; Q u;
        if (t > 0) { const float k = std::sqrt(t + 1) * 2; u = { (R[2][1] - R[1][2]) / k, (R[0][2] - R[2][0]) / k, (R[1][0] - R[0][1]) / k, k / 4 }; }
        else if (R[0][0] > R[1][1] && R[0][0] > R[2][2]) { const float k = std::sqrt(1 + R[0][0] - R[1][1] - R[2][2]) * 2; u = { k / 4, (R[0][1] + R[1][0]) / k, (R[0][2] + R[2][0]) / k, (R[2][1] - R[1][2]) / k }; }
        else if (R[1][1] > R[2][2]) { const float k = std::sqrt(1 + R[1][1] - R[0][0] - R[2][2]) * 2; u = { (R[0][1] + R[1][0]) / k, k / 4, (R[1][2] + R[2][1]) / k, (R[0][2] - R[2][0]) / k }; }
        else { const float k = std::sqrt(1 + R[2][2] - R[0][0] - R[1][1]) * 2; u = { (R[0][2] + R[2][0]) / k, (R[1][2] + R[2][1]) / k, k / 4, (R[1][0] - R[0][1]) / k }; }
        q_ = norm(u); const V3 c = SHAPE[i].mid; p_ = V3{ c.x * m[0] + c.y * m[4] + c.z * m[8] + m[12], c.x * m[1] + c.y * m[5] + c.z * m[9] + m[13], c.x * m[2] + c.y * m[6] + c.z * m[10] + m[14] } * unit;
    }
    void target(const float (*m)[16]) { for (int i = 0; i < PARTS; i++) { float s; apart(m[i], i, w.unit, tp[i], tq[i], s); if (i == CHEST) size = s; } }      // (the pose the game has him in, put where he's to stand)
    void matrix(int i, float* m) const {      // (his part, as the game has its matrices)
        Q r = q[i]; V3 at = p[i]; if (phase == STANDS) { r = tq[i]; at = tp[i]; }
        if (phase == SETTLES) { const float k = smooth(age / 0.25f); at = p[i] * (1 - k) + tp[i] * k; r = turned_by(q[i], as_vector(tq[i] * inv(q[i])) * k); }
        const float s = size / w.unit; const V3 ax[3] = { turn(r, { s, 0, 0 }), turn(r, { 0, s, 0 }), turn(r, { 0, 0, s }) }, c = SHAPE[i].mid; for (int k = 0; k < 3; k++) { m[k * 4] = ax[k].x; m[k * 4 + 1] = ax[k].y; m[k * 4 + 2] = ax[k].z; m[k * 4 + 3] = 0; }
        const V3 t = at * (1 / w.unit) - ax[0] * c.x - ax[1] * c.y - ax[2] * c.z; m[12] = t.x; m[13] = t.y; m[14] = t.z; m[15] = 1;
    }
    bool held() const { return hand[0].holds || hand[1].holds; }
    // How near a point is to him, metres from his skin (below 0: inside), and which part
    float reach(V3 at, int& part, V3& on) const {
        float best = 1e9f; for (int i = 0; i < PARTS; i++) { const PartShape& S = SHAPE[i]; const V3 P = phase == STANDS ? tp[i] : p[i]; const Q R = phase == STANDS ? tq[i] : q[i];
            for (int a = 0; a < S.balls; a++) { const int b = a + 1 < S.balls ? a + 1 : 0; const V3 A = P + turn(R, off(i, { S.ball[a][0], S.ball[a][1], S.ball[a][2] })), B = P + turn(R, off(i, { S.ball[b][0], S.ball[b][1], S.ball[b][2] })), d = B - A;
                const float dd = dot(d, d), t = dd > 1e-9f ? std::clamp(dot(at - A, d) / dd, 0.0f, 1.0f) : 0.0f, r = (S.ball[a][3] + (S.ball[b][3] - S.ball[a][3]) * t) * size; const V3 c = A + d * t, out = at - c; const float n = len(out);
                if (n - r < best) { best = n - r; part = i; on = n > r ? c + out * (r / n) : at; } } }
        return best;
    }
    void here() { for (int i = 0; i < PARTS; i++) { p[i] = tp[i]; q[i] = tq[i]; v[i] = o[i] = {}; } }
    void go_limp() { if (phase == STANDS) here(); phase = LIMP; age = still = wobbly = 0; }
    bool lying() const { return tp[HEAD].y - std::min(tp[L_FOOT].y, tp[R_FOOT].y) < 0.75f; }      // (the game has him on the mat)
    void settle() { if (phase != STANDS) { hand[0].holds = hand[1].holds = false; phase = SETTLES; age = 0; } }      // (into the game's own pose)
    void brace() { if (phase == LIMP || phase == RISES) return; if (phase != BRACED && lying()) { go_limp(); return; } if (phase == STANDS || phase == SETTLES) { if (phase == STANDS) here(); for (float& x : soft) x = 0; wobbly = 0; phase = BRACED; } age = lean_long = 0; }
    static bool leg(int i) { return i >= L_THIGH && i <= R_FOOT; }
    void take(int h, int part, V3 on, V3 at) {
        brace(); if (phase == RISES) go_limp(); Hand& H = hand[h]; H.holds = true; H.part = part; H.local = turn(inv(q[part]), on - p[part]); H.at = H.was = at; H.speed = {}; H.from = at.y; H.arm = 0;
        if (part >= L_UPPER) { const Joint& J = JOINT[part <= L_HAND ? 8 : 11]; H.arm = len(H.local * (1 / size) + SHAPE[part].mid - J.at) * size; }
    }
    void let_go(int h) {      // (thrown further than the hand really threw him, all of him, not just the part that was held)
        Hand& H = hand[h]; if (!H.holds) return; H.holds = false; still = 0; age = 0; const float s = len(H.speed); if (phase == BRACED) { if (s < 3.2f || hand[1 - h].holds) return; go_limp(); } if (s < 1.4f || hand[1 - h].holds) return;
        const float much = throw_far * std::min(1.0f, (s - 1.4f) / 1.2f + 0.35f); V3 go = H.speed * much; const float n = len(go); if (n > 13) go = go * (13 / n); for (int i = 0; i < PARTS; i++) v[i] = v[i] * 0.35f + go * (i == H.part ? 1.0f : 0.85f);
    }
    // A blow: where, how the fist goes, and how hard (metres a second, with what running adds). A strong one makes his legs weak for a while;
    // a very strong one, or another strong one then, takes them away.
    Blow strike(int part, V3 how, float force, float strong) {
        const Blow b = force >= strong * 1.55f || (force >= strong && wobbly > 0.15f) ? DROP : force >= strong ? STRONG : force >= 1.8f ? LIGHT : SHOVE; brace(); const float n = len(how); const V3 u = n > 1e-4f ? how * (1 / n) : V3{}, flat{ u.x, 0, u.z };
        const float give = std::min(force, 9.0f) * std::min(1.0f, 5 / SHAPE[part].mass); v[part] = v[part] + u * (give * (b == LIGHT || b == SHOVE ? 1.3f : 0.6f)); if (part != CHEST && !leg(part)) v[CHEST] = v[CHEST] + flat * (force * 0.12f); soft[part] = std::max(soft[part], b == SHOVE ? 0.5f : 0.95f); for (const Joint& J : JOINT) if (J.a == part || J.b == part) { const int c = J.a == part ? J.b : J.a; if (!leg(c)) soft[c] = std::max(soft[c], b == SHOVE ? 0.3f : b == LIGHT ? 0.5f : 0.8f); }
        if (phase != BRACED) { if (b >= STRONG) { go_limp(); for (V3& x : v) x = x + u * (force * 0.25f); } return b; }
        if (b == STRONG) { wobbly = 1.8f; for (int i : { int(CHEST), int(HEAD), int(PELVIS) }) v[i] = v[i] + flat * (force * 0.22f); }
        if (b == DROP) { go_limp(); const float k = std::min(force, 10.0f); for (int i = 0; i < PARTS; i++) v[i] = v[i] + (leg(i) ? flat * (part <= PELVIS || leg(part) ? 0.45f * k : -0.22f * k) + V3{ 0, 0.12f * k, 0 } : flat * (0.42f * k)); }      // (hit high, his legs go out from under him, the other way)
        return b;
    }
    V3 lean() const { const V3 a = (p[CHEST] - tp[CHEST]) * 0.4f + (p[PELVIS] - tp[PELVIS]) * 0.6f; return { a.x, 0, a.z }; }      // (how far he's pulled from over his feet)
    void strength(float* m) const {      // (of each part's muscles, 0..1)
        for (int i = 0; i < PARTS; i++) m[i] = i == L_FOOT || i == R_FOOT ? 1.0f : leg(i) ? 0.75f : i >= L_UPPER ? 0.45f : 0.65f;
        for (const Hand& H : hand) if (H.holds) { const int i = H.part; auto weak = [&](int c, float x) { m[c] = std::min(m[c], x); };
            if (i >= L_UPPER) { const int a = i <= L_HAND ? L_UPPER : R_UPPER; for (int c = 0; c < 3; c++) weak(a + c, 0.02f); weak(CHEST, 0.3f); weak(HEAD, 0.4f); }
            else if (i == HEAD) { weak(HEAD, 0); weak(CHEST, 0.22f); weak(PELVIS, 0.5f); } else if (i == CHEST) { weak(CHEST, 0); weak(HEAD, 0.2f); weak(PELVIS, 0.4f); for (int c = L_UPPER; c < PARTS; c++) weak(c, 0.12f); }
            else if (i == PELVIS) { weak(PELVIS, 0.05f); weak(CHEST, 0.3f); } else { const int a = i <= L_FOOT ? L_THIGH : R_THIGH; for (int c = 0; c < 3; c++) weak(a + c, 0.02f); } }
        const float w_ = std::min(1.0f, wobbly * 1.5f); for (int i = 0; i < PARTS; i++) m[i] *= (1 - 0.97f * soft[i]) * (1 - (i == L_FOOT || i == R_FOOT ? 0.2f : leg(i) || i == PELVIS ? 0.55f : 0.4f) * w_);
    }
    bool lifted() const {      // (a hand above lift_at that has raised him; an arm first has to be stretched)
        for (const Hand& H : hand) if (H.holds) { if (leg(H.part)) { if (H.at.y - H.from > 0.35f) return true; continue; } if (H.at.y < lift_at || H.at.y - H.from < 0.25f) continue; if (H.arm > 0) { const Joint& J = JOINT[H.part <= L_HAND ? 8 : 11]; if (len(H.at - place(CHEST, J.at)) < H.arm * 0.97f || H.at.y - H.arm * 0.8f < p[CHEST].y) continue; } return true; }
        return false;
    }
    bool may_rise() const { return phase == LIMP && !held() && (still > lie || age > 4 + lie); }
    void rise() { phase = RISES; age = 0; }
    // ---- a step
    static float ease(int i, V3 r, V3 n) { const float m = SHAPE[i].mass, I = m * SHAPE[i].spread * SHAPE[i].spread; const V3 c = cross(r, n); return 1 / m + dot(c, c) / I; }
    void push(int i, V3 r, V3 j) { const float m = SHAPE[i].mass, I = m * SHAPE[i].spread * SHAPE[i].spread; p[i] = p[i] + j * (1 / m); q[i] = turned_by(q[i], cross(r, j) * (1 / I)); }
    void twist(int a, int b, V3 d, float k) { const float wa = 1 / (SHAPE[a].mass * SHAPE[a].spread * SHAPE[a].spread), wb = 1 / (SHAPE[b].mass * SHAPE[b].spread * SHAPE[b].spread); q[a] = turned_by(q[a], d * (-k * wa / (wa + wb))); q[b] = turned_by(q[b], d * (k * wb / (wa + wb))); }      // (b turned by d against a)
    void limits() {
        for (const Joint& J : JOINT) {
            const Q rel = inv(q[J.a]) * q[J.b];
            if (J.cone <= 0) { const V3 r = as_vector(rel), c{ std::clamp(r.x, J.lo.x, J.hi.x), std::clamp(r.y, J.lo.y, J.hi.y), std::clamp(r.z, J.lo.z, J.hi.z) }; if (len(r - c) < 1e-4f) continue; twist(J.a, J.b, turn(q[J.a], as_vector(as_turn(c) * inv(rel))), 0.5f); continue; }
            const V3 d = turn(rel, { 0, -1, 0 }), way = J.way * (1 / len(J.way)); const float a = std::acos(std::clamp(dot(d, way), -1.0f, 1.0f));
            if (a > J.cone) { V3 x = cross(d, way); const float n = len(x); if (n > 1e-4f) twist(J.a, J.b, turn(q[J.a], x * ((a - J.cone) / n)), 0.5f); }
            const float n = std::sqrt(rel.y * rel.y + rel.w * rel.w); if (n > 0.35f) { float t = 2 * std::atan2(rel.y, rel.w); if (t > 3.14159f) t -= 6.28319f; if (t < -3.14159f) t += 6.28319f; const float over = t - std::clamp(t, -J.twist, J.twist); if (over) twist(J.a, J.b, turn(q[J.b], { 0, -over, 0 }), 0.3f); }
        }
    }
    void joints() { for (const Joint& J : JOINT) { const V3 ra = turn(q[J.a], off(J.a, J.at)), rb = turn(q[J.b], off(J.b, J.at)), d = p[J.b] + rb - p[J.a] - ra; const float n = len(d); if (n < 1e-6f) continue; const V3 u = d * (1 / n), j = u * (n / (ease(J.a, ra, u) + ease(J.b, rb, u))); push(J.a, ra, j); push(J.b, rb, j * -1); } }
    void legs(float k) {      // (carried: his legs hang straight, and stiff, but not one that's held)
        for (int n = 2; n < 8; n++) { const Joint& J = JOINT[n]; const bool left = n < 5; bool free_ = false; for (const Hand& H : hand) free_ |= H.holds && leg(H.part) && (H.part <= L_FOOT) == left; if (!free_) twist(J.a, J.b, turn(q[J.a], as_vector(as_turn({ n == 3 || n == 6 ? 0.12f : 0.0f, 0, 0 }) * inv(inv(q[J.a]) * q[J.b]))), k); }
    }
    void hands(float h, float t) {
        for (Hand& H : hand) if (H.holds) { const int i = H.part; const V3 r = turn(q[i], H.local), at = H.was + (H.at - H.was) * t, d = at - p[i] - r; const float n = len(d); if (n < 1e-5f) continue; const V3 u = d * (1 / n); push(i, r, u * (n / (ease(i, r, u) + 1 / (14000 * h * h)))); }      // (a strong spring: he lags a little behind the hand, which is his weight)
    }
    bool touches = false; float hit = 0;      // (hit: how fast he struck the floor in this step, for the sound and the buzz)
    void bump(int i, V3 r, V3 n, float deep, float h) {
        push(i, r, n * (deep / ease(i, r, n))); const V3 now = p[i] + turn(q[i], turn(inv(q[i]), r)), before = p0[i] + turn(q0[i], turn(inv(q[i]), r)); V3 s = now - before; hit = std::max(hit, -dot(v[i], n)); s = s - n * dot(s, n); const float l = len(s);
        if (l > 1e-6f) { const V3 u = s * (-1 / l); push(i, r, u * (std::min(l, 0.7f * deep + 0.02f * h) / ease(i, r, u))); } touches = true;
    }
    void floor(float h) {
        const float T = w.top * w.unit, H = w.half * w.unit, W = w.wall * w.unit;
        for (int i = 0; i < PARTS; i++) for (int b = 0; b < SHAPE[i].balls; b++) {
            const float* B = SHAPE[i].ball[b]; const float R = B[3] * size; V3 r = turn(q[i], off(i, { B[0], B[1], B[2] })), c = p[i] + r; const V3 before = p0[i] + turn(q0[i], off(i, { B[0], B[1], B[2] }));
            const bool over = std::fabs(c.x) < H && std::fabs(c.z) < H, near_ = std::fabs(c.x) < H + R && std::fabs(c.z) < H + R;
            if (over && before.y > T - 0.08f) { if (c.y < T + R) bump(i, r - V3{ 0, R, 0 }, { 0, 1, 0 }, T + R - c.y, h); }
            else if (near_ && c.y < T - 0.02f) { const bool x = std::fabs(c.x) > std::fabs(c.z); const V3 n = x ? V3{ c.x > 0 ? 1.0f : -1.0f, 0, 0 } : V3{ 0, 0, c.z > 0 ? 1.0f : -1.0f }; bump(i, r, n, std::min(0.05f, H + R - std::max(std::fabs(c.x), std::fabs(c.z))), h); }
            r = turn(q[i], off(i, { B[0], B[1], B[2] })); c = p[i] + r; if (c.y < R) bump(i, r - V3{ 0, R, 0 }, { 0, 1, 0 }, R - c.y, h);
            if (std::fabs(c.x) > W - R) bump(i, r, { c.x > 0 ? -1.0f : 1.0f, 0, 0 }, std::fabs(c.x) - W + R, h); if (std::fabs(c.z) > W - R) bump(i, r, { 0, 0, c.z > 0 ? -1.0f : 1.0f }, std::fabs(c.z) - W + R, h);
        }
    }
    void step(float dt) {
        hit = 0; if (dt <= 0) return; dt = std::min(dt, 0.04f); if (phase == STANDS) return; age += dt; if (phase == SETTLES) { if (age > 0.25f) phase = STANDS; return; }
        float m[PARTS]{}; V3 lead{}; if (phase == BRACED) {
            if (lifted()) { go_limp(); stiff_legs = 1; } else {
                strength(m); wobbly = std::max(0.0f, wobbly - dt); sway += dt; for (float& x : soft) x *= std::exp(-dt / 0.28f); const float l = len(lean()), a = 0.09f * std::min(1.0f, wobbly * 1.5f); lead = { a * std::sin(sway * 5.1f), 0, a * std::sin(sway * 3.7f + 1) };
                lean_long = l > 0.34f ? lean_long + dt : 0; if (l > 0.55f || lean_long > 0.35f) go_limp();      // (pulled or knocked too far over his feet: he falls)
            }
        }
        stiff_legs = phase == LIMP && held() ? std::min(1.0f, stiff_legs + dt * 5) : std::max(0.0f, stiff_legs - dt * 3);
        const int n = std::max(4, int(dt * 800 + 0.5f)); const float h = dt / float(n), fast = 1 / std::max(0.2f, rise_time);
        for (int k = 0; k < n; k++) {
            touches = false; const float at = phase == RISES ? age - dt + h * float(k) : 0;
            for (int i = 0; i < PARTS; i++) {
                float pull = 0; if (phase == RISES) {      // (his muscles: head and chest first, as if by strings, the arms and legs after them; loose, so he sways, then firmer)
                    const float t = at * fast; pull = i <= CHEST || i == HEAD ? smooth(t * 1.5f) : smooth(t * 1.3f - 0.25f); const float k0 = 7 + 5 * fast, stiff = k0 * k0 * pull, damp = 2 * (t > 1 ? 0.9f : 0.3f) * k0 * pull; V3 e = tp[i] - p[i]; const float l = len(e); if (l > 0.7f) e = e * (0.7f / l);
                    v[i] = v[i] + (e * stiff - v[i] * damp) * h; o[i] = o[i] + (as_vector(tq[i] * inv(q[i])) * stiff - o[i] * damp) * h;
                }
                if (phase == BRACED) { pull = m[i]; const float k0 = 15, stiff = k0 * k0 * pull, damp = 1.5f * k0 * pull; const float up = std::clamp((tp[i].y - tp[L_FOOT].y) / 1.2f, 0.0f, 1.2f); V3 e = tp[i] + lead * up - p[i]; const float l = len(e); if (l > 0.5f) e = e * (0.5f / l);
                    v[i] = v[i] + (e * stiff - v[i] * damp) * h; o[i] = o[i] + (as_vector(tq[i] * inv(q[i])) * stiff - o[i] * damp) * h; }
                if (!held() && phase != BRACED) {      // (the ropes: they give, and throw him back)
                    const float U = w.unit, R = w.ropes * U, y = p[i].y; if (y > (w.top + 25) * U && y < (w.top + 128) * U) for (int c = 0; c < 2; c++) { float& vel = c ? v[i].z : v[i].x; const float x = c ? p[i].z : p[i].x, in = std::fabs(x) - R; if (in > 0 && in < 42 * U && std::fabs(c ? p[i].x : p[i].z) < R + 42 * U) vel -= std::copysign(in * 420 * h, x); }
                }
                v[i].y -= 8.0f * (1 - pull) * h; v[i] = v[i] * (1 - 0.15f * h); o[i] = o[i] * (1 - 1.2f * h); const float s = len(v[i]), u = len(o[i]); if (s > 16) v[i] = v[i] * (16 / s); if (u > 25) o[i] = o[i] * (25 / u);
                p0[i] = p[i]; q0[i] = q[i]; p[i] = p[i] + v[i] * h; q[i] = turned_by(q[i], o[i] * h);
            }
            const float t = float(k + 1) / float(n); for (int r = 0; r < 2; r++) { if (r == 0) hands(h, t); joints(); if (phase == LIMP || r == 0) limits(); } if (stiff_legs > 0 && phase == LIMP) legs(0.05f * stiff_legs); floor(h); joints();
            for (int i = 0; i < PARTS; i++) { v[i] = (p[i] - p0[i]) * (1 / h); o[i] = as_vector(q[i] * inv(q0[i])) * (1 / h); }
            for (const Joint& J : JOINT) { const V3 d = (o[J.b] - o[J.a]) * std::min(0.5f, 5.0f * h); const float ia = SHAPE[J.a].mass * SHAPE[J.a].spread * SHAPE[J.a].spread, ib = SHAPE[J.b].mass * SHAPE[J.b].spread * SHAPE[J.b].spread; o[J.a] = o[J.a] + d * (ib / (ia + ib)); o[J.b] = o[J.b] - d * (ia / (ia + ib)); }      // (joints that aren't oiled)
            for (Hand& H : hand) if (H.holds) { const V3 e = (H.at - H.was) * (1 / dt) - v[H.part]; v[H.part] = v[H.part] + e * std::min(0.5f, 8 * h); }
            if (touches && !held()) for (int i = 0; i < PARTS; i++) { v[i] = v[i] * (1 - 2.5f * h); o[i] = o[i] * (1 - 4 * h); }
        }
        for (Hand& H : hand) H.was = H.at;
        float most = 0, off_ = 0, core = 0; bool ok = true; for (int i = 0; i < PARTS; i++) { most = std::max(most, len(v[i])); if (i <= HEAD) core = std::max(core, len(v[i])); off_ = std::max(off_, len(tp[i] - p[i])); ok &= std::isfinite(p[i].x + p[i].y + p[i].z + q[i].x + q[i].y + q[i].z + q[i].w) && len(p[i]) < 60; }
        if (!ok) { phase = STANDS; hand[0].holds = hand[1].holds = false; return; }
        if (phase == BRACED && !held() && wobbly <= 0 && ((off_ < 0.07f && most < 0.5f && age > 0.3f) || age > 3)) { phase = SETTLES; age = 0; }
        still = phase == LIMP && !held() && core < 0.6f ? still + dt : 0;      // (a leg may still be sinking to the floor)
        if (phase == RISES && ((age > rise_time * 1.1f && off_ < 0.06f && most < 0.5f) || age > rise_time * 1.5f + 0.7f)) { phase = SETTLES; age = 0; }
    }
};
}
