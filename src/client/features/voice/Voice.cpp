// Voice chat: capture with WinMM (push to talk, voice activation or always on), 48 kHz mono, 20 ms frames, cleaned of noise
// (RNNoise) and sent in Opus (Mic.h), unreliable, on the voice channel. Every remote player gets its own waveOut stream
// with a small jitter buffer; the volume fades with distance (Sound.h). The player ours talks to on the phone is heard at any
// distance, through a phone's narrow band, and the phone's ring and dial tones play here too.
// WinMM runs without callbacks, polled every 5 ms by a thread of its own (8 x 20 ms of capture headroom). A WinMM call
// blocks for a second now and then (waveInAddBuffer, on a player's machine with nobody talking): polled on the game's
// thread, the whole game stood still that long, the lags of 1-2 s players reported. The capture is cleaned
// and encoded on that thread too, the game's only sends it, decodes and queues what it heard.
#include "features/voice/Voice.h"

#include <windows.h>
#include <mmsystem.h>
#include <xmmintrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/ini/Ini.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/call/Call.h"
#include "entities/player/Players.h"
#include "features/voice/Mic.h"
#include "features/voice/Sound.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/renderer/Renderer.h"

namespace coop {

namespace {
using voice::Frame, voice::kFrame;
constexpr int kRate = voice::kSampleRate;
constexpr int kInBuffers = 8, kOutBuffers = 16;
constexpr size_t kMaxCaptured = 16;
constexpr size_t kMaxQueue = 12;  // 240 ms: older audio is dropped
constexpr size_t kStartQueue = 3;  // 60 ms of buffering before a stream starts
constexpr uint8_t kToneStream = 0xFE;  // the phone's tones: a stream of their own beside the players' (ids 0 to 7)
constexpr size_t kToneQueue = 6;
// the microphone's icon (ui/microphone.svg, in coop.rc as MICROPHONE): a character of the fonts (ui::kMicIcon)
using ui::kMicIcon;
using ui::kMicIconUtf8;

WAVEFORMATEX PcmFormat() {
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = kRate;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 2;
    f.nAvgBytesPerSec = kRate * 2;
    return f;
}

// ---- each player's own volume (Voice.h), the game's thread's: the F2 window sets it, Handle reads it
struct Mixer {
    std::map<std::string, int> volumes;  // the ones not at 100 %
    std::set<std::string> muted;
    bool loaded = false, dirty = false;
    uint64_t changedMs = 0;
} g_mixer;

// a nickname as the server lets one in (SanitizeNickname): no comma, colon or space, so the ini's lists need no escaping
bool NickOk(const std::string& nick) { return !nick.empty() && SanitizeNickname(nick) == nick; }

void LoadMixer() {
    if (g_mixer.loaded) return;
    g_mixer.loaded = true;
    Ini ini;
    ini.Load(Cfg().iniPath);
    for (const std::string& item : Split(ini.Get("voice", "volumes", ""), ',')) {
        size_t colon = item.rfind(':');
        if (colon == std::string::npos) continue;
        std::string nick = Trim(std::string_view(item).substr(0, colon)), digits = Trim(std::string_view(item).substr(colon + 1));
        if (!NickOk(nick) || digits.empty() || digits.size() > 3 ||
            !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
            continue;
        int percent = atoi(digits.c_str());
        if (percent <= kVoiceVolumeMax && percent != 100) g_mixer.volumes[nick] = percent;
    }
    for (const std::string& item : Split(ini.Get("voice", "muted", ""), ','))
        if (std::string nick = Trim(item); NickOk(nick)) g_mixer.muted.insert(nick);
}

// a second after the last change: the slider's drag changes it every frame
void SaveMixer() {
    std::string volumes, muted;
    for (auto& [nick, percent] : g_mixer.volumes) volumes += (volumes.empty() ? "" : ",") + nick + ":" + std::to_string(percent);
    for (const std::string& nick : g_mixer.muted) muted += (muted.empty() ? "" : ",") + nick;
    Ini ini;
    ini.Load(Cfg().iniPath);
    ini.Set("voice", "volumes", volumes);
    ini.Set("voice", "muted", muted);
    if (!ini.Save(Cfg().iniPath)) LOGW("Voice: the players' volumes could not be saved in coop.ini");
    else LOGI("Voice: the players' volumes [%s], muted [%s]", volumes.c_str(), muted.c_str());
    g_mixer.dirty = false;
}

void MixerChanged() { g_mixer.dirty = true, g_mixer.changedMs = NowMs(); }

// a remote player's playback device: the audio thread's alone
struct Output {
    HWAVEOUT out = nullptr;
    WAVEHDR hdr[kOutBuffers] = {};
    int16_t buf[kOutBuffers][kFrame] = {};
    bool playing = false;

    Output() = default;
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    ~Output() {
        if (!out) return;
        waveOutReset(out);
        for (WAVEHDR& h : hdr)
            if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &h, sizeof(h));
        waveOutClose(out);
    }
};

// what the game's thread heard from a remote player, for the audio thread to play
struct Incoming {
    std::deque<Frame> queue;
    bool gone = false;  // the player left: its device closes
};

// a remote player's stream as the game's thread follows it
struct Heard {
    uint16_t lastSeq = 0;
    bool hasSeq = false;
    uint64_t lastHeardMs = 0;
    uint64_t lastAudibleMs = 0;  // not too far away to hear
    bool phone = false;          // on the phone with us: through its band
    voice::PhoneBand band;
    voice::Ear ear;
    float volume = -1.0f;  // its last frame's: the next one goes over to its own from it
};

// a frame of the microphone, worked through on the audio thread
struct Captured {
    std::vector<voice::Packet> packets;  // to send
    float power = 0.0f;                  // the raw samples' mean square
    bool wanted = false;                 // the player means to be heard (or a voice would be)
};

class Voice : public Module {
public:
    const char* Name() const override { return "Voice"; }

