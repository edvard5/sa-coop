// Fishing (Activities.h). The game has no rod and no angler's moves: CJ holds the pool cue as the rod (its weapon model as a
// held thing, as the scripts' TASK_PICK_UP_OBJECT holds one), casts it with the grenade's underarm throw, and a fish
// landed is shown in his hand a moment (the sea's own fish1-3, a money bag for a treasure). The holding goes to the other
// games as any held thing does (features/props). The fish sells at once; a big one is told to everybody.
#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "features/activities/Activities.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"
#include "shared/ui/renderer/Renderer.h"

namespace coop::activities {

namespace {
using namespace game;
using game::script::Cmd;

enum : uint8_t { OP_CATCH = 1 };
constexpr int kRodModel = 338;  // poolcue
constexpr int kBagModel = 1550; // cj_money_bag

struct Fish {
    float minKg, maxKg;
    int perKg;        // dollars a kilo (a treasure: dollars in all, by its "weight" 0..1)
    float weight;     // how often
    float zone;       // the green part of the bar: less for the harder ones
    int model;        // shown in the hand, -1: nothing
};
const Fish kFish[] = {
    {0.5f, 1.5f, 0, 12.0f, 0.30f, -1},
    {1.0f, 8.0f, 40, 25.0f, 0.26f, 1599},
    {0.5f, 5.0f, 60, 22.0f, 0.24f, 1600},
    {2.0f, 20.0f, 50, 15.0f, 0.18f, 1604},
    {0.5f, 4.0f, 80, 12.0f, 0.20f, 1599},
    {2.0f, 15.0f, 90, 8.0f, 0.15f, 1600},
    {10.0f, 60.0f, 70, 4.0f, 0.12f, 1604},
    {30.0f, 120.0f, 60, 1.5f, 0.09f, 1604},
    {50.0f, 300.0f, 40, 0.5f, 0.07f, 1604},
    {0.0f, 1.0f, 2500, 0.8f, 0.10f, kBagModel},
};
constexpr int kTreasure = 9, kBoot = 0;
constexpr float kNotableKg = 20.0f;  // a catch from here on is told to everybody

std::string FishName(int i) {
    switch (i) {
    case 0: return TR("старый ботинок", "old boot");
    case 1: return TR("карп", "carp");
    case 2: return TR("окунь", "bass");
    case 3: return TR("сом", "catfish");
    case 4: return TR("форель", "trout");
    case 5: return TR("лосось", "salmon");
    case 6: return TR("тунец", "tuna");
    case 7: return TR("меч-рыба", "swordfish");
    case 8: return TR("акула", "shark");
    case 9: return TR("сундучок с деньгами", "box of money");
    default: return "?";
    }
}

enum class Stage { Off, Casting, Waiting, Bite, Showing } g_stage = Stage::Off;
uint64_t g_stageMs = 0, g_biteAt = 0;
CVector g_at;
int g_fish = -1;
float g_zoneAt = 0.5f, g_speed = 2.0f;
std::mt19937 g_rng{std::random_device{}()};
struct Held {
    int handle = -1;
} g_held;
struct Best {
    std::string who;
    int fish;
    float kg;
};
std::vector<Best> g_best;  // the session's biggest catches, everybody's

float Random(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_rng); }

// something in CJ's right hand, as Emotes holds an emote's thing: an object without collision held by the hold task in the
// upper body's slot, kept when an animation ends
void HoldThing(int model) {
    CPlayerPed* me = FindPlayerPed(0);
    if (g_held.handle >= 0) Cmd(0x0108).I(g_held.handle).Run(), g_held = {};  // DELETE_OBJECT
    if (model < 0) return;
    RequestModel(model);
    if (!IsModelLoaded(model)) LoadModelNow(model);
    CVector p = me->GetPosition();
    int h = -1;
    Cmd(0x029B).I(model).F(p.x).F(p.y).F(p.z).Out(&h).Run();  // CREATE_OBJECT_NO_OFFSET
    CObject* o = h >= 0 ? GetObject(h) : nullptr;
    MarkModelNotNeeded(model);
    if (!o) return;
    Field<uint8_t>(o, 0x13C) = 6;  // OBJECT_MISSION2: no save keeps it
    Cmd(0x0382).I(h).I(0).Run();   // SET_OBJECT_COLLISION
    void* t = Call<0x61A5A0, void*>(0x3C);  // CTask::operator new
    if (!t) return void(Cmd(0x0108).I(h).Run());
    CVector off{0.0f, 0.0f, 0.0f};
    CallMethod<0x6913A0>(t, (CEntity*)o, &off, 6 /* PED_NODE_RIGHT_HAND */, (uint8_t)0x10, 191, 0, true);  // CTaskSimpleHoldEntity
    CallMethod<0x681B60>((uint8_t*)me->Intelligence() + 4, t, 4);  // CTaskManager::SetTaskSecondary(TASK_SECONDARY_PARTIAL_ANIM)
    g_held.handle = h;
}

void Stop(const char* why) {
    HoldThing(-1);
    if (why) ui::TheChat().AddSystem(why);
    g_stage = Stage::Off;
    g_fish = -1;
}

// the water in front of CJ: its surface below his feet (a pier, a bank, a beach), not over a floor
bool WaterAhead() {
    CPlayerPed* me = FindPlayerPed(0);
    CVector p = me->GetPosition();
    float feet = p.z - 1.0f, rot = me->CurrentRotation();
    for (float d : {3.0f, 5.0f, 7.0f}) {
        float x = p.x - std::sin(rot) * d, y = p.y + std::cos(rot) * d, level = 0.0f;
        if (!Call<0x6EB690, bool>(x, y, feet, &level, (uint8_t)0, (CVector*)nullptr)) continue;  // CWaterLevel::GetWaterLevel
        if (level > feet + 0.3f || level < feet - 15.0f) continue;
        if (GroundAt(x, y, level) >= level - 0.3f) continue;  // a floor over it
        return true;
    }
    return false;
}

int PickFish() {
    float total = 0;
    for (const Fish& f : kFish) total += f.weight;
    float r = Random(0.0f, total);
    for (int i = 0; i < (int)std::size(kFish); ++i)
        if ((r -= kFish[i].weight) <= 0) return i;
    return 1;
}

void Land() {
    const Fish& f = kFish[g_fish];
    float kg = g_fish == kTreasure ? 0.0f : std::round(Random(f.minKg, f.maxKg) * 10.0f) / 10.0f;
    int price = g_fish == kTreasure ? (int)Random(500.0f, (float)f.perKg) : (int)(kg * f.perKg);
    if (price > 0) AddMoney(price);
    std::string what = g_fish == kTreasure ? FishName(g_fish) : Format("%s %.1f %s", FishName(g_fish).c_str(), kg, TR("кг", "kg"));
    ui::TheChat().AddSystem(g_fish == kBoot ? Format(TR("Вы выловили %s. Ничего не стоит.", "You fished out an %s. Worth nothing."), FishName(g_fish).c_str())
                                            : Format(TR("Улов: %s, продан за $%d.", "Catch: %s, sold for $%d."), what.c_str(), price));
    LOGI("Fishing: %s, $%d", what.c_str(), price);
    if (g_fish != kBoot) g_best.push_back({Cfg().nickname, g_fish, kg});
    if (Net().Online() && (kg >= kNotableKg || g_fish == kTreasure)) {
        Writer w = Message(KIND_FISH, OP_CATCH);
        w.U8((uint8_t)g_fish);
        w.F32(kg);
        w.I32(price);
        Net().Send(proto::CH_RELIABLE, w);
    }
    HoldThing(f.model);
    g_stage = Stage::Showing, g_stageMs = NowMs();
}

void HandleMessage(uint8_t from, uint8_t op, Reader& r) {
    if (op != OP_CATCH) return;
    uint8_t fish = r.U8();
    float kg = r.F32();
    int price = r.I32();
    if (!r.Ok() || fish >= std::size(kFish) || !(kg >= 0.0f && kg < 1000.0f)) return;
    std::string who = Net().PeerName(from);
    g_best.push_back({who, fish, kg});
    ui::TheChat().AddSystem(fish == kTreasure ? Format(TR("%s выловил сундучок с деньгами ($%d)!", "%s fished out a box of money ($%d)!"), who.c_str(), price)
                                              : Format(TR("%s поймал: %s, %.1f кг!", "%s caught a %s of %.1f kg!"), who.c_str(), FishName(fish).c_str(), kg));
}

class Fishing : public Module {
public:
    const char* Name() const override { return "Fishing"; }
    void OnInstallHooks() override { OnMessage(KIND_FISH, HandleMessage); }
    void OnGameStarted() override { g_stage = Stage::Off, g_held = {}; }
    void OnSessionEnd() override { g_best.clear(); }

