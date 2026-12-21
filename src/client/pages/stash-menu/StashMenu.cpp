// The weapons' stash window (StashMenu.h); the stash itself is features/property and entities/house.
#include "pages/stash-menu/StashMenu.h"

#include <algorithm>
#include <string>

#include "common/lib/util/Util.h"
#include "entities/house/House.h"
#include "features/property/Property.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"
#include "shared/ui/renderer/Renderer.h"
#include "shared/ui/widgets/Widgets.h"
#include "shared/config/Config.h"

namespace coop::ui {

namespace {
using w::kSaBlue, w::kSaMuted, w::kSaGreen, w::kSaLine, w::kSaSlate;
bool g_visible = false;

// eWeaponType's names, as the game's weapon list has them
std::string WeaponName(int type) {
    switch (type) {
    case 1: return TR("кастет", "brass knuckles");
    case 2: return TR("клюшка для гольфа", "golf club");
    case 3: return TR("дубинка", "nightstick");
    case 4: return TR("нож", "knife");
    case 5: return TR("бита", "baseball bat");
    case 6: return TR("лопата", "shovel");
    case 7: return TR("кий", "pool cue");
    case 8: return TR("катана", "katana");
    case 9: return TR("бензопила", "chainsaw");
    case 10: return TR("фиолетовый дилдо", "purple dildo");
    case 11: return TR("дилдо", "dildo");
    case 12: return TR("вибратор", "vibrator");
    case 13: return TR("серебряный вибратор", "silver vibrator");
    case 14: return TR("цветы", "flowers");
    case 15: return TR("трость", "cane");
    case 16: return TR("граната", "grenade");
    case 17: return TR("слезоточивый газ", "tear gas");
    case 18: return TR("коктейль Молотова", "molotov cocktail");
    case 22: return TR("пистолет", "pistol");
    case 23: return TR("пистолет с глушителем", "silenced pistol");
    case 24: return "Desert Eagle";
    case 25: return TR("дробовик", "shotgun");
    case 26: return TR("обрез", "sawn-off shotgun");
    case 27: return TR("боевой дробовик", "combat shotgun");
    case 28: return "Micro Uzi";
    case 29: return "MP5";
    case 30: return "AK-47";
    case 31: return "M4";
    case 32: return "Tec-9";
    case 33: return TR("винтовка", "country rifle");
    case 34: return TR("снайперская винтовка", "sniper rifle");
    case 35: return TR("РПГ", "rocket launcher");
    case 36: return TR("самонаводящаяся ракета", "heat-seeking rocket launcher");
    case 37: return TR("огнемёт", "flamethrower");
    case 38: return TR("миниган", "minigun");
    case 39: return TR("сумка со взрывчаткой", "satchel charges");
    case 40: return TR("детонатор", "detonator");
    case 41: return TR("баллончик с краской", "spray can");
    case 42: return TR("огнетушитель", "fire extinguisher");
    case 43: return TR("фотоаппарат", "camera");
    case 44: return TR("очки ночного видения", "night vision goggles");
    case 45: return TR("тепловизор", "thermal goggles");
    case 46: return TR("парашют", "parachute");
    default: break;
    }
    return Format(TR("оружие %d", "weapon %d"), type);
}

// melee weapons and the rest without rounds show none
std::string WeaponText(int type, int ammo) {
    if (!type) return "";
    bool rounds = (type >= 16 && type <= 18) || (type >= 22 && type <= 43);
    return rounds ? Format("%s  %d", WeaponName(type).c_str(), ammo) : WeaponName(type);
}
}  // namespace

void SetStashMenuVisible(bool visible) {
    if (visible == g_visible) return;
    g_visible = visible;
    if (visible && TheChat().IsOpen()) TheChat().Close();
    if (!visible && core::ConnectMenuVisible()) return;  // F9 opened over it keeps the mouse and the keys
    In().SetKeyboardCapture(visible);
    In().SetMouseCapture(visible);
}

bool IsStashMenuVisible() { return g_visible; }

bool ToggleStashMenu() {
    if (g_visible) return SetStashMenuVisible(false), true;
    if (game::MenuActive() || core::ConnectMenuVisible()) return false;
    std::string why;
    if (property::StashHouse(why) < 0) {
        if (why.empty()) return false;  // in no house: the key is the game's
        TheChat().AddSystem(why);
        return true;
    }
    SetStashMenuVisible(true);
    return true;
}

void RenderStashMenu() {
    if (!g_visible) return;
    std::string why;
    int k = property::StashHouse(why);
    if (k < 0 || game::MenuActive() || core::ConnectMenuVisible()) return SetStashMenuVisible(false);
    game::CPlayerPed* me = game::FindPlayerPed(0);
    const house::Stash& stash = house::Stashes()[k];
    auto& g = Gfx();
    auto& st = In().State();
    float s = g.Scale(), lh = g.LineHeight(FONT_NORMAL), sh = g.LineHeight(FONT_SMALL), mh = g.LineHeight(FONT_MENU);
    float rowH = lh + 12 * s, gap = 5 * s, pad = 32 * s, room = mh * 1.6f;
    std::string title = Format(TR("Тайник: %s", "Stash: %s"), house::HouseName(k).c_str());
    const char* hint = TR("Нажмите на оружие, чтобы переложить его.", "Click a weapon to move it over.");
    // the slots with anything on either side
    int rows[house::kSlots], n = 0;
    for (int i = 0; i < house::kSlots; ++i)
        if (me->Weapons()[i].type || stash[i].type) rows[n++] = i;
    float W = std::max(760 * s, g.TextWidth(FONT_SMALL, hint) + 2 * pad), cw = W - 2 * pad, colW = (cw - 12 * s) * 0.5f;
    float H = 24 * s + mh + 8 * s + sh + 14 * s + sh + 8 * s + std::max(n, 1) * (rowH + gap) + 14 * s + rowH + 22 * s;
    float x = (g.Width() - W) * 0.5f, y = std::max(16 * s, (g.Height() - H) * 0.45f), cx = x + pad, cy = y + 24 * s;
    w::BeginFrame();
    g.Rect(x, y, W, H, 0xF0000000);
    g.RectOutline(x, y, W, H, kSaLine, std::max(1.0f, s));
    g.Text(FONT_MENU, cx, cy, title, kSaBlue, TEXT_SHADOW);
    cy += mh + 8 * s;
    g.Text(FONT_SMALL, cx, cy, hint, kSaMuted, TEXT_SHADOW);
    cy += sh + 14 * s;
    g.Text(FONT_SMALL, cx, cy, TR("У вас", "On you"), kSaSlate, TEXT_SHADOW);
    g.Text(FONT_SMALL, cx + colW + 12 * s, cy, TR("В тайнике", "In the stash"), kSaSlate, TEXT_SHADOW);
    cy += sh + 8 * s;
    int putIn = -1, takeOut = -1;
    auto cell = [&](float cellX, int type, int ammo) {
        bool hover = type && st.mouseX >= cellX && st.mouseX < cellX + colW && st.mouseY >= cy && st.mouseY < cy + rowH;
        g.Rect(cellX, cy, colW, rowH, hover ? 0xFF16202A : 0xFF090C10);
        if (hover) g.RectOutline(cellX, cy, colW, rowH, kSaBlue, std::max(1.0f, s));
        g.Text(FONT_NORMAL, cellX + 12 * s, cy + (rowH - lh) * 0.5f, type ? WeaponText(type, ammo) : "-",
               type ? (hover ? 0xFFFFFFFF : 0xFFE6E9EF) : kSaSlate, TEXT_SHADOW);
        return hover && st.lmbPressed;
    };
    if (!n) g.Text(FONT_NORMAL, cx, cy + (rowH - lh) * 0.5f, TR("Ни у вас, ни в тайнике оружия нет.", "No weapons on you or in the stash."),
                   kSaSlate, TEXT_SHADOW);
    for (int r = 0; r < n; ++r) {
        int i = rows[r];
        if (cell(cx, me->Weapons()[i].type, me->Weapons()[i].ammoTotal)) putIn = i;
        if (cell(cx + colW + 12 * s, stash[i].type, stash[i].ammo)) takeOut = i;
        cy += rowH + gap;
    }
    if (!n) cy += rowH + gap;
    cy += 14 * s;
    const char* allIn = TR("Сложить всё", "Put everything in");
    const char* allOut = TR("Забрать всё", "Take everything");
    const char* close = TR("Закрыть", "Close");
    float bx = cx;
    bool inAll = w::Button("stashin", bx, cy, g.TextWidth(FONT_MENU, allIn) + 2 * room, rowH, allIn);
    bx += g.TextWidth(FONT_MENU, allIn) + 2 * room + 12 * s;
    bool outAll = w::Button("stashout", bx, cy, g.TextWidth(FONT_MENU, allOut) + 2 * room, rowH, allOut);
    bool closing = w::Button("stashclose", cx + cw - g.TextWidth(FONT_MENU, close) - 2 * room, cy, g.TextWidth(FONT_MENU, close) + 2 * room,
                             rowH, close);
    w::EndFrame();
    w::DrawCursor();
    if (putIn >= 0) property::PutIn(putIn);
    if (takeOut >= 0) property::TakeOut(takeOut);
    if (inAll) property::PutAllIn();
    if (outAll) property::TakeAllOut();
    if (closing) SetStashMenuVisible(false);
}

}  // namespace coop::ui
