// 3D sound: the game's finished stereo mix played as two loudspeakers standing at the ring, heard from where the player's head is.
// (The game mixes all its sounds into two channels itself, so this places the whole mix, not each hit on its own.)
#include "arcade_xr.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
namespace {
std::mutex m; ArcadeXrEars want{};
struct Gain { float dry, g[2][2], delay[2][2], soft[2][2]; };      // ([loudspeaker][ear]: how loud, how late (samples), how dull 0-1)
Gain goal(const ArcadeXrEars& e, float rate) {
    Gain o{}; o.dry = e.on ? 0.0f : 1.0f;
    for (int s = 0; s < 2; s++) {
        const float x = e.at[s][0], y = e.at[s][1], z = e.at[s][2], d = std::max(0.05f, std::sqrt(x * x + y * y + z * z));     // (x: to the right, z: ahead)
        const float side = x / d, back = std::clamp(-z / d, 0.0f, 1.0f), near_ = std::clamp(std::pow(e.ref / d, 0.7f), 0.3f, 1.25f);
        for (int ear = 0; ear < 2; ear++) {
            const float p = ear ? side : -side;      // (1: straight at this ear)
            o.g[s][ear] = e.on ? 0.85f * near_ * std::sqrt(0.5f * (1 + 0.85f * p)) : 0; o.delay[s][ear] = std::max(0.0f, -p) * 0.00066f * rate; o.soft[s][ear] = std::clamp(std::max(0.0f, -p) * 0.75f + back * 0.25f, 0.0f, 0.85f);
        }
    }
    return o;
}
}
void arcade_xr_ears(const ArcadeXrEars& e) { std::lock_guard<std::mutex> l(m); want = e; }
// Hulking up, made here: a hum that climbs as his fists shake, then angels (a chord of voices, each three a hair out of tune, through an "aah") for as long as he has the power
static std::atomic<float> hum_charge{ 0 }; static std::atomic<bool> hum_on{ false };
void arcade_xr_hum(float charge, bool on) { hum_charge = charge; hum_on = on; }
static void hum(int16_t* buf, size_t frames, float rate) {
    static float loud = 0, high = 0, choir = 0, long_ = 9, ph = 0, trem = 0, vib = 0, v[12]{}, low[2]{}; const float want = hum_charge; const bool on = hum_on;
    if (!on && want <= 0 && loud < 0.001f && choir < 0.001f) { long_ = 9; return; } static bool was; if (on && !was) long_ = 0; was = on; static const float N[4] = { 261.6f, 392.0f, 523.3f, 659.3f }; const float tau = 6.2831853f;
    for (size_t i = 0; i < frames; i++) {
        long_ += 1 / rate; loud += (want - loud) * (6 / rate); high += (want - high) * (5 / rate); const float swell = on ? 0.30f + 0.70f * std::exp(-std::max(0.0f, long_ - 1.2f) * 1.6f) : 0.0f; choir += (swell - choir) * ((on ? 9 : 5) / rate);
        ph = std::fmod(ph + (70 + 190 * high) / rate, 1.0f); trem = std::fmod(trem + (6 + 8 * high) / rate, 1.0f); vib = std::fmod(vib + 5.2f / rate, 1.0f);
        const float h = (std::sin(ph * tau) + 0.5f * std::sin(ph * 2 * tau) + 0.3f * std::sin(ph * 3 * tau)) * loud * (0.75f + 0.25f * std::sin(trem * tau)) * 3200; float side[2] = { h, h };
        if (choir > 0.0005f) { const float bend = 1 + 0.006f * std::sin(vib * tau); for (int k = 0; k < 12; k++) { v[k] = std::fmod(v[k] + N[k / 3] * bend * (1 + 0.004f * float(k % 3 - 1)) / rate, 1.0f); const float s = std::sin(v[k] * tau), w = (s + 0.45f * std::sin(v[k] * 2 * tau) + 0.22f * std::sin(v[k] * 3 * tau)) * choir * 700; side[0] += w * (k % 3 == 0 ? 1.3f : 0.8f); side[1] += w * (k % 3 == 2 ? 1.3f : 0.8f); } }
        for (int c = 0; c < 2; c++) { low[c] += (side[c] - low[c]) * 0.35f; int16_t& o = buf[i * 2 + size_t(c)]; o = int16_t(std::lround(std::clamp(float(o) + low[c], -32768.0f, 32767.0f))); }
    }
}
void arcade_xr_sound(int16_t* buf, size_t frames, uint32_t rate) {      // (left, right)
    hum(buf, frames, float(rate));
    static Gain now{ 1, {}, {}, {} }; static float line[2][128]{}, low[2][2]{}; static unsigned at = 0;
    ArcadeXrEars e; { std::lock_guard<std::mutex> l(m); e = want; }
    const Gain to = goal(e, float(rate)); if (!frames || (now.dry == 1 && to.dry == 1)) return;
    const Gain from = now; const float n = 1.0f / float(frames);      // (from the last place to this one over the batch: no clicks)
    for (size_t i = 0; i < frames; i++) {
        const float k = float(i + 1) * n; auto mix = [&](float a, float b) { return a + (b - a) * k; };
        for (int s = 0; s < 2; s++) line[s][at & 127] = buf[i * 2 + size_t(s)];
        for (int ear = 0; ear < 2; ear++) {
            float o = float(buf[i * 2 + size_t(ear)]) * mix(from.dry, to.dry);
            for (int s = 0; s < 2; s++) {
                const float d = mix(from.delay[s][ear], to.delay[s][ear]); const unsigned w = unsigned(d); const float f = d - float(w);
                const float v = line[s][(at - w) & 127] * (1 - f) + line[s][(at - w - 1) & 127] * f; float& q = low[s][ear]; q += (v - q) * (1 - mix(from.soft[s][ear], to.soft[s][ear])); o += q * mix(from.g[s][ear], to.g[s][ear]);
            }
            buf[i * 2 + size_t(ear)] = int16_t(std::lround(std::clamp(o, -32768.0f, 32767.0f)));
        }
        at++;
    }
    now = to;
}