    bool OnCommand(const std::string& cmd, const std::vector<std::string>&) override {
        if (cmd != "fish") return false;
        std::vector<Best> best = g_best;
        std::sort(best.begin(), best.end(), [](const Best& a, const Best& b) { return a.kg > b.kg; });
        if (best.empty()) ui::TheChat().AddSystem(Format(TR("Рыбалка: встаньте у воды и нажмите %s.", "Fishing: stand at the water's edge and press %s."),
                                                         ui::KeyName(Cfg().fishKey).c_str()));
        for (size_t i = 0; i < best.size() && i < 5; ++i)
            ui::TheChat().AddSystem(Format("%zu. %s: %s %.1f %s", i + 1, best[i].who.c_str(), FishName(best[i].fish).c_str(), best[i].kg, TR("кг", "kg")));
        return true;
    }

    void OnPostProcess() override {
        if (g_stage == Stage::Off) return;
        CPlayerPed* me = FindPlayerPed(0);
        if (!core::IsPlayerReady() || !me || me->InVehicle() || me->Health() <= 0.0f || (me->GetPosition() - g_at).Length() > 1.5f)
            return Stop(g_stage == Stage::Showing ? nullptr : TR("Рыбалка прервана.", "Fishing stopped."));
        uint64_t now = NowMs();
        if (g_stage == Stage::Casting && now - g_stageMs > 1200) g_stage = Stage::Waiting, g_stageMs = now;
        if (g_stage == Stage::Waiting && now >= g_biteAt) {
            g_fish = PickFish();
            g_zoneAt = Random(0.2f, 0.8f), g_speed = Random(1.6f, 2.8f) + (kFish[g_fish].zone < 0.15f ? 1.0f : 0.0f);
            g_stage = Stage::Bite, g_stageMs = now;
        }
        if (g_stage == Stage::Bite && now - g_stageMs > 4000) Stop(TR("Рыба сорвалась.", "The fish got away."));
        if (g_stage == Stage::Showing && now - g_stageMs > 3000) Stop(nullptr);
    }

