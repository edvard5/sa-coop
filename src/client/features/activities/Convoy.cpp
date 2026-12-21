// The convoy (Activities.h). The host's game puts an armoured truck (the Securicar) out now and then (every 8 to 15
// minutes, /convoy at once) at a street of one of the towns, and tells everybody the district it waits in, with a radar
// mark near it and the drop far away (21.12.2026, the players' wish: it turns up somewhere, the players go for it).
// The truck is made by the game of the first player who comes near (its ground is there then; the host's word decides
// whose when two do), and anyone drives it; the game of whoever drives it sends the gangs after it, cars that keep driving
// at the truck with gunmen firing at its driver (their people and cars go to the other games as any of that game's). The
// host's game watches the truck: wrecked, past its strength or under water the job fails; at the drop its pay, less what
// it was damaged, is split by the players there. Left alone for 15 minutes it goes.
#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/player/Players.h"
#include "entities/vehicle/Vehicles.h"
#include "features/activities/Activities.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/game/Water.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"

namespace coop::activities {

namespace {
using namespace game;
using game::script::Cmd;

enum : uint8_t { OP_REQUEST = 1, OP_START = 2, OP_TRUCK = 3, OP_END = 4 };
enum : uint8_t { END_FAILED = 0, END_DELIVERED = 1, END_SANK = 2, END_LATE = 3, END_STOPPED = 4, END_LEFT = 5 };  // OP_END's
constexpr int kTruckModel = 428;  // securica
constexpr float kTruckHealth = 2500.0f;
constexpr float kDropRadius = 15.0f, kPaidRadius = 150.0f, kMakeRadius = 120.0f;
constexpr uint64_t kJobMs = 25 * 60 * 1000, kLeftMs = 15 * 60 * 1000, kWaveMs = 30000;
constexpr uint8_t kWrecked = 5;  // STATUS_WRECKED
// the gangs: cars, people (Ballas), their guns
constexpr int kGangCars[] = {412, 492, 566, 467};
constexpr int kGangPeds[] = {102, 103, 104};
constexpr int kGangGun = 28, kGangGunModel = 352;  // Micro Uzi

// streets of the towns where a truck waits (rough: it stands by the nearest road there)
const std::vector<Spot> kStreets = {
    {2495.0f, -1687.0f, 13.5f}, {1480.0f, -1640.0f, 14.0f}, {1740.0f, -1860.0f, 13.5f}, {2760.0f, -2450.0f, 13.6f},
    {1970.0f, -1200.0f, 25.6f}, {2215.0f, -1150.0f, 25.8f}, {1940.0f, -1770.0f, 13.5f}, {850.0f, -1600.0f, 13.5f},
    {-2026.0f, 157.0f, 29.0f},  {-1700.0f, 30.0f, 3.5f},    {-2270.0f, -60.0f, 35.3f},  {2030.0f, 1340.0f, 10.8f},
    {2025.0f, 1010.0f, 10.8f},  {2330.0f, 25.0f, 26.5f},    {1300.0f, 270.0f, 19.5f},   {-150.0f, 1150.0f, 19.7f},
};
// the drops: streets at the edge of each town (a circle of 15 m)
const std::vector<Spot> kDepots = {
    {2770.0f, -2410.0f, 13.6f}, {1960.0f, -2180.0f, 13.5f}, {-1700.0f, 30.0f, 3.5f},  {-2040.0f, 170.0f, 28.8f},
    {2030.0f, 1340.0f, 10.8f},  {-120.0f, 1120.0f, 19.7f},  {1300.0f, 280.0f, 19.5f}, {-2150.0f, -2420.0f, 30.6f},
    {-2450.0f, 2300.0f, 4.9f},  {-1430.0f, 2620.0f, 55.8f}, {2290.0f, 40.0f, 26.5f},  {-77.0f, -1136.0f, 1.0f},
};

struct Job {
    bool on = false;
    Spot spot{}, drop{};
    int reward = 0;
    float angle = 0;           // the area mark's side off the truck
    uint16_t truck = 0;        // its network id once made
    uint16_t made = 0;         // the one this game made (deleted if another game's was taken)
    int madeHandle = -1;
    int areaBlip = -1, truckBlip = -1, truckBlipFor = -1, dropBlip = -1;
    uint64_t waveMs = 0, enteredMs = 0;
    int wantedAtEntry = 0;
    bool driving = false;
} g_job;
struct Gang {
    int car = -1;
    std::vector<int> peds;
};
std::vector<Gang> g_gangs;  // what this game sent after the truck
// host
struct HostJob {
    bool on = false;
    uint64_t startMs = 0, checkMs = 0, seenMs = 0, nextAutoMs = 0;
    Writer start{proto::G_ACTIVITY}, truck{proto::G_ACTIVITY};  // again for who joins
} g_host;
std::mt19937 g_rng{std::random_device{}()};
game::Sinking g_sinking;  // host: the truck under water since

float Random(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_rng); }
int& WantedLevel() { return Field<int32_t>(Call<0x56E230, void*>(-1), 0x2C); }  // FindPlayerWanted: CWanted::m_nWantedLevel

CVehicle* Truck() {
    NetVehicle* nv = g_job.on && g_job.truck ? Vehicles::Instance().Find(g_job.truck) : nullptr;
    return nv && Vehicles::Alive(*nv) ? nv->veh : nullptr;
}

void RemoveBlip(int& blip) {
    if (blip >= 0) Cmd(0x0164).I(blip).Run();  // REMOVE_BLIP
    blip = -1;
}

void ReleaseGangs() {
    for (Gang& g : g_gangs) {
        for (int p : g.peds)
            if (GetPed(p)) Cmd(0x01C2).I(p).Run();  // MARK_CHAR_AS_NO_LONGER_NEEDED
        if (GetVehicle(g.car)) Cmd(0x01C3).I(g.car).Run();  // MARK_CAR_AS_NO_LONGER_NEEDED
    }
    g_gangs.clear();
}

void ClearJob() {
    RemoveBlip(g_job.areaBlip);
    RemoveBlip(g_job.truckBlip);
    RemoveBlip(g_job.dropBlip);
    ReleaseGangs();
    g_job = {};
}

void AreaMark() {
    float r = 150.0f;
    Cmd(0x018A).F(g_job.spot.x + std::cos(g_job.angle) * r).F(g_job.spot.y + std::sin(g_job.angle) * r).F(g_job.spot.z).Out(&g_job.areaBlip).Run();
}

// ---------------------------------------------------------------- every game
void OnStart(Reader& r) {
    ClearJob();
    g_job.spot.x = r.F32(), g_job.spot.y = r.F32(), g_job.spot.z = r.F32();
    g_job.drop.x = r.F32(), g_job.drop.y = r.F32(), g_job.drop.z = r.F32();
    g_job.reward = std::clamp(r.I32(), 0, 1000000);
    g_job.angle = r.F32();
    auto sane = [](const Spot& s) { return std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && std::fabs(s.x) < 4000.0f && std::fabs(s.y) < 4000.0f; };
    if (!r.Ok() || !sane(g_job.spot) || !sane(g_job.drop)) return void(g_job = {});
    g_job.on = true;
    AreaMark();
    Cmd(0x018A).F(g_job.drop.x).F(g_job.drop.y).F(g_job.drop.z).Out(&g_job.dropBlip).Run();  // ADD_BLIP_FOR_COORD
    ui::TheChat().AddSystem(Format(TR("Конвой: броневик стоит где-то в районе %s (метка на радаре рядом). Довезите его до %s. Награда до $%d делится между теми, кто будет у точки. Банды нападут в пути!",
                                      "Convoy: an armoured truck is parked somewhere in %s (a radar mark is near it). Take it to %s. Up to $%d, split by those at the drop. Gangs will attack on the way!"),
                                   DistrictAt(g_job.spot.x, g_job.spot.y).c_str(), DistrictAt(g_job.drop.x, g_job.drop.y).c_str(), g_job.reward));
}

void OnTruck(uint16_t id) {
    if (!g_job.on) return;
    g_job.truck = id;
    RemoveBlip(g_job.areaBlip);  // its own mark from now on (OnPostProcess)
    if (g_job.made && g_job.made != id && GetVehicle(g_job.madeHandle)) {  // two games made one: the host took the other
        Cmd(0x00A6).I(g_job.madeHandle).Run();  // DELETE_CAR
        LOGI("Convoy: our truck %04X gave way to %04X", g_job.made, id);
    }
}

void OnEnd(Reader& r) {
    uint8_t outcome = r.U8();
    int share = std::clamp(r.I32(), 0, 1000000);
    uint8_t n = r.U8();
    bool paid = false;
    for (uint8_t i = 0; i < n && r.Ok(); ++i) paid |= r.U8() == Net().MyId();
    if (!r.Ok() || !g_job.on) return;
    ClearJob();
    if (outcome == END_SANK) return ui::TheChat().AddError(TR("Конвой провален: броневик утонул.", "The convoy failed: the truck sank."));
    if (outcome == END_LATE) return ui::TheChat().AddError(TR("Конвой провален: время вышло.", "The convoy failed: time ran out."));
    if (outcome == END_STOPPED) return ui::TheChat().AddSystem(TR("Хост остановил конвой.", "The host stopped the convoy."));
    if (outcome == END_LEFT) return ui::TheChat().AddSystem(TR("Броневик так никто и не забрал, он уехал.", "Nobody took the armoured truck: it has gone."));
    if (outcome != END_DELIVERED) return ui::TheChat().AddError(TR("Конвой провален: броневик уничтожен.", "The convoy failed: the truck was destroyed."));
    if (paid) {
        AddMoney(share);
        ui::TheChat().AddSystem(Format(TR("Броневик доставлен! Ваша доля: $%d.", "The truck is delivered! Your share: $%d."), share));
    } else {
        ui::TheChat().AddSystem(TR("Броневик доставлен. Вас не было у точки, доли нет.", "The truck is delivered. You were not at the drop: no share."));
    }
}

void HostTruck(uint16_t id);  // below

// the truck, made here once our player is near its street (its ground loaded): by the road there, sturdier than one of
// the street's, unlocked and our player's own (a script's car taken would count as a theft: three stars, 21.12.2026)
void MakeTruck() {
    CPlayerPed* me = FindPlayerPed(0);
    CVector p = me->GetPosition();
    if (g_job.truck || g_job.made || me->AreaCode() != 0 || std::hypot(p.x - g_job.spot.x, p.y - g_job.spot.y) > kMakeRadius) return;
    RequestModel(kTruckModel);
    if (!IsModelLoaded(kTruckModel)) return;
    float x = 0, y = 0, z = 0, h = 0;
    Cmd(0x03D3).F(g_job.spot.x).F(g_job.spot.y).F(g_job.spot.z).Out(&x).Out(&y).Out(&z).Out(&h).Run();  // GET_CLOSEST_CAR_NODE_WITH_HEADING
    if (std::hypot(x - g_job.spot.x, y - g_job.spot.y) > 60.0f) x = g_job.spot.x, y = g_job.spot.y, z = GroundAt(x, y, g_job.spot.z);
    int car = -1;
    Cmd(0x00A5).I(kTruckModel).F(x).F(y).F(z + 1.0f).Out(&car).Run();  // CREATE_CAR
    CVehicle* v = GetVehicle(car);
    MarkModelNotNeeded(kTruckModel);
    if (!v) return;
    Cmd(0x0175).I(car).F(h).Run();  // SET_CAR_HEADING
    v->Health() = kTruckHealth;
    v->DoorLock() = 1;               // CARLOCK_UNLOCKED
    Field<uint8_t>(v, 0x42A) |= 2;   // CVehicle::bHasBeenOwnedByPlayer: no theft reported for it
    NetVehicle* nv = Vehicles::Instance().EnsureNetworked(v);
    if (!nv) return void(Cmd(0x00A6).I(car).Run());  // DELETE_CAR
    g_job.made = nv->netId, g_job.madeHandle = car;
    LOGI("Convoy: truck %04X made here at %.0f,%.0f", nv->netId, x, y);
    if (Net().IsHost()) HostTruck(nv->netId);
    else {
        Writer w = Message(KIND_CONVOY, OP_TRUCK);
        w.U16(nv->netId);
        Net().Send(proto::CH_RELIABLE, w);
    }
}

// the gangs, from the game whose player drives the truck: a car on the road behind it, a driver and two gunmen
void SendWave(CVehicle* truck) {
    std::uniform_int_distribution<int> pick(0, 1000);
    int carModel = kGangCars[pick(g_rng) % std::size(kGangCars)];
    int pedModel = kGangPeds[pick(g_rng) % std::size(kGangPeds)];
    for (int m : {carModel, pedModel, kGangGunModel}) RequestModel(m);
    if (!IsModelLoaded(carModel) || !IsModelLoaded(pedModel) || !IsModelLoaded(kGangGunModel)) return;  // next frame
    g_job.waveMs = NowMs();
    CVector at = truck->GetPosition();
    CMatrix* m = truck->Matrix();
    CVector back = m ? at - m->forward * 70.0f : at - CVector{0.0f, 70.0f, 0.0f};
    float x = 0, y = 0, z = 0, h = 0;
    Cmd(0x03D3).F(back.x).F(back.y).F(back.z).Out(&x).Out(&y).Out(&z).Out(&h).Run();  // GET_CLOSEST_CAR_NODE_WITH_HEADING
    float off = std::hypot(x - at.x, y - at.y);
    if (off < 40.0f || off > 140.0f) return;  // no road behind: the next wave
    Gang g;
    Cmd(0x00A5).I(carModel).F(x).F(y).F(z + 0.8f).Out(&g.car).Run();  // CREATE_CAR
    if (!GetVehicle(g.car)) return;
    Cmd(0x0175).I(g.car).F(h).Run();  // SET_CAR_HEADING
    int me = GetPedRef(FindPlayerPed(0));
    for (int seat = -1; seat < 2; ++seat) {
        int p = -1;
        if (seat < 0) Cmd(0x0129).I(g.car).I(7).I(pedModel).Out(&p).Run();  // CREATE_CHAR_INSIDE_CAR, PEDTYPE_GANG1
        else Cmd(0x01C8).I(g.car).I(7).I(pedModel).I(seat).Out(&p).Run();   // CREATE_CHAR_AS_PASSENGER
        if (!GetPed(p)) continue;
        Cmd(0x01B2).I(p).I(kGangGun).I(9999).Run();  // GIVE_WEAPON_TO_CHAR
        if (seat >= 0)  // TASK_DRIVE_BY at our player, from either side, often
            Cmd(0x0713).I(p).I(me).I(-1).F(0.0f).F(0.0f).F(0.0f).F(100.0f).I(4).I(1).I(90).Run();
        g.peds.push_back(p);
    }
    Cmd(0x00AD).I(g.car).F(70.0f).Run();  // SET_CAR_CRUISE_SPEED: faster than a truck can go
    Cmd(0x00AE).I(g.car).I(2).Run();      // SET_CAR_DRIVING_STYLE: through the lights and round the cars
    g_gangs.push_back(g);
    LOGI("Convoy: a gang car (model %d) after the truck, %.0f m behind", carModel, off);
}

void Gangs(CVehicle* truck, bool driving) {
    CPlayerPed* me = FindPlayerPed(0);
    // theirs that are done (wrecked, dead, far): to the streets
    for (auto it = g_gangs.begin(); it != g_gangs.end();) {
        CVehicle* c = GetVehicle(it->car);
        bool gone = !c || c->Status() == kWrecked || (c->GetPosition() - me->GetPosition()).Length() > 350.0f;
        if (!gone) {
            ++it;
            continue;
        }
        for (int p : it->peds)
            if (GetPed(p)) Cmd(0x01C2).I(p).Run();  // MARK_CHAR_AS_NO_LONGER_NEEDED
        if (c) Cmd(0x01C3).I(it->car).Run();        // MARK_CAR_AS_NO_LONGER_NEEDED
        it = g_gangs.erase(it);
    }
    if (!driving || !truck) return;
    static uint64_t steerMs = 0;
    if (NowMs() - steerMs > 500) {  // at the truck as it goes: a little ahead of it while far, right at it when close
        steerMs = NowMs();
        CVector t = truck->GetPosition();
        CMatrix* m = truck->Matrix();
        for (Gang& g : g_gangs)
            if (CVehicle* c = GetVehicle(g.car)) {
                CVector aim = t;
                if (m && (c->GetPosition() - t).Length() > 25.0f) aim = t + m->forward * 15.0f;
                Cmd(0x00A7).I(g.car).F(aim.x).F(aim.y).F(aim.z).Run();  // CAR_GOTO_COORDINATES
            }
    }
    if (g_gangs.size() < 2 && NowMs() - g_job.waveMs > kWaveMs) SendWave(truck);
}

// ---------------------------------------------------------------- the host
void HostSendBack(Writer& w) {  // to all, and to its own game
    Net().Send(proto::CH_RELIABLE, w);
    Reader r(w.Buffer().data() + 3, w.Buffer().size() - 3);  // past the id, the kind and the op
    uint8_t op = w.Buffer()[2];
    if (op == OP_START) OnStart(r);
    else if (op == OP_TRUCK) OnTruck(r.U16());
    else if (op == OP_END) OnEnd(r);
}

void HostTruck(uint16_t id) {
    if (!g_host.on || g_job.truck) return;  // the first one made is the truck
    Writer w = Message(KIND_CONVOY, OP_TRUCK);
    w.U16(id);
    g_host.truck = w, g_host.seenMs = NowMs();
    HostSendBack(w);
}

void HostEnd(uint8_t outcome) {
    bool ok = outcome == END_DELIVERED;
    std::vector<uint8_t> paid;
    int share = 0;
    if (ok) {
        CVehicle* truck = Truck();
        float left = truck ? std::clamp(truck->Health() / kTruckHealth, 0.25f, 1.0f) : 0.25f;
        auto at = [&](const CVector& p) { return std::hypot(p.x - g_job.drop.x, p.y - g_job.drop.y) < kPaidRadius; };
        if (at(FindPlayerPed(0)->GetPosition())) paid.push_back(Net().MyId());
        for (auto& [id, rp] : Players::Instance().All())
            if (rp.hasState && at(rp.state.pos)) paid.push_back(id);
        share = paid.empty() ? 0 : (int)(g_job.reward * left) / (int)paid.size();
    }
    if (CVehicle* done = Truck()) Cmd(0x01C3).I(GetVehicleRef(done)).Run();  // MARK_CAR_AS_NO_LONGER_NEEDED: the streets'
    Writer w = Message(KIND_CONVOY, OP_END);
    w.U8(outcome);
    w.I32(share);
    w.U8((uint8_t)paid.size());
    for (uint8_t id : paid) w.U8(id);
    g_host = {};
    g_host.nextAutoMs = NowMs() + (uint64_t)(Random(8.0f, 15.0f) * 60000.0f);
    HostSendBack(w);
    LOGI("Convoy: outcome %d, $%d each to %zu", outcome, share, paid.size());
}

void HostStart(uint8_t by) {
    if (g_host.on || g_job.on) return;
    std::vector<Spot> streets = Spots("convoy_streets", kStreets);
    std::shuffle(streets.begin(), streets.end(), g_rng);
    std::vector<Spot> depots = Spots("convoy", kDepots);
    for (const Spot& spot : streets) {
        std::vector<Spot> far;
        for (const Spot& d : depots)
            if (std::hypot(d.x - spot.x, d.y - spot.y) > 1200.0f) far.push_back(d);
        if (far.empty()) continue;
        Spot drop = far[std::uniform_int_distribution<size_t>(0, far.size() - 1)(g_rng)];
        int reward = 8000 + (int)(std::hypot(drop.x - spot.x, drop.y - spot.y) * 4.0f);
        Writer w = Message(KIND_CONVOY, OP_START);
        w.F32(spot.x), w.F32(spot.y), w.F32(spot.z);
        w.F32(drop.x), w.F32(drop.y), w.F32(drop.z);
        w.I32(reward);
        w.F32(Random(0.0f, 6.2832f));
        g_host = {};
        g_host.on = true, g_host.startMs = NowMs(), g_host.start = w;
        g_sinking = {};
        HostSendBack(w);
        if (by != Net().MyId() && by != 0xFF) ui::TheChat().AddSystem(Format(TR("%s вызвал конвой.", "%s called a convoy."), Net().PeerName(by).c_str()));
        LOGI("Convoy: a truck waits at %.0f,%.0f for %.0f,%.0f, $%d", spot.x, spot.y, drop.x, drop.y, reward);
        return;
    }
    LOGW("Convoy: no street with a drop far enough");
}

void HandleMessage(uint8_t from, uint8_t op, Reader& r) {
    if (Net().IsHost()) {
        if (op == OP_REQUEST) HostStart(from);
        else if (op == OP_TRUCK) {
            uint16_t id = r.U16();
            if (r.Ok()) HostTruck(id);
        }
        return;
    }
    if (from != Net().HostId()) return;
    if (op == OP_START) OnStart(r);
    else if (op == OP_TRUCK) {
        uint16_t id = r.U16();
        if (r.Ok()) OnTruck(id);
    } else if (op == OP_END) OnEnd(r);
}

class Convoy : public Module {
public:
    const char* Name() const override { return "Convoy"; }
    void OnInstallHooks() override { OnMessage(KIND_CONVOY, HandleMessage); }
    void OnSessionStart() override { g_host.nextAutoMs = NowMs() + 5 * 60000; }  // the first one a few minutes in
    void OnSessionEnd() override {
        ClearJob();
        g_host = {};
    }
    void OnGameStarted() override {  // the old world's blips, people and truck are gone with it
        g_job.areaBlip = g_job.truckBlip = g_job.dropBlip = g_job.truckBlipFor = -1;
        g_job.made = 0, g_job.madeHandle = -1;
        g_gangs.clear();
        if (!g_job.on) return;
        Cmd(0x018A).F(g_job.drop.x).F(g_job.drop.y).F(g_job.drop.z).Out(&g_job.dropBlip).Run();  // ADD_BLIP_FOR_COORD
        if (!g_job.truck) AreaMark();
    }
    void OnPeerJoin(uint8_t) override {
        if (!g_host.on) return;
        Net().Send(proto::CH_RELIABLE, g_host.start);
        if (g_job.truck) Net().Send(proto::CH_RELIABLE, g_host.truck);
    }

