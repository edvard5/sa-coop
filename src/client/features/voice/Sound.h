#pragma once
// How a voice sounds here: its volume by distance, the phone's narrow band, and the phone's own tones. No engine:
// header-only for its unit test.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace coop::voice {

constexpr int kSampleRate = 48000;

// [voice] proximity. 1 is what it says since 20.12.2026: the voice is gone at 60 m and in another interior. It used to stop
// at 35 % at 80 m, so a player across the map was heard as well as one down the street, and every coop.ini had it written.
// 2 (the silent one of 0.3.5) is the same now. The old one, for those who want it, is 3.
enum Proximity { PROX_OFF = 0, PROX_NEAR = 1, PROX_NEAR_OLD = 2, PROX_RADIO = 3 };

// placed: where that player is is known
inline float Gain(int mode, bool placed, bool sameArea, float metres) {
    if (mode == PROX_OFF) return 1.0f;
    if (mode == PROX_RADIO) return placed ? std::clamp(1.0f - (metres - 15.0f) / 65.0f, 0.35f, 1.0f) : 1.0f;
    if (!placed || !sameArea) return 0.0f;
    // full up to 10 m, then down to nothing at 60; squared, since half the samples' size is far from half as loud
    float t = std::clamp(1.0f - (metres - 10.0f) / 50.0f, 0.0f, 1.0f);
    return t * t;
}

// How well the one who talks is heard by the one who listens over the phone call a-b, 0..1. Into an end goes its own
// player, and with its speaker on whoever stands by it; out of the other end the same way. near(x, y): the voice's volume
// from one to the other in the open.
template <class Near>
float Over(uint8_t a, uint8_t b, bool speakerA, bool speakerB, uint8_t talks, uint8_t listens, Near near_) {
    auto at = [&](uint8_t who, uint8_t end, bool speaker) { return who == end ? 1.0f : speaker ? near_(who, end) : 0.0f; };
    float there = at(talks, a, speakerA) * at(listens, b, speakerB), back = at(talks, b, speakerB) * at(listens, a, speakerA);
    // not a voice back to its own end: the two ends' own players are never each other's bystanders
    if (talks == b || listens == a) there = 0.0f;
    if (talks == a || listens == b) back = 0.0f;
    return std::max(there, back);
}

// Louder than the player sent it: up to 0.6 of full scale as it is, then bent towards full scale. The clamp below 100 %
// never cuts (the sender's samples are in range), above it a hard cut crackled.
inline int16_t Limited(float v) {
    constexpr float kKnee = 0.6f * 32767.0f, kRoom = 32767.0f - kKnee;
    float a = std::fabs(v);
    if (a <= kKnee) return (int16_t)v;
    float out = kKnee + kRoom * std::tanh((a - kKnee) / kRoom);
    return (int16_t)(v < 0.0f ? -out : out);
}

constexpr float kSfxFloor = 0.1f;  // the voices are no quieter than this however quiet the game's sounds are

// a second order filter (the RBJ cookbook's)
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    static Biquad Make(bool high, float hz) {
        float w = 6.2831853f * hz / kSampleRate, c = std::cos(w), alpha = std::sin(w) / (2.0f * 0.7071f), a0 = 1.0f + alpha;
        float side = high ? (1.0f + c) / 2.0f : (1.0f - c) / 2.0f;
        Biquad q;
        q.b0 = q.b2 = side / a0;
        q.b1 = (high ? -(1.0f + c) : 1.0f - c) / a0;
        q.a1 = -2.0f * c / a0;
        q.a2 = (1.0f - alpha) / a0;
        return q;
    }
    float Run(float x) {
        float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        return y;
    }
};

// what a phone lets through: 300 to 3400 Hz
struct PhoneBand {
    Biquad high = Biquad::Make(true, 300.0f), low = Biquad::Make(false, 3400.0f);
    float Run(float x) { return low.Run(high.Run(x)); }
};

// Sample n of the phone's tones, -1..1. The ring: two short trills, then a pause, every 2.4 s. The one the caller hears: a
// 425 Hz tone of a second every 4 s.
inline float RingSample(uint32_t n) {
    uint32_t ms = (uint32_t)((uint64_t)n * 1000 / kSampleRate) % 2400, in = ms % 600;
    if (ms >= 1200 || in >= 400) return 0.0f;
    float hz = (in / 40) % 2 ? 1325.0f : 1050.0f  /* whole waves in 40 ms: no click */, edge = std::min({1.0f, (float)in / 8.0f, (float)(400 - in) / 8.0f});
    return 0.30f * edge * std::sin(6.2831853f * hz * (float)(n % kSampleRate) / kSampleRate);
}
inline float RingbackSample(uint32_t n) {
    uint32_t ms = (uint32_t)((uint64_t)n * 1000 / kSampleRate) % 4000;
    if (ms >= 1000) return 0.0f;
    float edge = std::min({1.0f, (float)ms / 10.0f, (float)(1000 - ms) / 10.0f});
    return 0.12f * edge * std::sin(6.2831853f * 425.0f * (float)(n % kSampleRate) / kSampleRate);
}

}  // namespace coop::voice
