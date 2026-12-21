// The houses for sale. Once a player buys a for-sale pickup, the game's buying threads (BUY_PRO, BUY1-3) launch BUYPRO1
// with the property's index in $6940, and it shows the house and applies the purchase.
//  * an ordinary house (3..31) is its buyer's own (21.12.2026, the players' wish; till then it was everybody's). The host's
//    game keeps who owns which (coop_houses.ini next to the saves, by its game) and tells the others (G_HOUSES); each game
//    shows the houses as its player owns them: its own bought (the save house blip, the door, the garage), the others'
//    for sale, their doors open for the guests. A guest saves nowhere but in a house of its own (features/story/missions).
//    The houses of before were everybody's: the host's file starts with all of them its own, and "/house give" hands each
//    to its buyer;
//  * each owner keeps a stash of weapons in each house of its own (entities/house): the partner's in its profile, the host's
//    in the file. The stash's window is pages/stash-menu;
//  * the three story purchases (0 Wang Cars, 1 Zero's RC shop, 2 Verdant Meadows) start mission chains: only the host's game
//    applies the partner's one, with BUYPRO1 itself once the host is free. The partner gets the host's with its world.
#include "features/property/Property.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/ini/Ini.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/house/House.h"
#include "entities/mission/Mission.h"
#include "entities/profile/Profile.h"
#include "entities/session/Flow.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"