    void OnInstallHooks() override {
        Net().SetHandler(proto::G_VOICE, [](uint8_t from, Reader& r) { Instance().Handle(from, r); });
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&kMicIcon, &self);
        if (HRSRC res = self ? FindResourceW(self, L"MICROPHONE", (LPCWSTR)RT_RCDATA) : nullptr)
            if (HGLOBAL data = LoadResource(self, res))
                m_micIcon = ui::Gfx().SetIcon(kMicIcon, std::string_view((const char*)LockResource(data), SizeofResource(self, res)));
        if (!m_micIcon) LOGW("Voice: the microphone's icon could not be read: a dot instead");
        Ini ini;  // test setups: a 440 Hz tone instead of the microphone (no device needed), transmitted all the time
        ini.Load(Cfg().iniPath);
        m_testTone = ini.GetBool("debug", "voice_test_tone", false);
    }

    void OnSessionStart() override {
        m_micWarned = m_silenceWarned = false;
        if (Cfg().voiceEnabled && !m_testTone) {
            m_wantMic = true;
            StartAudioThread();
        }
    }
    void OnSessionEnd() override {
        m_wantMic = false;
        m_transmitting = false;
        m_keyHeld = false;
        m_talk = voice::Talk::Silent;
        m_heard.clear();
        std::lock_guard<std::mutex> lock(m_mx);
        m_captured.clear();
        for (auto& [id, in] : m_incoming) in.gone = true;
        m_tone = call::Tone::None;
    }
    void OnPeerLeave(uint8_t id) override {
        m_heard.erase(id);
        std::lock_guard<std::mutex> lock(m_mx);
        if (auto it = m_incoming.find(id); it != m_incoming.end()) it->second.gone = true;
    }

    void OnGameExit() override {
        if (g_mixer.dirty) SaveMixer();
    }

    void OnPostProcess() override {
        if (g_mixer.dirty && NowMs() - g_mixer.changedMs > 1000) SaveMixer();
        if (!Net().Online()) return;
        if (bool want = Cfg().voiceEnabled && !m_testTone; want != m_wantMic) {  // switched on the F9 window's keys page
            m_wantMic = want;
            if (want) StartAudioThread();
        }
        if (m_audioOk < 0 && !m_audioOffTold) {
            m_audioOffTold = true;
            ui::TheChat().AddError(TR("Голосовой чат выключен: звуковой драйвер Windows падает при открытии микрофона. Обновите драйвер звука.",
                                      "Voice chat is off: the Windows sound driver crashes when the microphone opens. Update the sound driver."));
        }
        PumpCapture();
        PumpTone();
        if (m_rxFrames && NowMs() - m_rxLogMs > 5000) {
            m_rxLogMs = NowMs();
            LOGI("Voice: %d frames received, rms %.0f", m_rxFrames, std::sqrt(m_rxEnergy / (m_rxFrames * (double)kFrame)));
            m_rxFrames = 0;
            m_rxEnergy = 0;
        }
    }

