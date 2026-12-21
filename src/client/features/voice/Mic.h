#pragma once
// From the microphone to the network and back: the noise suppression (RNNoise), the voice activation and the codec (Opus,
// 48 kHz mono, 20 ms frames). No engine: header-only for its unit test. One thread at a time for each object.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <memory>
#include <utility>
#include <vector>

#include "features/voice/Sound.h"
#include <opus.h>
#include <rnnoise.h>

namespace coop::voice {

constexpr int kFrame = kSampleRate / 50;  // 20 ms
constexpr float kQuietDb = -90.0f;        // the bottom of the levels
using Frame = std::array<int16_t, kFrame>;
using Packet = std::vector<uint8_t>;

enum class Talk : uint8_t { Silent, Open, Activated };  // nothing is sent, all is, a voice is

// The voice activation, a step a frame. It opens at the level set and stays open while the voice is no more than 8 dB
// under it, and 400 ms longer: the ends of words and the gaps between them are quiet.
struct Gate {
    static constexpr int kHold = 20;
    static constexpr float kUnder = 8.0f;
    int left = 0;
    bool Step(float db, float openDb, bool voice) {
        if (voice && db >= (left ? openDb - kUnder : openDb)) left = kHold;
        else if (left) --left;
        return left > 0;
    }
};

// full scale is 0
inline float Decibels(const float* x, int n) {
    double e = 0;
    for (int i = 0; i < n; ++i) e += (double)x[i] * x[i];
    return std::max(kQuietDb, (float)(10.0 * std::log10(e / n / (32768.0 * 32768.0) + 1e-12)));
}

// Every player's voice at one loudness, whatever its microphone and how near it is: the mean power of its speech alone over
// the last seconds is brought to kTargetDb. Noise and pauses change nothing, so they are not pulled up.
class Leveler {
public:
    static constexpr float kTargetDb = -20.0f, kMostDb = 20.0f, kLeastDb = -15.0f;
    // x: a frame; voice: there is one in it
    void Run(float* x, int n, bool voice) {
        if (voice) {
            double e = 0;
            for (int i = 0; i < n; ++i) e += (double)x[i] * x[i];
            m_frames = std::min(m_frames + 1.0f, kFrames);  // fast at first, then over two seconds of speech
            m_power += ((float)(e / n / (32768.0 * 32768.0)) - m_power) / m_frames;
        }
        float db = std::clamp(kTargetDb - 10.0f * std::log10(m_power + 1e-9f), kLeastDb, kMostDb), to = std::pow(10.0f, db / 20.0f);
        for (int i = 0; i < n; ++i) x[i] *= m_gain + (to - m_gain) * (float)(i + 1) / n;
        m_gain = to;
    }

private:
    static constexpr float kFrames = 100.0f;
    float m_frames = 10.0f, m_power = 0.01f, m_gain = 1.0f;  // begins as a voice of the target's loudness
};

struct MicSettings {
    Talk talk = Talk::Silent;
    bool clean = true;      // the noise suppression
    float gain = 1.0f;      // over the loudness all have
    float openDb = -45.0f;  // the voice activation's level
    int kbit = 96;
};

class Mic {
public:
    // a captured frame: what is to be sent now, oldest first (none while silent)
    std::vector<Packet> Process(const Frame& in, const MicSettings& set) {
        float x[kFrame];
        std::copy(in.begin(), in.end(), x);
        float heard = Clean(x, set.clean);
        // a word's start in the frame's second half is as loud as one that fills it
        m_level = std::max(Decibels(x, kFrame / 2), Decibels(x + kFrame / 2, kFrame / 2));
        if (set.talk != Talk::Activated) m_gate = {}, m_before.clear();
        bool open = set.talk == Talk::Open || (set.talk == Talk::Activated && m_gate.Step(m_level, set.openDb, heard > 0.5f || !set.clean));
        m_leveler.Run(x, kFrame, heard > 0.6f && m_level > -60.0f);
        for (float& v : x) v *= set.gain;
        std::vector<Packet> out;
        if (open || m_open) {
            // the frames before the one that opened it: a word starts quieter than it goes on. They come at once and fill the
            // listener's buffer, which would wait for as many anyway.
            bool fadeIn = !m_open;
            if (open)
                for (Frame& f : m_before) Encode(f, std::exchange(fadeIn, false), false, set.kbit, out);
            m_before.clear();
            Encode(Samples(x), fadeIn, !open, set.kbit, out);  // the last one fades out: a cut clicks
        } else if (set.talk == Talk::Activated) {
            m_before.push_back(Samples(x));
            if (m_before.size() > kBefore) m_before.pop_front();
        }
        m_open = open;
        return out;
    }