namespace coop {

namespace {
using namespace game;
using game::script::Cmd;
using house::kHouses;
using house::kStoryHouses;

// the garages BUYPRO1 activates (none for the rest)
const char* const kGarage[kHouses] = {nullptr, nullptr, nullptr, "BEACSV", "VESVGRG", "CN2GAR1", "BLOB69", "BLOB7",
                                      "BURBDOO", "BLOB6", "CARLAS1", "SAV1SFE", "CESAFE1", "SAV1SFW", "SVGSFS1",
                                      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                      nullptr, "BURBDO2"};

// main.scm globals (byte offsets), the arrays indexed by the property: bought flags $2912, prices $6612, for-sale pickups
// $6740, blips $6484, position $6096/$6224/$6352
int32_t& Global(int offset) { return Ref<int32_t>(addr::ScriptSpace + offset); }
int32_t& Bought(int k) { return Global(2912 + 4 * k); }

void* FindScript(const char* name) {
    for (void* s = Ref<void*>(0xA8B42C); s; s = Field<void*>(s, 0x00))  // CTheScripts::pActiveScripts
        if (!strncmp((const char*)s + 0x08, name, 8)) return s;
    return nullptr;
}

std::vector<std::pair<uint8_t, int>> g_pending;  // (player, story property) bought by the others, to apply here
bool g_buying = false;                            // a BUYPRO1 runs
bool g_ours = false;                              // ... launched here for the host's partner
int g_buyIndex = -1;                              // ... for this property ($6940 when it began)
bool g_viewDirty = true;                          // the houses are to be shown as the owners now say
uint32_t g_hostGame = 0;                          // host: the game its file was read for
bool g_hostRead = false;

void DoorFlag(int k, bool open) {
    float x, y, z;
    if (house::HouseDoor(k, x, y, z))
        Cmd(0x09B4).F(x).F(y).F(k == 31 ? 5.0f : 10.0f).I(16384).I(open ? 1 : 0).Run();  // SET_CLOSEST_ENTRY_EXIT_FLAG
}

// ours: as BUYPRO1 makes it, without its camera. progress: a purchase now (PLAYER_MADE_PROGRESS), not a house shown again
void ShowOwned(int k, bool progress) {
    float x, y, z;
    if (!house::HouseDoor(k, x, y, z)) return;
    Bought(k) = 1;
    if (int32_t& pickup = Global(6740 + 4 * k)) Cmd(0x0215).I(pickup).Run(), pickup = 0;  // REMOVE_PICKUP: the for-sale one
    int32_t& blip = Global(6484 + 4 * k);
    if (blip) Cmd(0x0164).I(blip).Run();                // REMOVE_BLIP
    Cmd(0x0570).F(x).F(y).F(z).I(35).Out(&blip).Run();  // ADD_SHORT_RANGE_SPRITE_BLIP_FOR_CONTACT_POINT: a save house
    Cmd(0x018B).I(blip).I(2).Run();                     // CHANGE_BLIP_DISPLAY: radar only
    DoorFlag(k, true);
    if (kGarage[k]) Cmd(0x0299).S8(kGarage[k]).Run();  // ACTIVATE_GARAGE
    if (progress) Cmd(0x030C).I(1).Run();              // PLAYER_MADE_PROGRESS
}

// another player's, or nobody's: for sale again as INITIAL puts it up (CREATE_FORSALE_PROPERTY_PICKUP at its price, the
// green house of the radar); its door stays open while somebody owns it, for the guests
void ShowForSale(int k, bool doorOpen) {
    float x, y, z;
    if (!house::HouseDoor(k, x, y, z)) return;
    Bought(k) = 0;
    int32_t& pickup = Global(6740 + 4 * k);
    if (pickup) Cmd(0x0215).I(pickup).Run();  // REMOVE_PICKUP
    Cmd(0x0518).F(x).F(y).F(z).I(Global(6612 + 4 * k)).S8("PROP_3").Out(&pickup).Run();
    int32_t& blip = Global(6484 + 4 * k);
    if (blip) Cmd(0x0164).I(blip).Run();                // REMOVE_BLIP
    Cmd(0x0570).F(x).F(y).F(z).I(31).Out(&blip).Run();  // ADD_SHORT_RANGE_SPRITE_BLIP_FOR_CONTACT_POINT: for sale
    Cmd(0x018B).I(blip).I(2).Run();                     // CHANGE_BLIP_DISPLAY: radar only
    DoorFlag(k, doorOpen);
    if (kGarage[k]) Cmd(0x02B9).S8(kGarage[k]).Run();  // DEACTIVATE_GARAGE
}

void ShowHouses() {
    int owned = 0, sale = 0;
    for (int k = kStoryHouses; k < kHouses; ++k) {
        bool mine = house::Mine(k), anyone = house::Anyone(k);
        if (mine && !Bought(k)) ShowOwned(k, false), ++owned;
        else if (!mine && Bought(k)) ShowForSale(k, anyone), ++sale;
        else if (!mine && anyone) DoorFlag(k, true);  // a guest's way in
    }
    LOGI("Houses shown as ours: %d made ours, %d for sale again (%zu owned by somebody)", owned, sale, house::AllOwners().size());
}

// ---------------------------------------------------------------- the host's file
std::wstring HostFilePath() {
    std::wstring dir = core::UserFilesDir();
    return dir.empty() ? std::wstring() : dir + L"coop_houses.ini";
}
std::string HostSection() { return Format("game_%08X", PlayedGame()); }

void WriteHostStash(Ini& ini, const std::string& sec) {
    for (int k = 0; k < kHouses; ++k) {
        std::string list;
        auto it = house::Stashes().find(k);
        for (int i = 0; it != house::Stashes().end() && i < house::kSlots; ++i)
            if (const house::Slot& s = it->second[i]; s.type) list += Format("%s%d:%d:%d", list.empty() ? "" : ",", i, s.type, s.ammo);
        ini.Set(sec, Format("stash_%d", k), list);
    }
}

void SaveHostFile() {
    std::wstring path = HostFilePath();
    if (path.empty() || !g_hostRead) return;
    Ini ini;
    ini.Load(path);
    std::string sec = HostSection();
    ini.Set(sec, "known", "1");
    for (int k = kStoryHouses; k < kHouses; ++k) {
        std::string list;
        auto it = house::AllOwners().find(k);
        if (it != house::AllOwners().end())
            for (const std::string& name : it->second) list += (list.empty() ? "" : ",") + name;
        ini.Set(sec, Format("owners_%d", k), list);
    }
    WriteHostStash(ini, sec);
    if (!ini.Save(path)) LOGW("Houses: %s could not be written", WideToUtf8(path).c_str());
}

// The game's file: who owns which house and the host's stashes. A game the file has never seen starts with the houses
// bought in its world as the host's own (till 0.3.6's houses were everybody's; "/house give" hands them to their buyers).
void ReadHostFile() {
    std::wstring path = HostFilePath();
    if (path.empty()) return;
    Ini ini;
    ini.Load(path);
    std::string sec = HostSection();
    house::Owners owners;
    house::Stashes().clear();
    if (ini.Get(sec, "known") != "1") {
        for (int k = kStoryHouses; k < kHouses; ++k)
            if (Bought(k)) owners[k].insert(house::Me());
        LOGI("Houses: game %08X is new to coop_houses.ini, its %zu bought houses are the host's", PlayedGame(), owners.size());
    } else {
        for (int k = kStoryHouses; k < kHouses; ++k)
            for (const std::string& name : Split(ini.Get(sec, Format("owners_%d", k)), ','))
                if (!Trim(name).empty()) owners[k].insert(ToLower(Trim(name)));
        for (int k = 0; k < kHouses; ++k)
            for (const std::string& item : Split(ini.Get(sec, Format("stash_%d", k)), ',')) {
                int slot = -1, type = 0, ammo = 0;
                if (sscanf(item.c_str(), "%d:%d:%d", &slot, &type, &ammo) == 3 && slot >= 0 && slot < house::kSlots && type > 0 &&
                    type < 256)
                    house::Stashes()[k][slot] = {(uint8_t)type, std::max(ammo, 0)};
            }
    }
    house::SetOwners(std::move(owners));
    g_hostRead = true;
    g_hostGame = PlayedGame();
    SaveHostFile();
}

// ---------------------------------------------------------------- the owners between the games
void SendOwners() {
    if (!Net().Online() || !Net().IsHost() || !g_hostRead) return;  // not before the file: the others would sell every house
    const house::Owners& owners = house::AllOwners();
    Writer w(proto::G_HOUSES);
    w.U8((uint8_t)owners.size());
    for (auto& [k, names] : owners) {
        w.U8((uint8_t)k);
        w.U8((uint8_t)std::min<size_t>(names.size(), 16));
        int n = 0;
        for (const std::string& name : names)
            if (n++ < 16) w.Str(name, 64);
    }
    Net().Send(proto::CH_RELIABLE, w);
}

void HandleOwners(uint8_t from, Reader& r) {
    if (Net().IsHost() || from != Net().HostId()) return;
    house::Owners owners;
    uint8_t n = r.U8();
    for (uint8_t i = 0; i < n && r.Ok(); ++i) {
        uint8_t k = r.U8(), m = r.U8();
        for (uint8_t j = 0; j < m && r.Ok(); ++j) {
            std::string name = r.Str(64);
            if (k >= kStoryHouses && k < kHouses && !name.empty()) owners[k].insert(ToLower(name));
        }
    }
    if (!r.Ok()) return;
    // a purchase of ours the host has not heard of yet stays ours meanwhile
    if (g_buying && !g_ours && g_buyIndex >= kStoryHouses && g_buyIndex < kHouses) owners[g_buyIndex].insert(house::Me());
    house::SetOwners(std::move(owners));
    g_viewDirty = true;
}

void AddOwner(int k, const std::string& name) {
    house::Owners owners = house::AllOwners();
    if (!owners[k].insert(ToLower(name)).second) return;
    house::SetOwners(std::move(owners));
    g_viewDirty = true;
    if (Net().IsHost()) SaveHostFile(), SendOwners();
}

// ---------------------------------------------------------------- story purchases
// a story purchase, as its BUYn thread makes it; false while the host is busy
bool LaunchStoryPurchase(int k, bool& launched) {
    CPlayerPed* me = FindPlayerPed(0);
    if (core::IsOnMission() || me->InVehicle() || me->AreaCode() != 0 || Ref<uint8_t>(0xB5F851)) return false;  // CCutsceneMgr::ms_running
    char thread[8];
    snprintf(thread, sizeof(thread), "buy%d", k + 1);
    launched = FindScript(thread) != nullptr;  // gone: bought here already
    if (!launched) return true;
    Global(6940) = k;
    Cmd(0x0459).S8(thread).Run();  // TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME
    if (int pickup = Global(6740 + 4 * k)) Cmd(0x0215).I(pickup).Run();  // REMOVE_PICKUP
    Cmd(0x0417).I(134).Run();      // LOAD_AND_LAUNCH_MISSION_INTERNAL BUYPRO1
    g_ours = true;
    return true;
}

void SendBought(int k) {
    Writer w(proto::G_PROPERTY);
    w.U8((uint8_t)k);
    Net().Send(proto::CH_RELIABLE, w);
}

void HandleBought(uint8_t from, Reader& r) {
    int k = r.U8();
    if (!r.Ok() || k >= kHouses || !flow::InSharedWorld()) return;
    if (k < kStoryHouses) return void(g_pending.emplace_back(from, k));
    if (!Net().IsHost()) return;  // the host's word on the owners follows (G_HOUSES)
    std::string name = Net().PeerName(from);
    LOGI("Property %d (%s) bought by %s: theirs", k, house::HouseName(k).c_str(), name.c_str());
    AddOwner(k, name);
}

// ---------------------------------------------------------------- the stash
void SaveStash() {
    if (Net().IsHost()) SaveHostFile();
    else SaveProfileNow();  // the stash goes with the profile to the host's server
}

void GiveWeapon(int type, int ammo) {
    CPlayerPed* me = FindPlayerPed(0);
    int model = -1;
    Cmd(0x0781).I(type).Out(&model).Run();  // GET_WEAPONTYPE_MODEL
    if (model > 0) LoadModelNow(model);
    Cmd(0x01B2).I(GetPedRef(me)).I(type).I(std::max(ammo, 1)).Run();  // GIVE_WEAPON_TO_CHAR
}
void TakeWeapon(int type) { Cmd(0x0555).I(GetPedRef(FindPlayerPed(0))).I(type).Run(); }  // REMOVE_WEAPON_FROM_CHAR

// what the player carries in a slot and what the stash holds there change places (one may be nothing); the same weapon
// on both sides goes together
bool Move(int slot, bool in) {
    std::string why;
    int k = property::StashHouse(why);
    if (k < 0 || slot < 0 || slot >= house::kSlots) return false;
    CPlayerPed* me = FindPlayerPed(0);
    house::Slot& kept = house::Stashes()[k][slot];
    house::Slot carried{(uint8_t)std::min(me->Weapons()[slot].type, 255), me->Weapons()[slot].ammoTotal};
    if (me->Weapons()[slot].type > 255) return false;  // a mod's weapon numbered past a byte: the stash could not keep it
    if (in ? !carried.type : !kept.type) return false;
    if (carried.type && carried.type == kept.type) {  // one weapon: its rounds go over to one side
        if (in) kept.ammo += carried.ammo, TakeWeapon(carried.type);
        else GiveWeapon(kept.type, kept.ammo), kept = {};
    } else {
        house::Slot was = kept;
        if (carried.type) TakeWeapon(carried.type);
        kept = carried;
        if (was.type && WeaponInTable(was.type)) GiveWeapon(was.type, was.ammo);
    }
    LOGI("Stash of house %d, slot %d: %s (now carried %d, kept %d x%d)", k, slot, in ? "put in" : "taken", me->Weapons()[slot].type,
         kept.type, kept.ammo);
    return true;
}

class Property : public Module {
public:
    const char* Name() const override { return "Property"; }

