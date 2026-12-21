#include "entities/house/House.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "common/lib/util/Util.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"

namespace coop::house {

namespace {
using namespace game;

Owners g_owners;
bool g_known = false;
std::map<int, Stash> g_stashes;

float GlobalF(int offset) { return Ref<float>(addr::ScriptSpace + offset); }
}  // namespace

const Owners& AllOwners() { return g_owners; }
void SetOwners(Owners owners) { g_owners = std::move(owners), g_known = true; }
bool Known() { return g_known; }
void Forget() { g_owners.clear(), g_known = false; }

std::string Me() { return ToLower(Cfg().nickname); }

bool Mine(int k) {
    auto it = g_owners.find(k);
    return it != g_owners.end() && it->second.count(Me()) != 0;
}

bool Anyone(int k) {
    auto it = g_owners.find(k);
    return it != g_owners.end() && !it->second.empty();
}

bool HouseDoor(int k, float& x, float& y, float& z) {
    if (k < 0 || k >= kHouses) return false;
    // main.scm's arrays of the houses: x $6096, y $6224, z $6352 (byte offsets), set by INITIAL in every world
    x = GlobalF(6096 + 4 * k), y = GlobalF(6224 + 4 * k), z = GlobalF(6352 + 4 * k);
    return x != 0.0f || y != 0.0f;
}

// The door our player came in by: CPed::m_pEnex is the street door, its m_pLink the room's (as flow's SaveSpot reads it).
// The house is the one whose for-sale point stands by that street door: 20 m covers the farthest (the airstrip's hangar is a
// story house and has none).
int Here() {
    CPlayerPed* me = FindPlayerPed(0);
    if (!me || me->AreaCode() == 0) return -1;
    void* door = Field<void*>(me, 0x78C);
    if (!door) return -1;
    if (Ref<int8_t>((uintptr_t)door + 0x32) != 0) {  // the room's own: its pair is the street door
        void* link = Ref<void*>((uintptr_t)door + 0x38);
        if (!link || Ref<int8_t>((uintptr_t)link + 0x32) != 0) return -1;
        door = link;
    }
    CVector d = DoorSpot(door);
    int best = -1;
    float bestDist = 20.0f;
    for (int k = kStoryHouses; k < kHouses; ++k) {
        float x, y, z;
        if (!HouseDoor(k, x, y, z)) continue;
        float dist = std::hypot(d.x - x, d.y - y);
        if (dist < bestDist && std::fabs(d.z - z) < 10.0f) bestDist = dist, best = k;
    }
    return best;
}

// the smallest of the map's districts (CTheZones' navigation zones) around its door, as the map names it
std::string HouseName(int k) {
    float x, y, z;
    std::string name;
    if (HouseDoor(k, x, y, z)) {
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
    }
    return name.empty() ? Format(TR("дом %d", "house %d"), k) : name;
}

std::map<int, Stash>& Stashes() { return g_stashes; }

void WriteStashes(Writer& w) {
    std::vector<std::pair<int, const Stash*>> kept;
    for (auto& [k, stash] : g_stashes)
        for (const Slot& s : stash)
            if (s.type) {
                kept.push_back({k, &stash});
                break;
            }
    w.U8((uint8_t)kept.size());
    for (auto [k, stash] : kept) {
        w.U8((uint8_t)k);
        for (const Slot& s : *stash) w.U8(s.type), w.I32(s.ammo);
    }
}

bool ReadStashes(Reader& r) {
    std::map<int, Stash> read;
    uint8_t n = r.U8();
    for (uint8_t i = 0; i < n && r.Ok(); ++i) {
        uint8_t k = r.U8();
        Stash stash;
        for (Slot& s : stash) s.type = r.U8(), s.ammo = r.I32();
        if (k < kHouses) read[k] = stash;
    }
    if (!r.Ok()) return false;
    g_stashes = std::move(read);
    return true;
}

}  // namespace coop::house