    bool OnCommand(const std::string& cmd, const std::vector<std::string>& args) override {
        if (cmd != "convoy") return false;
        std::string op = args.empty() ? "" : ToLower(args[0]);
        if (!Net().Online()) return ui::TheChat().AddError(TR("Конвой - в игре по сети.", "The convoy is for a network game.")), true;
        if (op == "add" || op == "street") {  // a drop, or a street a truck may wait in
            if (!Net().IsHost()) return ui::TheChat().AddError(TR("Точки добавляет хост.", "The host adds the places.")), true;
            CVector p = FindPlayerPed(0)->GetPosition();
            AddSpot(op == "add" ? "convoy" : "convoy_streets", {p.x, p.y, p.z});
            ui::TheChat().AddSystem(op == "add" ? TR("Точка доставки добавлена.", "A drop is added.")
                                                : TR("Место, где может стоять броневик, добавлено.", "A street for the truck is added."));
            return true;
        }
        if (op == "stop") {
            if (!Net().IsHost()) return ui::TheChat().AddError(TR("Остановить конвой может хост.", "The host can stop the convoy.")), true;
            if (g_host.on) HostEnd(END_STOPPED);
            return true;
        }
        if (g_job.on) return ui::TheChat().AddError(TR("Конвой уже идёт.", "A convoy is on already.")), true;
        if (Net().IsHost()) return HostStart(Net().MyId()), true;
        Net().Send(proto::CH_RELIABLE, Message(KIND_CONVOY, OP_REQUEST));
        return true;
    }