    void OnInstallHooks() override {
        Net().SetHandler(proto::G_PROPERTY, [](uint8_t from, Reader& r) { HandleBought(from, r); });
        Net().SetHandler(proto::G_HOUSES, [](uint8_t from, Reader& r) { HandleOwners(from, r); });
    }
    void OnSessionStart() override {
        g_viewDirty = true;
        if (Net().IsHost()) g_hostRead = false;  // read again for the game played now
    }
    void OnSessionEnd() override {
        g_pending.clear();
        house::Forget();
        g_hostRead = false;
    }
    void OnPeerJoin(uint8_t) override { SendOwners(); }
    void OnGameStarted() override {
        g_buying = FindScript("buypro1") != nullptr;
        g_ours = false;
        g_viewDirty = true;  // a world's own houses: shown again as the owners say
        if (Net().IsHost()) g_hostRead = false;
    }

    bool OnCommand(const std::string& cmd, const std::vector<std::string>& args) override {
        if (cmd != "house" && cmd != "houses") return false;
        if (!Net().Online() || !house::Known()) {
            ui::TheChat().AddError(TR("Дома делятся между игроками только в игре по сети.", "Houses are per player only in a network game."));
            return true;
        }
        std::string op = args.empty() ? "" : ToLower(args[0]);
        if (op.empty()) {  // the list
            int n = 0;
            for (auto& [k, names] : house::AllOwners()) {
                if (names.empty()) continue;
                std::string list;
                for (const std::string& name : names) list += (list.empty() ? "" : ", ") + name;
                ui::TheChat().AddSystem(Format("%d %s: %s", k, house::HouseName(k).c_str(), list.c_str()));
                ++n;
            }
            if (!n) ui::TheChat().AddSystem(TR("Ни у кого нет купленных домов.", "Nobody owns a house."));
            if (Net().IsHost())
                ui::TheChat().AddSystem(TR("Хост: /house give ник - отдать дом, в котором вы стоите; /house add ник, /house remove ник.",
                                           "Host: /house give name hands over the house you are in; /house add name, /house remove name."));
            return true;
        }
        if (!Net().IsHost()) {
            ui::TheChat().AddError(TR("Отдавать дома может только хост.", "Only the host can hand houses over."));
            return true;
        }
        int k = house::Here();
        if (args.size() < 2 || (op != "give" && op != "add" && op != "remove")) {
            ui::TheChat().AddError(TR("Так: /house give ник, /house add ник, /house remove ник.", "Use: /house give name, /house add name, /house remove name."));
            return true;
        }
        if (k < 0) {
            ui::TheChat().AddError(TR("Зайдите в дом, который хотите отдать.", "Go inside the house you want to hand over."));
            return true;
        }
        std::string name = ToLower(args[1]);
        for (auto& [id, p] : Net().Peers())
            if (ToLower(p.name) == name) name = ToLower(p.name);
        house::Owners owners = house::AllOwners();
        if (op == "give") owners[k] = {name};
        else if (op == "add") owners[k].insert(name);
        else owners[k].erase(name);
        house::SetOwners(std::move(owners));
        g_viewDirty = true;
        SaveHostFile();
        SendOwners();
        ui::TheChat().AddSystem(Format(op == "remove" ? TR("Дом %s больше не принадлежит %s.", "%s is no longer %s's.")
                                                      : TR("Дом %s теперь принадлежит %s.", "%s now belongs to %s."),
                                       house::HouseName(k).c_str(), name.c_str()));
        LOGI("Houses: %s %d (%s) %s", op.c_str(), k, house::HouseName(k).c_str(), name.c_str());
        return true;
    }

