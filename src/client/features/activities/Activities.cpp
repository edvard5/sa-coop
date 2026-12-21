#include "features/activities/Activities.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "common/api/protocol/Protocol.h"
#include "common/lib/ini/Ini.h"
#include "common/lib/util/Util.h"
#include "entities/mission/Mission.h"
#include "shared/api/net-session/Session.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/config/Config.h"

namespace coop::activities {

using namespace game;

namespace {
Handler g_handlers[4] = {};  // by Kind
}  // namespace

void OnMessage(Kind kind, Handler handler) {
    if (kind < 4) g_handlers[kind] = handler;
}

Writer Message(Kind kind, uint8_t op) {
    Writer w(proto::G_ACTIVITY);
    w.U8(kind);
    w.U8(op);
    return w;
}

float GroundAt(float x, float y, float z) {
    bool found = false;
    float g = Call<0x5696C0, float>(x, y, z + 3.0f, &found, (CEntity**)nullptr);  // CWorld::FindGroundZFor3DCoord
    return found ? g : z;
}

std::string DistrictAt(float x, float y) {
    std::string name;
    int bestArea = 0x7FFFFFFF;
    for (int i = 0, n = std::min<int>(Ref<int16_t>(0xBA3794), 380); i < n; ++i) {  // TotalNumberOfNavigationZones
        uintptr_t zone = 0xBA3798 + (uintptr_t)i * 0x20;                              // NavigationZoneArray
        int16_t x1 = Ref<int16_t>(zone + 0x10), y1 = Ref<int16_t>(zone + 0x12), x2 = Ref<int16_t>(zone + 0x16),
                y2 = Ref<int16_t>(zone + 0x18);
        int area = (x2 - x1) * (y2 - y1);
        if (x < x1 || x > x2 || y < y1 || y > y2 || area >= bestArea) continue;
        char label[9] = {};
        memcpy(label, (const char*)zone + 8, 8);  // m_szTextKey
        const char* text = CallMethod<0x6A0050, const char*>((void*)0xC1B340, label);  // CText::Get
        std::string s;
        bool plain = text != nullptr;
        for (const char* c = text; plain && *c && s.size() < 40; ++c) {
            plain = *c >= 32 && *c <= 126;  // a translation's own font codes: the chat could not show them
            s += *c;
        }
        if (plain && !s.empty()) name = s, bestArea = area;
    }
    return name.empty() ? std::string(TR("неизвестно где", "somewhere unknown")) : name;
}

void AddMoney(int amount) { game::script::Cmd(0x0109).I(0).I(amount).Run(); }  // ADD_SCORE

namespace {
class Activities : public Module {
public:
    const char* Name() const override { return "Activities"; }
    void OnInstallHooks() override {
        Net().SetHandler(proto::G_ACTIVITY, [](uint8_t from, Reader& r) {
            uint8_t kind = r.U8(), op = r.U8();
            if (r.Ok() && kind < 4 && g_handlers[kind] && core::IsPlayerReady()) g_handlers[kind](from, op, r);
        });
    }
    static Activities& Instance() {
        static Activities m;
        return m;
    }
};
struct Reg {
    Reg() { core::RegisterModule(&Activities::Instance()); }
} g_reg;

std::wstring SpotsPath() {
    std::wstring dir = core::UserFilesDir();
    return dir.empty() ? std::wstring() : dir + L"coop_activities.ini";
}
}  // namespace

std::vector<Spot> Spots(const char* list, const std::vector<Spot>& builtIn) {
    std::vector<Spot> out = builtIn;
    Ini ini;
    if (std::wstring path = SpotsPath(); !path.empty() && ini.Load(path))
        for (int i = 0; i < 500; ++i) {
            std::string v = ini.Get(list, Format("spot_%d", i));
            if (v.empty()) break;
            Spot s;
            if (sscanf(v.c_str(), "%f,%f,%f", &s.x, &s.y, &s.z) == 3) out.push_back(s);
        }
    return out;
}

void AddSpot(const char* list, const Spot& s) {
    std::wstring path = SpotsPath();
    if (path.empty()) return;
    Ini ini;
    ini.Load(path);
    int i = 0;
    while (i < 500 && !ini.Get(list, Format("spot_%d", i)).empty()) ++i;
    ini.Set(list, Format("spot_%d", i), Format("%.1f,%.1f,%.1f", s.x, s.y, s.z));
    ini.Save(path);
}

bool ActivityFree(std::string& why) {
    why.clear();
    CPlayerPed* me = FindPlayerPed(0);
    if (!core::IsPlayerReady() || !me) why = TR("Сначала войдите в игру.", "Get into the game first.");
    else if (core::IsOnMission() || HostMissionRecent(0)) why = TR("Не во время миссии.", "Not during a mission.");
    else if (me->AreaCode() != 0) why = TR("Только на улице.", "Outdoors only.");
    return why.empty();
}

}  // namespace coop::activities
