// Phone calls between the players. The line itself is Line.h; here are its messages, what the player sees and CJ's phone.
//
// The phone at the ear is the game's own call (TASK_USE_MOBILE_PHONE, 0x0729, as main.scm does it on its player): it puts
// the gun away, raises the phone, and gives the gun back. The others see it without a word from here: its animations go
// with Anims.cpp, the phone in the hand with the player's state (OnFootState::F_PHONE). CJ can neither shoot nor get into
// a car with it, so the buttons for that put it away, and the call goes on without it, as it does in a vehicle.
#include "features/phone/Phone.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/call/Call.h"
#include "entities/mission/Mission.h"
#include "entities/player/Players.h"
#include "features/phone/Line.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"
#include "shared/ui/renderer/Renderer.h"
#include "shared/ui/widgets/Widgets.h"

namespace coop::phone {

namespace {
using namespace game;
using game::script::Cmd;

constexpr int kCellphone = 330;  // MODEL_CELLPHONE
constexpr int TASK_SIMPLE_NAMED_ANIM_ID = 401, TASK_COMPLEX_USE_MOBILE_PHONE_ID = 1600;

Line g_line;
bool g_raised = false;   // our 0x0729 holds the phone at CJ's ear
bool g_lowered = false;  // it was put away in this call: it stays away

// Who has a speaker on, in a call with whom: ours and the others', each said again every 2 s and gone 5 s after the last
// word (a game that crashed says no "off")
struct Speaker {
    uint8_t with = kNobody;
    uint64_t until = 0;
};
std::map<uint8_t, Speaker> g_speakers;
uint64_t g_speakerSaidMs = 0;
bool SpeakerOn(uint8_t id, uint8_t with) {
    auto it = g_speakers.find(id);
    return it != g_speakers.end() && it->second.with == with && NowMs() < it->second.until;
}
void SaySpeaker(uint8_t with, bool on) {
    uint8_t me = Net().MyId();
    if (on) g_speakers[me] = {with, NowMs() + 5000};
    else g_speakers.erase(me);
    g_speakerSaidMs = NowMs();
    Writer w(proto::G_PHONE);
    w.U8(OP_SPEAKER);
    w.U8(with);
    w.U8(on);
    Net().Send(proto::CH_RELIABLE, w);
}
void ToggleSpeaker() {
    uint8_t with = g_line.Who();
    bool on = !SpeakerOn(Net().MyId(), with);
    SaySpeaker(with, on);
    ui::TheChat().AddSystem(on ? TR("Громкая связь включена: разговор слышат все рядом с вами, а собеседник слышит их.",
                                    "Speaker on: everyone near you hears the call, and is heard in it.")
                               : TR("Громкая связь выключена.", "Speaker off."));
    LOGI("Phone: speaker %s", on ? "on" : "off");
}
// while it is on: said again, and off with the call
void KeepSpeaker() {
    auto it = g_speakers.find(Net().MyId());
    if (it == g_speakers.end()) return;
    uint8_t with = it->second.with;
    if (g_line.Now() != State::Talking || g_line.Who() != with) SaySpeaker(with, false);
    else if (NowMs() - g_speakerSaidMs >= 2000) SaySpeaker(with, true);
}

void Send(uint8_t op, uint8_t to) {
    if (!op || to == kNobody) return;
    Writer w(proto::G_PHONE);
    w.U8(op);
    w.U8(to);
    Net().Send(proto::CH_RELIABLE, w);
}

void* PhoneTask(CPed* me) {  // CTaskManager::FindActiveTaskByType
    return me->Intelligence() ? CallMethod<0x681740, void*>((uint8_t*)me->Intelligence() + 4, TASK_COMPLEX_USE_MOBILE_PHONE_ID) : nullptr;
}

bool SceneOn() { return Ref<uint8_t>(0xB5F851) || SceneWatched() || HostCutsceneHere(); }  // CCutsceneMgr::ms_running

bool DownOrBusted() {
    CPlayerPed* me = FindPlayerPed(0);
    return !me || me->Health() <= 0.0f || PlayerInfos()[0].playerState != 0;  // 1 wasted, 2 busted
}

// our player cannot take a call now: it is down, in a scene, or on a call of the story's
bool Busy() {
    if (!core::IsPlayerReady() || DownOrBusted() || SceneOn()) return true;
    return !g_raised && PhoneTask(FindPlayerPed(0));
}

void LowerPhone() {
    if (!g_raised) return;
    g_raised = false;
    CPlayerPed* me = core::IsPlayerReady() ? FindPlayerPed(0) : nullptr;
    if (me && PhoneTask(me)) Cmd(0x0729).I(GetPedRef(me)).I(0).Run();
}

bool CanRaise(CPlayerPed* me) {
    if (DownOrBusted() || SceneOn() || me->InVehicle() || me->IsDucking() || me->IsInTheAir() || !(me->PedFlags() & 1) ||  // bIsStanding
        me->AttachedTo() || PlayerInfos()[0].remoteVehicle || GetPad(0)->DisablePlayerControls || PhoneTask(me))
        return false;
    int task = ActivePrimaryTaskType(me);
    return task == 0 || task == TASK_SIMPLE_NAMED_ANIM_ID;
}

// the phone at CJ's ear while the line is ours to talk on
void HoldPhone() {
    State s = g_line.Now();
    if (s != State::Calling && s != State::Talking) {
        LowerPhone();
        g_lowered = false;
        return;
    }
    if (!core::IsPlayerReady()) return;
    CPlayerPed* me = FindPlayerPed(0);
    if (g_raised) {
        const CControllerState& pad = GetPad(0)->NewState;
        if (!PhoneTask(me)) g_raised = false, g_lowered = true;  // a fall, a hit, a scene took it
        else if (pad.ButtonCircle || pad.RightShoulder1 || pad.ButtonSquare || pad.ButtonTriangle) LowerPhone(), g_lowered = true;
        return;
    }
    if (g_lowered || !CanRaise(me)) return;
    if (!IsModelLoaded(kCellphone)) return RequestModel(kCellphone);
    Cmd(0x0729).I(GetPedRef(me)).I(1).Run();
    g_raised = true;
}

void Tell(const Result& r) {
    std::string name = Net().PeerName(r.who);
    const char* text = nullptr;
    switch (r.event) {
        case Event::Started: text = TR("Вы говорите по телефону: %s.", "You are on the phone with %s."); break;
        case Event::Declined: text = TR("%s отклоняет звонок.", "%s declined the call."); break;
        case Event::Busy: text = TR("%s: занято.", "%s is busy."); break;
        case Event::NoAnswer: text = TR("%s не отвечает.", "%s does not answer."); break;
        case Event::Missed: text = TR("Пропущенный звонок: %s.", "Missed call from %s."); break;
        case Event::Ended: text = TR("Разговор окончен: %s.", "The call with %s is over."); break;
        default: break;
    }
    if (text) ui::TheChat().AddSystem(Format(text, name.c_str()));
    if (r.event != Event::None) LOGI("Phone: %s, event %d", name.c_str(), (int)r.event);
}

void VoiceOffWarning() {
    if (!Cfg().voiceEnabled)
        ui::TheChat().AddError(TR("Голосовой чат выключен. Включите его в окне F9, кнопка «Настройки», «Голос».",
                                  "Voice chat is off. Turn it on in the F9 window, button \"Settings\", \"Voice\"."));
}

void Handle(uint8_t from, Reader& r) {
    uint8_t op = r.U8(), to = r.U8();
    if (op == OP_SPEAKER) {  // to everybody: who stands by one of the two has to know
        bool on = r.U8() != 0;
        if (!r.Ok() || from == Net().MyId() || from == to) return;
        // one of ours only while we do talk to that player
        bool ours = to == Net().MyId();
        if (ours && (g_line.Now() != State::Talking || g_line.Who() != from)) return (void)g_speakers.erase(from);
        bool was = SpeakerOn(from, to);
        if (on) g_speakers[from] = {to, NowMs() + 5000};
        else g_speakers.erase(from);
        if (ours && on != was)
            ui::TheChat().AddSystem(Format(on ? TR("%s включает громкую связь: вас слышат все рядом с ним.", "%s turned the speaker on: everyone near them hears you.")
                                              : TR("%s выключает громкую связь.", "%s turned the speaker off."), Net().PeerName(from).c_str()));
        return;
    }
    if (!r.Ok() || to != Net().MyId() || !Net().Peers().count(from)) return;
    Result res = g_line.Receive(op, from, Busy(), NowMs());
    Send(res.send, res.who);
    Tell(res);
}

class Phone : public Module {
public:
    const char* Name() const override { return "Phone"; }
    void OnInstallHooks() override { Net().SetHandler(proto::G_PHONE, &Handle); }
    void OnSessionEnd() override {
        g_line.Drop();
        g_speakers.clear();
        LowerPhone();
    }
    void OnPeerLeave(uint8_t id) override {
        Tell(g_line.Left(id));
        g_speakers.erase(id);
    }
    void OnGameShutdown() override {  // another world loads: the CJ with the phone goes with this one
        g_raised = g_lowered = false;
        End(true);
    }
    void OnPostProcess() override {
        if (!Net().Online()) return;
        Result r = g_line.Tick(NowMs());
        Send(r.send, r.who);
        Tell(r);
        if (g_line.Now() != State::Idle && core::IsPlayerReady() && DownOrBusted()) End(true);
        HoldPhone();
        KeepSpeaker();
    }
    void OnRender() override {
        State s = g_line.Now();
        if (s == State::Idle || core::ConnectMenuVisible()) return;
        std::string name = Net().PeerName(g_line.Who()), text, hint;
        auto& cfg = Cfg();
        if (s == State::Ringing) {
            text = Format(TR("%s звонит", "%s is calling"), name.c_str());
            hint = Format(TR("%s - ответить, %s - отклонить", "%s: answer, %s: decline"), ui::KeyName(cfg.answerKey).c_str(),
                          ui::KeyName(cfg.declineKey).c_str());
        } else {
            uint64_t sec = (NowMs() - g_line.Since()) / 1000;
            text = s == State::Calling ? Format(TR("Звоним: %s", "Calling %s"), name.c_str())
                                       : Format("%s  %llu:%02llu", name.c_str(), (unsigned long long)(sec / 60), (unsigned long long)(sec % 60));
            hint = Format(TR("%s - положить трубку", "%s: hang up"), ui::KeyName(cfg.phoneKey).c_str());
            if (s == State::Talking) {
                bool mine = SpeakerOn(Net().MyId(), g_line.Who()), theirs = SpeakerOn(g_line.Who(), Net().MyId());
                if (mine || theirs) text += mine && theirs ? TR("  [громкая у обоих]", "  [both on speaker]")
                                            : mine         ? TR("  [громкая связь]", "  [speaker]")
                                                           : TR("  [громкая у собеседника]", "  [their speaker]");
                hint = Format(mine ? TR("%s - выключить громкую, ", "%s: speaker off, ") : TR("%s - громкая связь, ", "%s: speaker, "),
                              ui::KeyName(cfg.answerKey).c_str()) + hint;
            }
            if (s == State::Talking && cfg.voiceEnabled && !cfg.voiceAlwaysOn && !cfg.voiceActivation)
                hint = Format(TR("%s - говорить, ", "%s: talk, "), ui::KeyName(cfg.voiceKey).c_str()) + hint;
        }
        auto& g = ui::Gfx();
        float k = g.Scale(), big = g.LineHeight(ui::FONT_NORMAL), small = g.LineHeight(ui::FONT_SMALL);
        float w = std::max(g.TextWidth(ui::FONT_NORMAL, text), g.TextWidth(ui::FONT_SMALL, hint)) + 36 * k, h = big + small + 28 * k;
        float x = g.Width() - w - 24 * k, y = g.Height() * 0.45f;
        g.Rect(x, y, w, h, 0xD0000000);
        g.RectOutline(x, y, w, h, s == State::Ringing ? ui::w::kSaGreen : ui::w::kSaLine, std::max(1.0f, k));
        g.Text(ui::FONT_NORMAL, x + 18 * k, y + 10 * k, text, ui::w::kSaBlue, ui::TEXT_SHADOW);
        g.Text(ui::FONT_SMALL, x + 18 * k, y + 16 * k + big, hint, ui::w::kSaMuted, ui::TEXT_SHADOW);
    }
    bool OnCommand(const std::string& cmd, const std::vector<std::string>& args) override {
        if (!Net().Online()) return false;
        if (cmd == "hangup") return HangUp(), true;
        if (cmd == "speaker") {
            if (g_line.Now() == State::Talking) ToggleSpeaker();
            else ui::TheChat().AddSystem(TR("Вы не говорите по телефону.", "You are not on the phone."));
            return true;
        }
        if (cmd != "call") return false;
        uint8_t who = kNobody;
        for (auto& [id, peer] : Net().Peers())
            if (args.empty() ? Net().Peers().size() == 1 : args[0] == std::to_string(id) || !_stricmp(peer.name.c_str(), args[0].c_str()))
                who = id;
        if (who == kNobody) {
            std::string list;
            for (auto& [id, peer] : Net().Peers()) list += Format("%s/call %d (%s)", list.empty() ? "" : ", ", id, peer.name.c_str());
            ui::TheChat().AddSystem(list.empty() ? std::string(TR("Звонить некому.", "There is nobody to call."))
                                                 : Format(TR("Кому? Напишите номер игрока: %s.", "Whom? Type the player's number: %s."), list.c_str()));
        } else {
            Dial(who);
        }
        return true;
    }