    void OnRender() override {
        if (!core::IsPlayerReady()) return;
        auto& g = ui::Gfx();
        float s = g.Scale(), y = g.Height() * 0.62f;
        if (m_transmitting) {
            g.Text(ui::FONT_SMALL, 24 * s, y, Format("{FF5050}%s{FFFFFF} %s", m_micIcon ? kMicIconUtf8 : "●", TR("Микрофон", "Mic")),
                   0xFFFFFFFF, ui::TEXT_OUTLINE);
            y += g.LineHeight(ui::FONT_SMALL);
        }
        for (auto& [id, heard] : m_heard)  // who is heard now, wherever they are (the name tag needs them in sight)
            if (NowMs() - heard.lastAudibleMs < 300) {
                g.Text(ui::FONT_SMALL, 24 * s, y, ui::TalkingMark() + Net().PeerName(id), 0xFFFFFFFF, ui::TEXT_OUTLINE);
                y += g.LineHeight(ui::FONT_SMALL);
            }
    }

    bool Speaking(uint8_t id) const {
        auto it = m_heard.find(id);
        return it != m_heard.end() && NowMs() - it->second.lastHeardMs < 300;
    }
    bool Transmitting() const { return m_transmitting; }
    VoiceMeter Meter() {
        if (!Cfg().voiceEnabled || m_testTone || m_audioOk < 0) return {};
        m_meterMs = NowMs();
        StartAudioThread();
        return {m_micOpen, m_level};
    }

    static Voice& Instance() {
        static Voice v;
        return v;
    }

private:
    void StartAudioThread() {
        if (m_threadStarted) return;
        m_threadStarted = true;
        std::thread([this] {
            _mm_setcsr(_mm_getcsr() | 0x8040);  // tiny numbers are zero: the filters' tails in silence are slow otherwise
            m_audioOk = ProbeAudio() ? 1 : -1;
            while (m_audioOk > 0) {
                Sleep(5);
                CaptureWork();
                PlaybackWork();
            }
        }).detach();
    }

    // The first WinMM call loads Windows' audio drivers into the game (winmmbase.dll, wdmaud.drv): on some machines they
    // crash there, and the game went down the moment its player joined (#80, 0.2.7 the same). coop-server.exe makes the
    // same calls first in a process of its own: its crash keeps the voice off here. A check that cannot run or hangs
    // changes nothing (a hang would stall this thread only).
    static bool ProbeAudio() {
        std::wstring exe = Cfg().coopDir + L"coop-server.exe";
        std::wstring cmd = L"\"" + exe + L"\" --probe-audio";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            LOGW("Voice: the sound check did not start (error %lu)", GetLastError());
            return true;
        }
        DWORD wait = WaitForSingleObject(pi.hProcess, 8000), code = 0;
        if (wait == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 0);
        else GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (code < 0xC0000000) return true;
        LOGW("Voice: Windows' sound drivers crashed in the sound check (%08lX): the voice chat stays off", code);
        return false;
    }