    void OnPostProcess() override {
        if (!Net().Online() || !core::IsPlayerReady()) return;
        uint64_t now = NowMs();
        if (Net().IsHost() && !g_host.on && g_host.nextAutoMs && now >= g_host.nextAutoMs) {
            g_host.nextAutoMs = now + 60000;  // tried again in a minute when it cannot start now
            HostStart(0xFF);
        }
        if (!g_job.on) return;
        CPlayerPed* me = FindPlayerPed(0);
        if (!g_job.truck) MakeTruck();
        CVehicle* truck = Truck();
        // its radar mark on whichever copy this game has of it now
        int handle = truck ? GetVehicleRef(truck) : -1;
        if (handle != g_job.truckBlipFor) {
            RemoveBlip(g_job.truckBlip);
            g_job.truckBlipFor = handle;
            if (handle >= 0) Cmd(0x0186).I(handle).Out(&g_job.truckBlip).Run();  // ADD_BLIP_FOR_CAR
        }
        bool driving = truck && me->InVehicle() && me->Vehicle() == truck && truck->Driver() == me;
        // stars the game gives as our player takes the wheel are none of the job's: the gangs are its trouble
        if (driving && !g_job.driving) g_job.enteredMs = now, g_job.wantedAtEntry = WantedLevel();
        if (driving && now - g_job.enteredMs < 3000 && WantedLevel() > g_job.wantedAtEntry) {
            Cmd(0x0110).I(0).Run();  // CLEAR_WANTED_LEVEL
            LOGI("Convoy: the stars of getting into the truck taken off");
        }
        g_job.driving = driving;
        Gangs(truck, driving);
        if (!Net().IsHost() || !g_host.on || now - g_host.checkMs < 500) return;
        g_host.checkMs = now;
        if (!g_job.truck) {  // nobody came for it
            if (now - g_host.startMs > kLeftMs) HostEnd(END_LEFT);
            return;
        }
        if (!truck) {  // its copy here may lag a moment behind a hand-over: gone for good after a while
            if (now - g_host.seenMs > 10000) HostEnd(END_FAILED);
            return;
        }
        g_host.seenMs = now;
        if (truck->Status() == kWrecked || truck->Health() < 250.0f) return HostEnd(END_FAILED);
        if (g_sinking.Sunk(truck)) return HostEnd(END_SANK);
        CVector t = truck->GetPosition();
        if (std::hypot(t.x - g_job.drop.x, t.y - g_job.drop.y) < kDropRadius) return HostEnd(END_DELIVERED);
        if (now - g_host.startMs > kJobMs) return HostEnd(END_LATE);
    }

    static Convoy& Instance() {
        static Convoy m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Convoy::Instance()); }
} g_reg;
}  // namespace

}  // namespace coop::activities
