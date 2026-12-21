// The car shop (CarShop.h). The catalogue is the game's own road vehicles, each at its handling's value; the cars bought are
// entities/fleet. A delivery waits for the model, makes the car by the nearest road (CREATE_CAR: a script's car, the
// streets never take it away), puts its paint, parts and paint job on as they last were, and takes the car delivered
// before away if nobody sits in it. While it is out, what the game's garages do to it (Transfender, Loco Low Co., Wheel
// Arch Angels, a respray) is kept for its next delivery; destroyed, it waits for its repair.
#include "features/car-shop/CarShop.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "common/lib/ini/Ini.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/fleet/Fleet.h"
#include "entities/mission/Mission.h"
#include "entities/profile/Profile.h"
#include "entities/vehicle/Vehicles.h"
#include "shared/api/net-session/Session.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/game/Water.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/config/Config.h"

namespace coop {

namespace {
using namespace game;
using game::script::Cmd;

constexpr uintptr_t kHandling = 0xC2B9C8;  // mod_HandlingManager: tHandlingData[210] at +0x14, 0xE0 each
constexpr int kHandlings = 210;
constexpr uint8_t kWrecked = 5;  // STATUS_WRECKED
// not for sale: the services' and the army's, the toys, the hovercraft and the rails
constexpr uint16_t kNotSold[] = {407, 416, 427, 432, 433, 441, 449, 464, 465, 470, 490, 501, 523, 528, 537, 538, 539,
                                 544, 564, 569, 570, 590, 594, 596, 597, 598, 599, 601};

std::vector<carshop::Offer> g_catalogue;

// the name the game shows for it (CVehicleModelInfo::m_szGameName, its GXT key), as the chat can write it
std::string GameName(void* mi, int model) {
    char key[9] = {};
    memcpy(key, (const char*)mi + 0x32, 8);
    const char* text = CallMethod<0x6A0050, const char*>((void*)0xC1B340, key);  // CText::Get
    std::string s;
    for (const char* c = text; c && *c && s.size() < 40; ++c) {
        if (*c < 32 || *c > 126) return key;  // a translation's own font codes: its key instead
        s += *c;
    }
    return s.empty() ? Format("%d", model) : s;
}

void BuildCatalogue() {
    if (!g_catalogue.empty()) return;
    for (int m = 400; m < 612; ++m) {
        if (!IsVehicleModel(m) || std::find(std::begin(kNotSold), std::end(kNotSold), m) != std::end(kNotSold)) continue;
        void* mi = ModelInfoOf(m);
        int type = Field<int32_t>(mi, 0x3C);  // CVehicleModelInfo::m_nVehicleType
        if (type != VEHICLE_TYPE_AUTOMOBILE && type != VEHICLE_TYPE_MTRUCK && type != VEHICLE_TYPE_QUAD && type != VEHICLE_TYPE_BIKE &&
            type != VEHICLE_TYPE_BMX)
            continue;
        int h = Field<int16_t>(mi, 0x4A);  // m_nHandlingId
        if (h < 0 || h >= kHandlings) continue;
        int price = Ref<int32_t>(kHandling + 0x14 + (uintptr_t)h * 0xE0 + 0xD8);  // tHandlingData::m_nMonetaryValue
        if (price <= 0) continue;
        g_catalogue.push_back({(uint16_t)m, GameName(mi, m), price});
    }
    std::sort(g_catalogue.begin(), g_catalogue.end(), [](const carshop::Offer& a, const carshop::Offer& b) {
        return a.price != b.price ? a.price < b.price : a.name < b.name;
    });
    LOGI("Car shop: %zu vehicles for sale", g_catalogue.size());
}

int Money() { return PlayerInfos()[0].money; }
void Pay(int amount) { Cmd(0x0109).I(0).I(-amount).Run(); }  // ADD_SCORE

// ---------------------------------------------------------------- where the cars are kept
std::wstring FilePath() {
    std::wstring dir = core::UserFilesDir();
    return dir.empty() ? std::wstring() : dir + L"coop_cars.ini";
}
bool g_fileRead = false;
uint32_t g_fileGame = 0;
bool FromProfile() { return Net().Online() && !Net().IsHost(); }  // a partner's go with its profile

void SaveFile() {
    std::wstring path = FilePath();
    if (path.empty()) return;
    Ini ini;
    ini.Load(path);
    std::string sec = Format("game_%08X", PlayedGame());
    auto& cars = fleet::Cars();
    int old = ini.GetInt(sec, "count", 0);
    ini.SetInt(sec, "count", (int)cars.size());
    for (size_t i = 0; i < cars.size(); ++i) {
        const fleet::Car& c = cars[i];
        std::string v = Format("%d,%d,%d,%d,%d,%d,%d", c.model, c.colors[0], c.colors[1], c.colors[2], c.colors[3], c.paintjob,
                               c.wrecked ? 1 : 0);
        for (int16_t u : c.upgrades) v += Format(",%d", u);
        ini.Set(sec, Format("car_%zu", i), v);
    }
    for (int i = (int)cars.size(); i < old; ++i) ini.Set(sec, Format("car_%d", i), "");
    if (!ini.Save(path)) LOGW("Car shop: %s could not be written", WideToUtf8(path).c_str());
}

void ReadFile() {
    g_fileRead = true, g_fileGame = PlayedGame();
    std::wstring path = FilePath();
    std::vector<fleet::Car> cars;
    Ini ini;
    if (!path.empty() && ini.Load(path)) {
        std::string sec = Format("game_%08X", g_fileGame);
        int n = std::clamp(ini.GetInt(sec, "count", 0), 0, 100);
        for (int i = 0; i < n; ++i) {
            std::vector<std::string> f = Split(ini.Get(sec, Format("car_%d", i)), ',');
            if (f.size() < 22) continue;
            fleet::Car c;
            c.model = (uint16_t)atoi(f[0].c_str());
            for (int k = 0; k < 4; ++k) c.colors[k] = (uint8_t)atoi(f[1 + k].c_str());
            c.paintjob = (int8_t)atoi(f[5].c_str());
            c.wrecked = atoi(f[6].c_str()) != 0;
            for (int k = 0; k < 15; ++k) c.upgrades[k] = (int16_t)atoi(f[7 + k].c_str());
            if (c.model >= 400 && c.model < 612) cars.push_back(c);
        }
    }
    fleet::Cars() = std::move(cars);
    LOGI("Car shop: %zu cars of game %08X from coop_cars.ini", fleet::Cars().size(), g_fileGame);
}

void Save() {
    if (FromProfile()) SaveProfileNow();
    else SaveFile();
}

// ---------------------------------------------------------------- delivery
struct Delivery {
    int car = -1;           // index in the fleet, -1: none
    int stage = 0;          // 0 the model, 1 the car, 2 its parts
    bool fresh = false;     // just bought: the game's own colours for its model, kept as they come
    uint64_t sinceMs = 0;
    int handle = -1;
    int paid = 0;           // given back if it fails
} g_del;
int g_delivered = -1, g_deliveredHandle = -1;  // the owned car out in the world
int g_blip = 0;
uint64_t g_blipUntil = 0, g_lookMs = 0;

void Fail(const char* why) {
    if (g_del.paid) Cmd(0x0109).I(0).I(g_del.paid).Run();  // ADD_SCORE: back
    ui::TheChat().AddError(why);
    LOGW("Car shop: delivery of car %d failed (stage %d)", g_del.car, g_del.stage);
    if (g_del.handle >= 0 && GetVehicle(g_del.handle)) Cmd(0x00A6).I(g_del.handle).Run();  // DELETE_CAR
    if (g_del.stage >= 1 && g_del.car >= 0 && g_del.car < (int)fleet::Cars().size()) MarkModelNotNeeded(fleet::Cars()[g_del.car].model);
    g_del = {};
}

bool Empty(CVehicle* v) {
    if (v->Driver()) return false;
    for (int i = 0; i < 8; ++i)
        if (v->Passengers()[i]) return false;
    return true;
}

// the road by the player (the nearest car node, with its heading), else 4 m to its side; a place nothing stands on
bool Spot(CVector& at, float& heading) {
    CPlayerPed* me = FindPlayerPed(0);
    CVector p = me->GetPosition();
    float x = 0, y = 0, z = 0, h = 0;
    Cmd(0x03D3).F(p.x).F(p.y).F(p.z).Out(&x).Out(&y).Out(&z).Out(&h).Run();  // GET_CLOSEST_CAR_NODE_WITH_HEADING
    std::vector<std::pair<CVector, float>> tries;
    if (std::hypot(x - p.x, y - p.y) < 40.0f && std::fabs(z - p.z) < 8.0f) tries.push_back({{x, y, z + 0.8f}, h});
    float rot = me->CurrentRotation();
    for (float turn : {-1.5708f, 1.5708f, 3.1416f, 0.0f}) {
        CVector q = p + CVector{std::cos(rot + turn) * 4.5f, std::sin(rot + turn) * 4.5f, 0.0f};
        bool ground = false;
        float gz = Call<0x5696C0, float>(q.x, q.y, p.z + 2.0f, &ground, (CEntity**)nullptr);  // CWorld::FindGroundZFor3DCoord
        if (ground && std::fabs(gz - (p.z - 1.0f)) < 2.0f) tries.push_back({{q.x, q.y, gz + 0.8f}, rot * 57.29578f});
    }
    for (auto& [q, hd] : tries)
        if (!Cmd(0x0339).F(q.x - 1.5f).F(q.y - 1.5f).F(q.z - 0.5f).F(q.x + 1.5f).F(q.y + 1.5f).F(q.z + 2.0f).I(0).I(1).I(1).I(0).I(0).Run()) {
            at = q, heading = hd;  // IS_AREA_OCCUPIED: no car or person there
            return true;
        }
    return false;
}

void TakeAwayDelivered() {
    CVehicle* v = g_deliveredHandle >= 0 ? GetVehicle(g_deliveredHandle) : nullptr;
    if (v) {
        if (Empty(v)) Cmd(0x00A6).I(g_deliveredHandle).Run();  // DELETE_CAR
        else Cmd(0x01C3).I(g_deliveredHandle).Run();             // MARK_CAR_AS_NO_LONGER_NEEDED: someone drives it on
    }
    if (g_blip) Cmd(0x0164).I(g_blip).Run(), g_blip = 0;  // REMOVE_BLIP
    g_delivered = g_deliveredHandle = -1;
}

void LookOf(CVehicle* v, fleet::Car& c) {
    memcpy(c.colors, v->Colors(), 4);
    for (int i = 0; i < 15; ++i) c.upgrades[i] = (int16_t)v->Upgrades()[i];
    int pj = -1;
    Cmd(0x0988).I(GetVehicleRef(v)).Out(&pj).Run();  // GET_CURRENT_VEHICLE_PAINTJOB
    c.paintjob = (int8_t)pj;
}

void StepDelivery() {
    if (g_del.car < 0) return;
    if (g_del.car >= (int)fleet::Cars().size()) return Fail(TR("Доставка не удалась.", "The delivery failed."));
    fleet::Car& car = fleet::Cars()[g_del.car];
    if (g_del.stage == 0) {
        RequestModel(car.model);
        if (!IsModelLoaded(car.model)) {
            if (NowMs() - g_del.sinceMs > 15000) Fail(TR("Машина не загрузилась. Деньги возвращены.", "The car did not load. Your money is back."));
            return;
        }
        CVector at;
        float heading = 0;
        if (!Spot(at, heading)) {
            if (NowMs() - g_del.sinceMs > 15000) Fail(TR("Рядом нет места для машины. Деньги возвращены.", "There is no room for the car near you. Your money is back."));
            return;
        }
        TakeAwayDelivered();
        int h = -1;
        Cmd(0x00A5).I(car.model).F(at.x).F(at.y).F(at.z).Out(&h).Run();  // CREATE_CAR
        CVehicle* v = h >= 0 ? GetVehicle(h) : nullptr;
        if (!v) return Fail(TR("Доставка не удалась. Деньги возвращены.", "The delivery failed. Your money is back."));
        Cmd(0x0175).I(h).F(heading).Run();  // SET_CAR_HEADING
        if (g_del.fresh) LookOf(v, car);    // its own colours, as the game picked them for the model
        else memcpy(v->Colors(), car.colors, 4);
        v->DoorLock() = 1;                  // CARLOCK_UNLOCKED
        g_del.handle = h, g_del.stage = 1, g_del.sinceMs = NowMs();
        return;
    }
    CVehicle* v = GetVehicle(g_del.handle);
    if (!v) return Fail(TR("Доставка не удалась. Деньги возвращены.", "The delivery failed. Your money is back."));
    // its parts, each once its model is in (a part this game has not, or one its mod shops would not fit on it, stays off)
    bool waiting = false;
    for (int16_t want : car.upgrades) {
        if (want < 0 || std::find(v->Upgrades(), v->Upgrades() + 15, (uint16_t)want) != v->Upgrades() + 15) continue;
        if (!IsValidModel(want) || !Call<0x49B010, bool>(want, v)) continue;  // IsValidModForVehicle, as entities/vehicle checks it
        Cmd(0x06E9).I(want).Run();  // REQUEST_VEHICLE_MOD
        if (!Cmd(0x06EA).I(want).Run()) {  // HAS_VEHICLE_MOD_LOADED
            waiting = true;
            continue;
        }
        int slot = 0;
        Cmd(0x06E7).I(g_del.handle).I(want).Out(&slot).Run();  // ADD_VEHICLE_MOD
    }
    if (waiting && NowMs() - g_del.sinceMs < 6000) return;
    if (car.paintjob >= 0 && car.paintjob < 4) Cmd(0x06ED).I(g_del.handle).I(car.paintjob).Run();  // GIVE_VEHICLE_PAINTJOB
    MarkModelNotNeeded(car.model);  // the car holds it now
    g_delivered = g_del.car, g_deliveredHandle = g_del.handle;
    if (Net().Online()) Vehicles::Instance().EnsureNetworked(v);
    Cmd(0x0186).I(g_deliveredHandle).Out(&g_blip).Run();  // ADD_BLIP_FOR_CAR: where it stands, for a minute
    g_blipUntil = NowMs() + 60000;
    ui::TheChat().AddSystem(Format(TR("%s доставлена рядом с вами.", "Your %s has been delivered near you."),
                                   carshop::NameOf(car.model).c_str()));
    LOGI("Car shop: car %d (model %d) delivered, handle %d", g_del.car, car.model, g_deliveredHandle);
    if (g_del.fresh) Save();  // its colours
    g_del = {};
}

// the car out in the world: its tuning kept, its end noticed
void WatchDelivered() {
    if (g_delivered < 0) return;
    CVehicle* v = GetVehicle(g_deliveredHandle);
    if (g_delivered >= (int)fleet::Cars().size()) return TakeAwayDelivered();
    fleet::Car& car = fleet::Cars()[g_delivered];
    if (g_blip && (NowMs() > g_blipUntil || !v || (FindPlayerPed(0)->InVehicle() && FindPlayerPed(0)->Vehicle() == v)))
        Cmd(0x0164).I(g_blip).Run(), g_blip = 0;  // REMOVE_BLIP: found, or a minute on
    if (!v) {  // gone without burning (another world loaded, a script took it): it waits in the shop
        LOGI("Car shop: car %d is gone (not destroyed)", g_delivered);
        g_delivered = g_deliveredHandle = -1;
        return;
    }
    // sunk counts as destroyed: the game never wrecks a car under water, and it stood there "out with you" for good
    static game::Sinking sinking;
    static int sinkingFor = -1;
    if (sinkingFor != g_deliveredHandle) sinking = {}, sinkingFor = g_deliveredHandle;
    if (v->Status() == kWrecked || sinking.Sunk(v, 5000)) {
        car.wrecked = true;
        Save();
        ui::TheChat().AddError(Format(TR("Ваша %s уничтожена. Ремонт в магазине машин: $%d.", "Your %s was destroyed. Repair it in the car shop: $%d."),
                                      carshop::NameOf(car.model).c_str(), carshop::RepairCost(car.model)));
        LOGI("Car shop: car %d (model %d) destroyed", g_delivered, car.model);
        Cmd(0x01C3).I(g_deliveredHandle).Run();  // MARK_CAR_AS_NO_LONGER_NEEDED: the wreck is the street's
        if (g_blip) Cmd(0x0164).I(g_blip).Run(), g_blip = 0;
        g_delivered = g_deliveredHandle = -1;
        return;
    }
    if (NowMs() - g_lookMs < 1000) return;
    g_lookMs = NowMs();
    fleet::Car now = car;
    LookOf(v, now);
    if (memcmp(now.colors, car.colors, 4) || memcmp(now.upgrades, car.upgrades, sizeof(now.upgrades)) || now.paintjob != car.paintjob) {
        car = now;
        Save();
        LOGI("Car shop: car %d's tuning kept (paint job %d)", g_delivered, car.paintjob);
    }
}

class CarShop : public Module {
public:
    const char* Name() const override { return "CarShop"; }
    void OnGameStarted() override {
        g_del = {};  // another world: what was out is gone with the old one
        g_delivered = g_deliveredHandle = -1, g_blip = 0;
    }
    void OnSessionStart() override { g_fileRead = false; }
    void OnSessionEnd() override { g_fileRead = false; }
    void OnPostProcess() override {
        if (!core::IsPlayerReady()) return;
        BuildCatalogue();
        if (!FromProfile() && (!g_fileRead || g_fileGame != PlayedGame())) ReadFile();
        StepDelivery();
        WatchDelivered();
    }
    static CarShop& Instance() {
        static CarShop m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&CarShop::Instance()); }
} g_reg;
}  // namespace