    // ---- the audio thread
    bool OpenMic() {
        WAVEFORMATEX f = PcmFormat();
        UINT dev = Cfg().micDevice < 0 ? WAVE_MAPPER : (UINT)Cfg().micDevice;
        MMRESULT r = waveInOpen(&m_hin, dev, &f, 0, 0, CALLBACK_NULL);
        if (r != MMSYSERR_NOERROR) {
            m_hin = nullptr;
            LOGW("Voice: no microphone available (waveInOpen failed: %u)", r);
            return false;
        }
        for (int i = 0; i < kInBuffers; ++i) {
            m_inHdr[i] = {};
            m_inHdr[i].lpData = (LPSTR)m_inBuf[i];
            m_inHdr[i].dwBufferLength = sizeof(m_inBuf[i]);
            waveInPrepareHeader(m_hin, &m_inHdr[i], sizeof(WAVEHDR));
            waveInAddBuffer(m_hin, &m_inHdr[i], sizeof(WAVEHDR));
        }
        m_nextIn = 0;
        m_inMs = NowMs();
        if ((r = waveInStart(m_hin)) != MMSYSERR_NOERROR) {
            LOGW("Voice: the microphone does not start (waveInStart failed: %u)", r);
            CloseMic();
            return false;
        }
        m_micOpen = true;
        LOGI("Voice: microphone open (%s, key %02X, noise suppression %d, %d kbit/s)",
             Cfg().voiceActivation ? Format("opens at %d dB", Cfg().voiceLevel).c_str() : Cfg().voiceAlwaysOn ? "always on" : "push to talk",
             Cfg().voiceKey, Cfg().noiseSuppression, Cfg().voiceKbit);
        return true;
    }