    // we end the call; the player did not ask for it: said in the chat
    static void End(bool tell) {
        uint8_t who = g_line.Who();
        State was = g_line.Now();
        Send(g_line.Drop(true), who);
        if (tell && was != State::Idle) Tell({was == State::Ringing ? Event::Missed : Event::Ended, who, 0});
    }
};
Phone g_module;
struct Reg {
    Reg() { core::RegisterModule(&g_module); }
} g_reg;
}  // namespace

bool Idle() { return g_line.Now() == State::Idle; }

void Dial(uint8_t who) {
    if (!Net().Online() || !Net().Peers().count(who)) return;
    std::string name = Net().PeerName(who);
    const RemotePlayer* rp = Players::Instance().Get(who);
    if (!Idle()) return ui::TheChat().AddError(TR("Вы уже говорите по телефону.", "You are on the phone already."));
    if (!rp || !rp->hasState) return ui::TheChat().AddError(Format(TR("%s ещё не в игре.", "%s is not in the game yet."), name.c_str()));
    if (Busy()) return ui::TheChat().AddError(TR("Сейчас позвонить нельзя.", "You cannot call right now."));
    if (!Cfg().voiceEnabled) return VoiceOffWarning();
    g_line.Dial(who, NowMs());
    g_lowered = false;
    Send(OP_RING, who);
    LOGI("Phone: calling %s", name.c_str());
}

void HangUp() {
    uint8_t who = g_line.Who();
    uint8_t op = g_line.Drop();
    if (!op) return;
    Send(op, who);
    LOGI("Phone: we hang up (op %d)", op);
}

bool Key(int vk) {
    // Alt+Tab is Windows', with the phone ringing too
    if (GetKeyState(VK_MENU) < 0 || !Net().Online()) return false;
    if (g_line.Now() == State::Talking && vk == Cfg().answerKey) return ToggleSpeaker(), true;
    if (g_line.Now() != State::Ringing) return false;
    if (vk == Cfg().declineKey) return HangUp(), true;
    if (vk != Cfg().answerKey) return false;
    uint8_t who = g_line.Who();
    if (!g_line.PickUp(NowMs())) return false;
    g_lowered = false;
    Send(OP_PICK_UP, who);
    Tell({Event::Started, who, 0});
    VoiceOffWarning();
    return true;
}

}  // namespace coop::phone

namespace coop::call {

uint8_t Partner() { return phone::g_line.Now() == phone::State::Talking ? phone::g_line.Who() : phone::kNobody; }

std::vector<Link> Links() {
    std::vector<Link> out;
    uint8_t me = Net().MyId(), with = Partner();
    if (with != phone::kNobody) out.push_back({me, with, phone::SpeakerOn(me, with), phone::SpeakerOn(with, me)});
    for (auto& [id, s] : phone::g_speakers) {
        if (id == me || s.with == me || NowMs() >= s.until) continue;
        bool both = phone::SpeakerOn(s.with, id);
        if (both && s.with < id) continue;  // that call is in already, from its other end
        out.push_back({id, s.with, true, both});
    }
    return out;
}

Tone Sounding() {
    phone::State s = phone::g_line.Now();
    return s == phone::State::Ringing ? Tone::Ring : s == phone::State::Calling ? Tone::Ringback : Tone::None;
}

}  // namespace coop::call