    void OnRender() override {
        if (g_stage == Stage::Off || g_stage == Stage::Showing) return;
        auto& g = ui::Gfx();
        float s = g.Scale(), lh = g.LineHeight(ui::FONT_NORMAL);
        float W = 460 * s, x = (g.Width() - W) * 0.5f, y = g.Height() * 0.72f;
        std::string key = ui::KeyName(Cfg().fishKey);
        if (g_stage != Stage::Bite) {
            std::string text = Format(TR("Рыбалка... ждите поклёвку (%s - смотать)", "Fishing... wait for a bite (%s: reel in)"), key.c_str());
            g.Text(ui::FONT_NORMAL, g.Width() * 0.5f, y, text, 0xFFE6E9EF, ui::TEXT_CENTER | ui::TEXT_SHADOW);
            return;
        }
        float t = (NowMs() - g_stageMs) / 1000.0f, mark = 0.5f + 0.5f * std::sin(t * g_speed * 2.0f);
        float zone = kFish[g_fish].zone, barH = 18 * s;
        g.Text(ui::FONT_NORMAL, g.Width() * 0.5f, y - lh - 6 * s, Format(TR("Клюёт! Жмите %s в зелёной зоне", "A bite! Press %s in the green"), key.c_str()),
               0xFFFFFFFF, ui::TEXT_CENTER | ui::TEXT_SHADOW);
        g.Rect(x, y, W, barH, 0xE0101418);
        g.Rect(x + W * (g_zoneAt - zone * 0.5f), y, W * zone, barH, 0xFF5FA04E);
        g.Rect(x + W * mark - 2 * s, y - 4 * s, 4 * s, barH + 8 * s, 0xFFFFFFFF);
    }

    static Fishing& Instance() {
        static Fishing m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Fishing::Instance()); }
} g_reg;
}  // namespace

bool FishKey() {
    CPlayerPed* me = FindPlayerPed(0);
    uint64_t now = NowMs();
    switch (g_stage) {
    case Stage::Off: {
        std::string why;
        if (!ActivityFree(why)) return ui::TheChat().AddSystem(why), true;
        if (!me || me->InVehicle()) return false;
        if (!WaterAhead()) {
            ui::TheChat().AddSystem(TR("Встаньте у самой воды, лицом к ней.", "Stand right at the water, facing it."));
            return true;
        }
        g_at = me->GetPosition();
        HoldThing(kRodModel);
        // the cast: the grenade's underarm throw, once (its block in a frame or two; without it the rod is held all the same)
        Cmd(0x04ED).S("GRENADE").Run();  // REQUEST_ANIMATION
        if (Cmd(0x04EE).S("GRENADE").Run())  // HAS_ANIMATION_LOADED
            Cmd(0x0605).I(GetPedRef(me)).S("WEAPON_throwu").S("GRENADE").F(4.0f).I(0).I(0).I(0).I(0).I(-1).Run();  // TASK_PLAY_ANIM
        g_stage = Stage::Casting, g_stageMs = now, g_biteAt = now + 1200 + (uint64_t)Random(4000.0f, 16000.0f);
        LOGI("Fishing: cast at %.1f,%.1f", g_at.x, g_at.y);
        return true;
    }
    case Stage::Casting:
    case Stage::Waiting:
        Stop(TR("Вы смотали удочку.", "You reeled in."));
        return true;
    case Stage::Bite: {
        float t = (now - g_stageMs) / 1000.0f, mark = 0.5f + 0.5f * std::sin(t * g_speed * 2.0f);
        if (std::fabs(mark - g_zoneAt) <= kFish[g_fish].zone * 0.5f) Land();
        else Stop(TR("Рыба сорвалась.", "The fish got away."));
        return true;
    }
    case Stage::Showing:
        return true;
    }
    return false;
}

}  // namespace coop::activities
