// The phone's window (PhoneMenu.h); the calls are features/phone.
#include "pages/phone-menu/PhoneMenu.h"

#include <algorithm>
#include <string>

#include "common/lib/util/Util.h"
#include "entities/player/Players.h"
#include "features/phone/Phone.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"
#include "shared/ui/renderer/Renderer.h"
#include "shared/ui/widgets/Widgets.h"

namespace coop::ui {

namespace {
using w::kSaBlue, w::kSaMuted, w::kSaGreen, w::kSaLine, w::kSaSlate;
bool g_visible = false;
}  // namespace

void SetPhoneMenuVisible(bool visible) {
    if (visible == g_visible) return;
    g_visible = visible;
    if (visible && TheChat().IsOpen()) TheChat().Close();
    if (!visible && core::ConnectMenuVisible()) return;  // F9 opened over it keeps the mouse and the keys
    In().SetKeyboardCapture(visible);
    In().SetMouseCapture(visible);
}

bool IsPhoneMenuVisible() { return g_visible; }

void TogglePhoneMenu() {
    if (g_visible) return SetPhoneMenuVisible(false);
    if (Net().Online() && core::IsPlayerReady() && !game::MenuActive() && !core::ConnectMenuVisible()) SetPhoneMenuVisible(true);
}

void RenderPhoneMenu() {
    if (!g_visible) return;
    auto& net = Net();
    // a call that came in meanwhile has its own box and keys
    if (!net.Online() || !core::IsPlayerReady() || game::MenuActive() || core::ConnectMenuVisible() || !phone::Idle())
        return SetPhoneMenuVisible(false);
    auto& g = Gfx();
    auto& st = In().State();
    float s = g.Scale(), lh = g.LineHeight(FONT_NORMAL), sh = g.LineHeight(FONT_SMALL), mh = g.LineHeight(FONT_MENU);
    float rowH = lh + 16 * s, gap = 6 * s, pad = 32 * s, room = mh * 1.6f;
    const char* title = TR("Телефон", "Phone");
    std::string hint = net.Peers().empty() ? std::string(TR("Звонить некому: других игроков нет.", "There is nobody to call: no other players."))
                                           : std::string(TR("Нажмите на игрока или его цифру.", "Click a player or press their digit."));
    const char* away = TR("не в игре", "not in the game");
    float W = std::max(420 * s, g.TextWidth(FONT_SMALL, hint) + 2 * pad);
    for (auto& [id, p] : net.Peers())
        W = std::max(W, g.TextWidth(FONT_NORMAL, "0  " + p.name) + g.TextWidth(FONT_SMALL, away) + 2 * pad + 60 * s);
    int rows = (int)net.Peers().size();
    float H = 24 * s + mh + 10 * s + sh + 14 * s + rows * (rowH + gap) + 10 * s + rowH + 20 * s;
    float x = (g.Width() - W) * 0.5f, y = std::max(16 * s, (g.Height() - H) * 0.45f), cx = x + pad, cw = W - 2 * pad, cy = y + 24 * s;
    w::BeginFrame();
    g.Rect(x, y, W, H, 0xF0000000);
    g.RectOutline(x, y, W, H, kSaLine, std::max(1.0f, s));
    g.Text(FONT_MENU, cx, cy, title, kSaBlue, TEXT_SHADOW);
    cy += mh + 10 * s;
    g.Text(FONT_SMALL, cx, cy, hint, kSaMuted, TEXT_SHADOW);
    cy += sh + 14 * s;
    int call = -1, n = 0;
    for (auto& [id, p] : net.Peers()) {
        ++n;
        const RemotePlayer* rp = Players::Instance().Get(id);
        bool here = rp && rp->hasState;
        bool hover = here && st.mouseX >= cx && st.mouseX < cx + cw && st.mouseY >= cy && st.mouseY < cy + rowH;
        g.Rect(cx, cy, cw, rowH, hover ? 0xFF16202A : 0xFF090C10);
        if (hover) g.RectOutline(cx, cy, cw, rowH, kSaBlue, std::max(1.0f, s));
        g.Text(FONT_NORMAL, cx + 14 * s, cy + (rowH - lh) * 0.5f, Format("%d  %s", n, p.name.c_str()),
               !here ? kSaSlate : hover ? 0xFFFFFFFF : 0xFFE6E9EF, TEXT_SHADOW);
        g.Text(FONT_SMALL, cx + cw - 14 * s, cy + (rowH - sh) * 0.5f, here ? TR("позвонить", "call") : away, here ? kSaGreen : kSaSlate,
               TEXT_RIGHT | TEXT_SHADOW);
        if (here && hover && st.lmbPressed) call = id;
        for (int vk : st.keyDowns)
            if (here && n <= 9 && (vk == '0' + n || vk == 0x60 + n)) call = id;  // 0x60: the numpad's
        cy += rowH + gap;
    }
    cy += 10 * s;
    const char* close = TR("Закрыть", "Close");
    bool closing = w::Button("close", cx + cw - g.TextWidth(FONT_MENU, close) - room, cy, g.TextWidth(FONT_MENU, close) + 2 * room, rowH, close);
    w::EndFrame();
    w::DrawCursor();
    if (call >= 0) phone::Dial((uint8_t)call);
    if (closing || call >= 0) SetPhoneMenuVisible(false);
}

}  // namespace coop::ui