namespace carshop {

const std::vector<Offer>& Catalogue() { return g_catalogue; }

int PriceOf(uint16_t model) {
    for (const Offer& o : g_catalogue)
        if (o.model == model) return o.price;
    return 0;
}

std::string NameOf(uint16_t model) {
    for (const Offer& o : g_catalogue)
        if (o.model == model) return o.name;
    return Format("%d", model);
}

int RepairCost(uint16_t model) { return PriceOf(model) * kRepairPercent / 100; }

bool Usable(std::string& why) {
    why.clear();
    CPlayerPed* me = FindPlayerPed(0);
    if (!core::IsPlayerReady() || !me) return false;
    if (g_catalogue.empty()) why = TR("Магазин ещё не готов.", "The shop is not ready yet.");
    else if (me->AreaCode() != 0) why = TR("Машины доставляют только на улицу.", "Cars are delivered outdoors only.");
    else if (core::IsOnMission() || HostMissionRecent(0)) why = TR("Во время миссии магазин машин закрыт.", "The car shop is closed during a mission.");
    else if (FromProfile() && !ProfileApplied()) why = TR("Подождите, ваш профиль ещё загружается.", "Wait, your profile is still loading.");
    return why.empty();
}

bool Delivering() { return g_del.car >= 0; }
int DeliveredCar() { return g_delivered; }

bool Deliver(size_t i, std::string& why) {
    if (!Usable(why)) return false;
    auto& cars = fleet::Cars();
    if (i >= cars.size()) return false;
    if (cars[i].wrecked) return why = TR("Сначала машину нужно отремонтировать.", "The car needs a repair first."), false;
    if (Delivering()) return why = TR("Машину уже везут.", "A car is on its way already."), false;
    if (Money() < kDelivery) return why = Format(TR("Доставка стоит $%d.", "The delivery costs $%d."), kDelivery), false;
    Pay(kDelivery);
    g_del = {};
    g_del.car = (int)i, g_del.sinceMs = NowMs(), g_del.paid = kDelivery;
    LOGI("Car shop: delivery of car %zu (model %d)", i, cars[i].model);
    return true;
}

bool Buy(uint16_t model, std::string& why) {
    if (!Usable(why)) return false;
    int price = PriceOf(model);
    if (price <= 0) return false;
    if (Delivering()) return why = TR("Машину уже везут.", "A car is on its way already."), false;
    if (fleet::Cars().size() >= 100) return why = TR("У вас уже 100 машин.", "You have 100 cars already."), false;
    if (Money() < price + kDelivery)
        return why = Format(TR("Нужно $%d (машина и доставка).", "You need $%d (the car and its delivery)."), price + kDelivery), false;
    Pay(price + kDelivery);
    fleet::Car car;
    car.model = model;
    fleet::Cars().push_back(car);
    Save();
    g_del = {};
    g_del.car = (int)fleet::Cars().size() - 1, g_del.sinceMs = NowMs(), g_del.fresh = true, g_del.paid = kDelivery;
    ui::TheChat().AddSystem(Format(TR("Вы купили %s за $%d. Её уже везут.", "You bought a %s for $%d. It is on its way."), NameOf(model).c_str(), price));
    LOGI("Car shop: bought model %d for $%d", model, price);
    return true;
}

bool Repair(size_t i, std::string& why) {
    if (!Usable(why)) return false;
    auto& cars = fleet::Cars();
    if (i >= cars.size() || !cars[i].wrecked) return false;
    int cost = RepairCost(cars[i].model);
    if (Money() < cost) return why = Format(TR("Ремонт стоит $%d.", "The repair costs $%d."), cost), false;
    Pay(cost);
    cars[i].wrecked = false;
    Save();
    ui::TheChat().AddSystem(Format(TR("%s отремонтирована за $%d.", "Your %s is repaired for $%d."), NameOf(cars[i].model).c_str(), cost));
    LOGI("Car shop: car %zu repaired for $%d", i, cost);
    return true;
}

}  // namespace carshop

}  // namespace coop