    void OnPostProcess() override {
        if (!Net().Online() || !core::IsPlayerReady()) return;
        if (Net().IsHost() && (!g_hostRead || g_hostGame != PlayedGame())) {
            ReadHostFile();
            SendOwners();
            g_viewDirty = true;
        }
        // a purchase made here
        bool buying = FindScript("buypro1") != nullptr;
        if (buying && !g_buying) g_buyIndex = Global(6940);
        // a story purchase belongs to the story: the partners get the host's world after it, as after a mission (it was
        // no mission for them, and they could buy the property again)
        if (!buying && g_buying && Net().IsHost() && g_buyIndex >= 0 && g_buyIndex < kStoryHouses) flow::WorldProgressed();
        if (buying && !g_buying && !g_ours) {
            int k = Global(6940);
            if (k >= 0 && k < kHouses && flow::InSharedWorld()) {
                if (k >= kStoryHouses) AddOwner(k, house::Me());  // ours at once; the host keeps it (AddOwner, HandleBought)
                if (!Net().IsHost() || k < kStoryHouses) SendBought(k);
                LOGI("Property %d (%s) bought here", k, house::HouseName(k).c_str());
            }
        }
        if (!buying) g_ours = false;
        g_buying = buying;

        // the houses as their owners say, once nothing of the buying runs and the owners are known
        if (g_viewDirty && !buying && house::Known() && flow::InSharedWorld()) {
            g_viewDirty = false;
            ShowHouses();
        }

        for (auto it = g_pending.begin(); it != g_pending.end();) {
            auto [from, k] = *it;
            bool applied = false;
            if (Net().IsHost() && !LaunchStoryPurchase(k, applied)) {
                ++it;
                continue;
            } else if (!Net().IsHost() && from == Net().HostId()) {
                // A story purchase of the host comes to the partner with the host's world, which waits for the next
                // mission's start point: its for-sale pickup stood here till then, and a partner asked whether he had
                // to buy Zero's shop too (16.11). His purchase would cost him and change nothing.
                if (int pickup = Global(6740 + 4 * k)) Cmd(0x0215).I(pickup).Run();  // REMOVE_PICKUP
                // Its red house on the map too: the airstrip's stayed on the partner's map, its door already open (the
                // host's entrances come at once, Entrances.cpp) (26.11). The new game's for-sale blips of the three
                // (main.scm 0x2F9DD, 0x2FA0B, 0x2FA39), which BUYPRO1 takes off for its buyer
                static const int kForSaleBlip[3] = {264, 2108, 220};  // $264 Wang Cars, $2108 Zero's shop, $220 Verdant Meadows
                if (int blip = Global(kForSaleBlip[k])) Cmd(0x0164).I(blip).Run();  // REMOVE_BLIP
            }
            LOGI("Property %d bought by player %d: %s", k, from, applied ? "applied" : "not applied here");
            if (applied)
                ui::TheChat().AddSystem(Format(TR("Недвижимость, купленная %s, теперь есть и у вас.",
                                                  "The property %s bought is yours too now."),
                                               Net().PeerName(from).c_str()));
            it = g_pending.erase(it);
        }
    }