    void CloseMic() {
        m_micOpen = m_gateOpen = false;
        m_level = voice::kQuietDb;
        if (!m_hin) return;
        waveInReset(m_hin);
        for (WAVEHDR& h : m_inHdr)
            if (h.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(m_hin, &h, sizeof(h));
        waveInClose(m_hin);
        m_hin = nullptr;
    }

    void CaptureWork() {
        bool metered = NowMs() - m_meterMs < 500;
        if (!m_wantMic && !metered) {
            CloseMic();
            m_micTriedMs = 0;
            return;
        }
        if (!m_hin) {
            // at the session's start, then again every 3 s while the key is held: the microphone may be plugged in or
            // allowed later
            if (m_micTriedMs && ((!m_keyHeld && !metered) || NowMs() - m_micTriedMs < 3000)) return;
            bool retry = m_micTriedMs != 0;
            m_micTriedMs = NowMs();
            if (!OpenMic() && retry) m_micFailed = true;  // the game's thread tells the player
            return;
        }
        // The device went (a USB headset pulled out): its buffers no longer queue, or never come back, and the capture stood
        // for good with the microphone's icon on. Closed here, it opens again as at the start (above).
        bool lost = NowMs() - m_inMs > 2000;
        // in the order they were queued: by index, a wrap-around would swap 20 ms pieces
        for (int n = 0; n < kInBuffers && !lost; ++n) {
            WAVEHDR& h = m_inHdr[m_nextIn];
            if (!(h.dwFlags & WHDR_DONE)) break;
            m_inMs = NowMs();
            if (h.dwBytesRecorded == sizeof(m_inBuf[m_nextIn])) {
                Frame f;
                memcpy(f.data(), m_inBuf[m_nextIn], sizeof f);
                voice::Talk talk = m_talk;
                Captured c = WorkThrough(m_mic, f, talk, Cfg().noiseSuppression, Cfg().micGain);
                m_level = m_mic.Level();
                m_gateOpen = m_mic.Open();
                std::lock_guard<std::mutex> lock(m_mx);
                m_captured.push_back(std::move(c));
                while (m_captured.size() > kMaxCaptured) m_captured.pop_front();
            }
            h.dwFlags &= ~WHDR_DONE;
            h.dwBytesRecorded = 0;
            lost = waveInAddBuffer(m_hin, &h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR;
            m_nextIn = (m_nextIn + 1) % kInBuffers;
        }
        if (lost) {
            LOGW("Voice: the microphone stopped (its device is gone?): closed, it opens again when it can");
            CloseMic();
            m_micTriedMs = NowMs();
        }
    }

    static Captured WorkThrough(voice::Mic& mic, const Frame& f, voice::Talk talk, bool clean, float gain) {
        Captured c;
        double e = 0;
        for (int16_t v : f) e += (double)v * v;
        c.power = (float)(e / kFrame);
        c.wanted = talk != voice::Talk::Silent;
        c.packets = mic.Process(f, {talk, clean, gain, (float)Cfg().voiceLevel, Cfg().voiceKbit});
        return c;
    }

    void PlaybackWork() {
        std::vector<uint8_t> ids;
        {
            std::lock_guard<std::mutex> lock(m_mx);
            for (auto& [id, in] : m_incoming) ids.push_back(id);
        }
        for (uint8_t id : ids) {
            Output& o = m_outputs[id];
            int free = 0;
            if (o.out)
                for (WAVEHDR& h : o.hdr) free += (h.dwFlags & WHDR_DONE) ? 1 : 0;
            std::vector<Frame> take;
            bool gone = false, more = false;
            {
                std::lock_guard<std::mutex> lock(m_mx);
                auto in = m_incoming.find(id);
                if (in == m_incoming.end() || in->second.gone) {
                    gone = true;
                    if (in != m_incoming.end()) m_incoming.erase(in);
                } else {
                    auto& q = in->second.queue;
                    if (o.playing || q.size() >= kStartQueue) {
                        size_t n = std::min(q.size(), o.out ? (size_t)free : (size_t)kOutBuffers);
                        for (size_t i = 0; i < n; ++i) take.push_back(q.front()), q.pop_front();
                    }
                    more = !q.empty();
                }
            }
            if (gone) {
                m_outputs.erase(id);  // ~Output closes its device
                continue;
            }
            if (!o.out) {
                if (take.empty()) continue;
                WAVEFORMATEX f = PcmFormat();
                UINT dev = Cfg().speakerDevice < 0 ? WAVE_MAPPER : (UINT)Cfg().speakerDevice;
                if (waveOutOpen(&o.out, dev, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
                    o.out = nullptr;
                    continue;  // what came is dropped, the next try comes with the next talk
                }
                for (WAVEHDR& h : o.hdr) h.dwFlags = WHDR_DONE;  // all free
            }
            bool any = false, lost = false;
            size_t next = 0;
            for (int i = 0; i < kOutBuffers && !lost; ++i) {
                WAVEHDR& h = o.hdr[i];
                if (!(h.dwFlags & WHDR_DONE)) {
                    any = true;
                    continue;
                }
                if (next >= take.size()) continue;
                if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(o.out, &h, sizeof(h));
                memcpy(o.buf[i], take[next++].data(), sizeof(o.buf[i]));
                h = {};
                h.lpData = (LPSTR)o.buf[i];
                h.dwBufferLength = sizeof(o.buf[i]);
                waveOutPrepareHeader(o.out, &h, sizeof(h));
                lost = waveOutWrite(o.out, &h, sizeof(h)) != MMSYSERR_NOERROR;
                any = true;
            }
            if (lost) {  // the device went: a buffer it refused never frees, and after sixteen the player was silent to the session's end
                LOGW("Voice: the output of player %d stopped (its device is gone?): closed, the next talk opens one again", id);
                m_outputs.erase(id);  // ~Output closes it
                continue;
            }
            o.playing = any || more;  // re-buffer after a gap
        }
    }

    // ---- the game's thread
    bool PushToTalk() {
        if (Cfg().voiceAlwaysOn || m_testTone) return true;
        // only while our window is active and nobody types in the chat
        bool down = game::IsForeground() && !ui::TheChat().IsOpen() && (GetAsyncKeyState(Cfg().voiceKey) & 0x8000);
        bool pressed = down && !m_keyWasDown;
        m_keyWasDown = down;
        if (!Cfg().voiceToggle) return m_toggledOn = false, down;
        if (pressed) m_toggledOn = !m_toggledOn;
        return m_toggledOn;
    }

    void PumpCapture() {
        bool activated = Cfg().voiceActivation && !m_testTone, wanted = Cfg().voiceEnabled && (activated || PushToTalk());
        // the indicator shows the key even without a microphone, and the voice activation when it has heard a voice
        m_transmitting = wanted && (!activated || m_gateOpen);
        m_keyHeld = wanted;
        m_talk = !wanted ? voice::Talk::Silent : activated ? voice::Talk::Activated : voice::Talk::Open;
        if (m_testTone) {
            uint64_t now = NowMs();
            if (now - m_toneMs > 200) m_toneMs = now;
            for (; now - m_toneMs >= 20; m_toneMs += 20) {  // a frame every 20 ms
                Frame f;
                for (int k = 0; k < kFrame; ++k, ++m_tonePhase)
                    f[k] = (int16_t)(8000 * std::sin(6.2831853f * 440.0f * (float)(m_tonePhase % kRate) / kRate));
                Send(WorkThrough(m_toneMic, f, voice::Talk::Open, false, 1.0f));
            }
            LogSent();
            return;
        }
        if (m_micFailed.exchange(false) && !m_micWarned) {
            m_micWarned = true;
            ui::TheChat().AddError(TR("Не удалось открыть микрофон. Проверьте, что он подключён, а в Windows разрешён доступ к микрофону для классических приложений.",
                                      "Could not open the microphone. Check that it is plugged in and that Windows lets desktop apps use the microphone."));
        }
        std::deque<Captured> frames;
        {
            std::lock_guard<std::mutex> lock(m_mx);
            frames.swap(m_captured);
        }
        if (Cfg().voiceEnabled)
            for (const Captured& c : frames) Send(c);
        LogSent();
    }

    // our phone's ring, or the other one's as its caller hears it: a stream kept a few frames ahead
    void PumpTone() {
        call::Tone tone = call::Sounding();
        if (tone != m_tone) {
            m_tone = tone;
            m_toneAt = 0;
            std::lock_guard<std::mutex> lock(m_mx);
            if (auto it = m_incoming.find(kToneStream); it != m_incoming.end()) it->second.queue.clear(), it->second.gone = true;
            if (tone != call::Tone::None) return;  // the old one's device closes first (PlaybackWork)
        }
        if (tone == call::Tone::None) return;
        StartAudioThread();
        if (m_audioOk <= 0) return;
        std::lock_guard<std::mutex> lock(m_mx);
        if (auto it = m_incoming.find(kToneStream); it != m_incoming.end() && it->second.gone) return;
        auto& queue = m_incoming[kToneStream].queue;
        while (queue.size() < kToneQueue) {
            Frame f;
            for (int k = 0; k < kFrame; ++k, ++m_toneAt) {
                float v = tone == call::Tone::Ring ? voice::RingSample(m_toneAt) : voice::RingbackSample(m_toneAt);
                f[k] = (int16_t)(std::clamp(v * Cfg().voiceVolume * SfxVolume(), -1.0f, 1.0f) * 32767.0f);
            }
            queue.push_back(f);
        }
    }

    void Send(const Captured& c) {
        if (c.wanted) m_txEnergy += c.power, ++m_txFrames;
        for (const voice::Packet& p : c.packets) {
            ++m_txPackets;
            m_txBytes += p.size();
            Writer w(proto::G_VOICE);
            w.U16(m_seq++);
            w.Bytes(p.data(), p.size());
            Net().Send(proto::CH_VOICE, w);
        }
    }

    // what the microphone gives: a privacy block in Windows records pure silence
    void LogSent() {
        if (!m_txFrames || NowMs() - m_txLogMs < 5000) return;
        m_txLogMs = NowMs();
        double rms = std::sqrt(m_txEnergy / m_txFrames);
        if (m_txPackets) LOGI("Voice: %d frames sent of %d, %.0f kbit/s, the microphone's rms %.0f", m_txPackets, m_txFrames, m_txBytes * 0.4 / m_txPackets, rms);
        if (rms < 1.0 && m_txFrames >= 100 && !m_silenceWarned) {
            m_silenceWarned = true;
            ui::TheChat().AddError(TR("Микрофон передаёт тишину. Проверьте, что в Windows разрешён доступ к микрофону для классических приложений, а нужный микрофон выбран устройством записи по умолчанию.",
                                      "The microphone sends only silence. Check that Windows lets desktop apps use the microphone and that the right one is the default recording device."));
        }
        m_txFrames = m_txPackets = 0;
        m_txBytes = 0;
        m_txEnergy = 0;
    }

    void Handle(uint8_t from, Reader& r) {
        uint16_t seq = r.U16();
        std::vector<uint8_t> data = r.Bytes(1024);
        if (!r.Ok() || data.empty() || from == Net().MyId() || !Cfg().voiceEnabled || m_audioOk < 0) return;
        Heard& h = m_heard[from];
        if (h.hasSeq && (int16_t)(seq - h.lastSeq) <= 0) return;  // late or duplicate
        // one or a few lost on the way are made up for; more of them is a hole, and so is a long silence
        int lost = h.hasSeq && NowMs() - h.lastHeardMs < 200 ? (uint16_t)(seq - h.lastSeq - 1) : 0;
        std::vector<Frame> frames;
        if (!h.ear.Hear(data.data(), data.size(), lost <= 3 ? lost : 0, frames)) return;
        for (int16_t v : frames.back()) m_rxEnergy += (double)v * v;
        ++m_rxFrames;
        h.lastSeq = seq;
        h.hasSeq = true;
        h.lastHeardMs = NowMs();
        if (RemotePlayer* rp = Players::Instance().Get(from)) rp->heardMs = h.lastHeardMs;  // its name tag
        // our own volume of that player (the F2 window): muted, it is heard (its talking mark shows) but not played
        std::string nick = Net().PeerName(from);
        if (VoiceMutedOf(nick)) return;
        // in the open, or over a phone: ours, or one on its speaker by us or by the one who talks
        float open = Proximity(from), wire = 0.0f;
        for (const call::Link& c : call::Links()) wire = std::max(wire, voice::Over(c.a, c.b, c.speakerA, c.speakerB, from, Net().MyId(), &Between));
        bool phone = wire > open || call::Partner() == from;
        float carry = std::max(open, wire), vol = Cfg().voiceVolume * SfxVolume() * carry * (float)VoiceVolumeOf(nick) / 100.0f;
        if (carry > 0.0f) h.lastAudibleMs = h.lastHeardMs;
        if (phone != h.phone) h.phone = phone, h.band = {};
        for (Frame& f : frames) {
            float was = h.volume < 0.0f ? vol : h.volume;  // a step in the volume is heard as a crackle
            for (int k = 0; k < kFrame; ++k) {
                float v = (phone ? h.band.Run(f[k]) : (float)f[k]) * (was + (vol - was) * (float)(k + 1) / kFrame);
                f[k] = was > 1.0f || vol > 1.0f ? voice::Limited(v) : (int16_t)std::clamp(v, -32768.0f, 32767.0f);
            }
            h.volume = vol;
        }
        StartAudioThread();  // a player who only listens (no microphone of ours wanted)
        std::lock_guard<std::mutex> lock(m_mx);
        Incoming& in = m_incoming[from];
        in.gone = false;
        for (const Frame& f : frames) in.queue.push_back(f);
        while (in.queue.size() > kMaxQueue) in.queue.pop_front();
    }

    // The volume of the game's own sounds, as the player set it in the game's menu: what the game multiplies each of them by
    // (CAEAudioHardware::m_fEffectMasterScalingFactor, the slider over 64). The voices, all of one loudness as they come
    // (voice::Leveler), keep to them. With the sounds off the players still hear each other.
    static float SfxVolume() {
        float v = game::Ref<float>(0xB5F8B8 + 0x414);
        return v >= 0.0f && v <= 1.0f ? std::max(v, voice::kSfxFloor) : 1.0f;
    }

    static bool PlaceOf(uint8_t id, game::CVector& at, int& area) {
        if (id == Net().MyId()) {
            game::CPed* me = core::IsPlayerReady() ? game::FindPlayerPed(0) : nullptr;
            if (me) at = me->GetPosition(), area = game::PlayerArea(me);
            return me != nullptr;
        }
        const RemotePlayer* rp = Players::Instance().Get(id);
        if (!rp || !rp->hasState) return false;
        at = rp->state.pos, area = rp->state.area;
        return true;
    }
    // how well one player hears another in the open, whatever this player's own setting is: a phone's speaker has no other
    static float Between(uint8_t x, uint8_t y) {
        game::CVector p, q;
        int pa = 0, qa = 0;
        bool placed = PlaceOf(x, p, pa) && PlaceOf(y, q, qa);
        return voice::Gain(voice::PROX_NEAR, placed, pa == qa, placed ? (p - q).Length() : 0.0f);
    }
    static float Proximity(uint8_t id) {
        int mode = Cfg().voiceProximity;
        // a cutscene stands the players together whatever their places say
        if (mode == voice::PROX_OFF || !core::IsPlayerReady() || game::Ref<uint8_t>(0xB5F851)) return 1.0f;  // CCutsceneMgr::ms_running
        const RemotePlayer* rp = Players::Instance().Get(id);
        if (!rp || !rp->hasState) return voice::Gain(mode, false, false, 0.0f);
        game::CPed* me = game::FindPlayerPed(0);
        return voice::Gain(mode, true, rp->state.area == game::PlayerArea(me), (rp->state.pos - me->GetPosition()).Length());
    }

    // shared by the two threads
    std::mutex m_mx;
    std::deque<Captured> m_captured;  // oldest first
    std::atomic<voice::Talk> m_talk{voice::Talk::Silent};
    std::atomic<bool> m_micOpen{false}, m_gateOpen{false};
    std::atomic<float> m_level{voice::kQuietDb};
    std::atomic<uint64_t> m_meterMs{0};  // the settings' page last asked for the level
    std::map<uint8_t, Incoming> m_incoming;
    std::atomic<bool> m_wantMic{false}, m_keyHeld{false}, m_micFailed{false};
    std::atomic<int> m_audioOk{0};  // the sound check: 0 not yet, 1 the devices may be used, -1 they crash
    bool m_micIcon = false;          // the icon is in the fonts
    bool m_audioOffTold = false;
    bool m_threadStarted = false;  // the game's thread's

    // the audio thread's
    HWAVEIN m_hin = nullptr;
    int m_nextIn = 0;  // the capture buffer the device fills first
    uint64_t m_micTriedMs = 0;
    uint64_t m_inMs = 0;  // a capture buffer last came back full (the audio thread's)
    WAVEHDR m_inHdr[kInBuffers] = {};
    int16_t m_inBuf[kInBuffers][kFrame] = {};
    std::map<uint8_t, Output> m_outputs;
    voice::Mic m_mic;

    // the game's thread's
    bool m_micWarned = false, m_silenceWarned = false;
    voice::Mic m_toneMic;  // the test tone's
    uint16_t m_seq = 0;
    bool m_transmitting = false;
    bool m_keyWasDown = false, m_toggledOn = false;  // the key's press turns it on and off (toggle mode)
    std::map<uint8_t, Heard> m_heard;
    call::Tone m_tone = call::Tone::None;  // what plays on kToneStream
    uint32_t m_toneAt = 0;                 // its next sample
    bool m_testTone = false;
    unsigned m_tonePhase = 0;
    uint64_t m_toneMs = 0;
    int m_rxFrames = 0, m_txFrames = 0, m_txPackets = 0;
    uint64_t m_txBytes = 0;
    double m_rxEnergy = 0, m_txEnergy = 0;
    uint64_t m_rxLogMs = 0, m_txLogMs = 0;
};

struct Reg {
    Reg() { core::RegisterModule(&Voice::Instance()); }
} g_reg;
}  // namespace

bool VoiceIsSpeaking(uint8_t id) { return Voice::Instance().Speaking(id); }
bool VoiceIsTransmitting() { return Voice::Instance().Transmitting(); }
VoiceMeter MeterVoice() { return Voice::Instance().Meter(); }

int VoiceVolumeOf(const std::string& nick) {
    LoadMixer();
    auto it = g_mixer.volumes.find(nick);
    return it == g_mixer.volumes.end() ? 100 : it->second;
}

bool VoiceMutedOf(const std::string& nick) {
    LoadMixer();
    return g_mixer.muted.count(nick) != 0;
}

void SetVoiceVolumeOf(const std::string& nick, int percent) {
    LoadMixer();
    percent = std::clamp(percent, 0, kVoiceVolumeMax);
    if (!NickOk(nick) || VoiceVolumeOf(nick) == percent) return;
    if (percent == 100) g_mixer.volumes.erase(nick);
    else g_mixer.volumes[nick] = percent;
    MixerChanged();
}

void SetVoiceMutedOf(const std::string& nick, bool muted) {
    LoadMixer();
    if (!NickOk(nick) || VoiceMutedOf(nick) == muted) return;
    if (muted) g_mixer.muted.insert(nick);
    else g_mixer.muted.erase(nick);
    MixerChanged();
    LOGI("Voice: %s %s", nick.c_str(), muted ? "muted" : "heard again");
}

}  // namespace coop