    float Level() const { return m_level; }  // the last frame's, as the voice activation sees it, dB
    bool Open() const { return m_open; }

private:
    static constexpr size_t kBefore = 3;

    static Frame Samples(const float* x) {
        Frame f;
        for (int i = 0; i < kFrame; ++i) f[i] = Limited(x[i]);
        return f;
    }

    // How surely there is a voice, 0..1. apply: the noise goes from x too
    float Clean(float* x, bool apply) {
        if (!m_clean) m_clean.reset(rnnoise_create(nullptr));
        if (!m_clean) return 1.0f;
        static_assert(kFrame == 960);  // RNNoise's frame is 480 samples at 48 kHz
        float voice = 0.0f;
        for (int at = 0; at < kFrame; at += 480) {
            float y[480];
            voice = std::max(voice, rnnoise_process_frame(m_clean.get(), y, x + at));
            if (apply) std::copy(y, y + 480, x + at);
        }
        return voice;
    }

    void Encode(Frame f, bool fadeIn, bool fadeOut, int kbit, std::vector<Packet>& out) {
        if (fadeIn || fadeOut)
            for (int i = 0; i < kFrame; ++i) f[i] = (int16_t)(f[i] * (float)(fadeIn ? i : kFrame - 1 - i) / (kFrame - 1));
        if (!m_enc) {
            int err = 0;
            m_enc.reset(opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &err));
            if (!m_enc) return;
            opus_encoder_ctl(m_enc.get(), OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
            opus_encoder_ctl(m_enc.get(), OPUS_SET_PACKET_LOSS_PERC(5));
            opus_encoder_ctl(m_enc.get(), OPUS_SET_INBAND_FEC(1));
        }
        if (kbit != m_kbit) opus_encoder_ctl(m_enc.get(), OPUS_SET_BITRATE(1000 * (m_kbit = kbit)));
        Packet p(kMaxPacket);
        int n = opus_encode(m_enc.get(), f.data(), kFrame, p.data(), (opus_int32)p.size());
        if (n <= 0) return;
        p.resize((size_t)n);
        out.push_back(std::move(p));
    }

    static constexpr size_t kMaxPacket = 500;  // fits a relay's datagrams (Net.h, kRelayMtu)
    struct Free {
        void operator()(OpusEncoder* e) const { opus_encoder_destroy(e); }
        void operator()(DenoiseState* d) const { rnnoise_destroy(d); }
    };
    std::unique_ptr<OpusEncoder, Free> m_enc;
    std::unique_ptr<DenoiseState, Free> m_clean;
    Gate m_gate;
    Leveler m_leveler;
    std::deque<Frame> m_before;
    float m_level = kQuietDb;
    bool m_open = false;
    int m_kbit = 0;
};

// the other end of one player's voice
class Ear {
public:
    // lost: the frames missing before this one, made up from what was heard. False: not a voice frame.
    bool Hear(const uint8_t* data, size_t size, int lost, std::vector<Frame>& out) {
        if (!size || opus_packet_get_nb_samples(data, (opus_int32)size, kSampleRate) != kFrame) return false;
        if (!m_dec) {
            int err = 0;
            m_dec.reset(opus_decoder_create(kSampleRate, 1, &err));
            if (!m_dec) return false;
        }
        Frame f;
        for (; lost > 0; --lost) {  // the last of them may be in this packet, roughly (at the low bit rates)
            bool copy = lost == 1;
            if (opus_decode(m_dec.get(), copy ? data : nullptr, copy ? (opus_int32)size : 0, f.data(), kFrame, copy) == kFrame) out.push_back(f);
        }
        if (opus_decode(m_dec.get(), data, (opus_int32)size, f.data(), kFrame, 0) != kFrame) return false;
        out.push_back(f);
        return true;
    }

private:
    struct Free {
        void operator()(OpusDecoder* d) const { opus_decoder_destroy(d); }
    };
    std::unique_ptr<OpusDecoder, Free> m_dec;
};

}  // namespace coop::voice