    static Property& Instance() {
        static Property m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Property::Instance()); }
} g_reg;
}  // namespace

namespace property {

int StashHouse(std::string& why) {
    why.clear();
    if (!Net().Online() || !core::IsPlayerReady() || !house::Known()) return -1;
    int k = house::Here();
    if (k < 0) return -1;
    if (!house::Mine(k)) {
        why = TR("Это не ваш дом. Ваш тайник - в ваших домах.", "This is not your house. Your stash is in your own houses.");
        return -1;
    }
    if (core::IsOnMission() || HostMissionRecent(0)) {
        why = TR("Во время миссии тайник закрыт.", "The stash is closed during a mission.");
        return -1;
    }
    if (!Net().IsHost() && !ProfileApplied()) {
        why = TR("Подождите, ваш профиль ещё загружается.", "Wait, your profile is still loading.");
        return -1;
    }
    return k;
}

bool PutIn(int slot) {
    bool moved = Move(slot, true);
    if (moved) SaveStash();
    return moved;
}

bool TakeOut(int slot) {
    bool moved = Move(slot, false);
    if (moved) SaveStash();
    return moved;
}

void PutAllIn() {
    bool any = false;
    for (int i = 1; i < house::kSlots; ++i) any |= Move(i, true);  // not the fists' slot unless it holds knuckles
    any |= FindPlayerPed(0)->Weapons()[0].type != 0 && Move(0, true);
    if (any) SaveStash();
}

void TakeAllOut() {
    bool any = false;
    for (int i = 0; i < house::kSlots; ++i) any |= Move(i, false);
    if (any) SaveStash();
}

}  // namespace property

}  // namespace coop
