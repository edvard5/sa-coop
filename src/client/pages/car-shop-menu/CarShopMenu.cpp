// The car shop's window (CarShopMenu.h); the shop itself is features/car-shop, the cars entities/fleet.
#include "pages/car-shop-menu/CarShopMenu.h"

#include <algorithm>
#include <string>
#include <vector>

#include "common/lib/util/Util.h"
#include "entities/fleet/Fleet.h"
#include "features/car-shop/CarShop.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"
#include "shared/ui/renderer/Renderer.h"
#include "shared/ui/widgets/Widgets.h"
#include "shared/config/Config.h"

namespace coop::ui {

namespace {
using w::kSaBlue, w::kSaMuted, w::kSaGreen, w::kSaRed, w::kSaLine, w::kSaSlate;
bool g_visible = false;
bool g_buyPage = false;
int g_top = 0;              // the first row shown of the list
int g_chosen = -1;          // Buy: the model clicked
std::wstring g_search;
std::string g_note;         // the last answer of the shop (what it costs, why not)
uint32_t g_noteColor = 0;
}  // namespace

void SetCarShopMenuVisible(bool visible) {
    if (visible == g_visible) return;
    g_visible = visible;
    g_note.clear();
    if (visible && TheChat().IsOpen()) TheChat().Close();
    if (!visible && core::ConnectMenuVisible()) return;  // F9 opened over it keeps the mouse and the keys
    In().SetKeyboardCapture(visible);
    In().SetMouseCapture(visible);
}

bool IsCarShopMenuVisible() { return g_visible; }

void ToggleCarShopMenu() {
    if (g_visible) return SetCarShopMenuVisible(false);
    if (game::MenuActive() || core::ConnectMenuVisible() || !core::IsPlayerReady()) return;
    std::string why;
    if (!carshop::Usable(why)) {
        if (!why.empty()) TheChat().AddSystem(why);
        return;
    }
    g_buyPage = fleet::Cars().empty();  // nothing bought yet: the shelves first
    g_top = 0, g_chosen = -1;
    SetCarShopMenuVisible(true);
}

void RenderCarShopMenu() {
    if (!g_visible) return;
    std::string why;
    if (game::MenuActive() || core::ConnectMenuVisible() || !carshop::Usable(why)) return SetCarShopMenuVisible(false);
    auto& g = Gfx();
    auto& st = In().State();
    float s = g.Scale(), lh = g.LineHeight(FONT_NORMAL), sh = g.LineHeight(FONT_SMALL), mh = g.LineHeight(FONT_MENU);
    float rowH = lh + 12 * s, gap = 4 * s, pad = 32 * s, room = mh * 1.6f;
    constexpr int kRows = 10;
    float W = 820 * s, cw = W - 2 * pad;
    float H = 24 * s + mh + 14 * s + rowH + 12 * s + rowH + 10 * s + kRows * (rowH + gap) + 10 * s + sh + 12 * s + rowH + 22 * s;
    float x = (g.Width() - W) * 0.5f, y = std::max(16 * s, (g.Height() - H) * 0.45f), cx = x + pad, cy = y + 24 * s;
    w::BeginFrame();
    g.Rect(x, y, W, H, 0xF0000000);
    g.RectOutline(x, y, W, H, kSaLine, std::max(1.0f, s));
    g.Text(FONT_MENU, cx, cy, TR("Магазин машин", "Car shop"), kSaBlue, TEXT_SHADOW);
    g.Text(FONT_NORMAL, cx + cw, cy + (mh - lh) * 0.5f, Format("$%d", game::PlayerInfos()[0].money), kSaGreen, TEXT_RIGHT | TEXT_SHADOW);
    cy += mh + 14 * s;
    const char* mine = TR("Мои машины", "My cars");
    const char* shop = TR("Купить", "Buy");
    float tw = g.TextWidth(FONT_MENU, mine) + 2 * room;
    if (w::Tab("mycars", cx, cy, tw, rowH, mine, !g_buyPage)) g_buyPage = false, g_top = 0, g_note.clear();
    if (w::Tab("buycars", cx + tw + 12 * s, cy, g.TextWidth(FONT_MENU, shop) + 2 * room, rowH, shop, g_buyPage))
        g_buyPage = true, g_top = 0, g_note.clear();
    cy += rowH + 12 * s;

    auto answer = [&](bool ok, const std::string& reason) {
        if (!ok && !reason.empty()) g_note = reason, g_noteColor = kSaRed;
    };
    // the list's rows: the whole of it, kRows shown from g_top, the wheel scrolls
    std::vector<int> rows;
    const auto& offers = carshop::Catalogue();
    auto& cars = fleet::Cars();
    if (g_buyPage) {
        w::TextBox("carsearch", cx, cy, cw * 0.5f, rowH, g_search, 32, false, false, TR("поиск", "search"));
        std::string q = ToLower(Narrow(g_search));
        for (int i = 0; i < (int)offers.size(); ++i)
            if (q.empty() || ToLower(offers[i].name).find(q) != std::string::npos) rows.push_back(i);
    } else {
        g.Text(FONT_SMALL, cx, cy + (rowH - sh) * 0.5f,
               Format(TR("Доставка $%d. Уничтоженную машину нужно отремонтировать: %d%% цены.",
                         "Delivery $%d. A destroyed car needs a repair: %d%% of its price."),
                      carshop::kDelivery, carshop::kRepairPercent),
               kSaMuted, TEXT_SHADOW);
        for (int i = 0; i < (int)cars.size(); ++i) rows.push_back(i);
    }
    cy += rowH + 10 * s;
    float listY = cy, listH = kRows * (rowH + gap);
    if (st.wheel && st.mouseX >= cx && st.mouseX < cx + cw && st.mouseY >= listY && st.mouseY < listY + listH)
        g_top -= st.wheel > 0 ? 3 : -3;
    g_top = std::clamp(g_top, 0, std::max(0, (int)rows.size() - kRows));
    if (rows.empty())
        g.Text(FONT_NORMAL, cx, cy + (rowH - lh) * 0.5f,
               g_buyPage ? TR("Ничего не найдено.", "Nothing found.") : TR("Вы ещё не купили ни одной машины.", "You have not bought a car yet."),
               kSaSlate, TEXT_SHADOW);
    int action = -1;  // My cars: the row whose button was pressed
    for (int r = g_top; r < (int)rows.size() && r < g_top + kRows; ++r) {
        int i = rows[r];
        bool hover = st.mouseX >= cx && st.mouseX < cx + cw && st.mouseY >= cy && st.mouseY < cy + rowH;
        if (g_buyPage) {
            const carshop::Offer& o = offers[i];
            bool lit = g_chosen == o.model;
            g.Rect(cx, cy, cw, rowH, lit ? 0xFF1E2C3A : hover ? 0xFF16202A : 0xFF090C10);
            if (hover || lit) g.RectOutline(cx, cy, cw, rowH, kSaBlue, std::max(1.0f, s));
            g.Text(FONT_NORMAL, cx + 12 * s, cy + (rowH - lh) * 0.5f, o.name, hover || lit ? 0xFFFFFFFF : 0xFFE6E9EF, TEXT_SHADOW);
            g.Text(FONT_NORMAL, cx + cw - 12 * s, cy + (rowH - lh) * 0.5f, Format("$%d", o.price), kSaGreen, TEXT_RIGHT | TEXT_SHADOW);
            if (hover && st.lmbPressed) g_chosen = o.model, g_note.clear();
        } else {
            const fleet::Car& c = cars[i];
            bool out = carshop::DeliveredCar() == i;
            g.Rect(cx, cy, cw, rowH, hover ? 0xFF16202A : 0xFF090C10);
            g.Text(FONT_NORMAL, cx + 12 * s, cy + (rowH - lh) * 0.5f, carshop::NameOf(c.model), 0xFFE6E9EF, TEXT_SHADOW);
            std::string state = c.wrecked ? TR("уничтожена", "destroyed") : out ? TR("рядом с вами", "out with you") : "";
            g.Text(FONT_SMALL, cx + cw * 0.45f, cy + (rowH - sh) * 0.5f, state, c.wrecked ? kSaRed : kSaMuted, TEXT_SHADOW);
            std::string label = c.wrecked ? Format(TR("Ремонт $%d", "Repair $%d"), carshop::RepairCost(c.model))
                                          : Format(TR("Доставить $%d", "Deliver $%d"), carshop::kDelivery);
            float bw = g.TextWidth(FONT_MENU, label) + 2 * room;
            if (w::Button(Format("car%d", i).c_str(), cx + cw - bw, cy, bw, rowH, label, !carshop::Delivering())) action = i;
        }
        cy += rowH + gap;
    }
    cy = listY + listH + 10 * s;
    if (carshop::Delivering()) g_note = TR("Машину везут...", "The car is on its way..."), g_noteColor = kSaMuted;
    else if (rows.size() > (size_t)kRows && g_note.empty())
        g.Text(FONT_SMALL, cx, cy, Format(TR("%d-%d из %zu, колесо мыши листает", "%d-%d of %zu, the mouse wheel scrolls"), g_top + 1,
                                          std::min<int>(g_top + kRows, (int)rows.size()), rows.size()),
               kSaSlate, TEXT_SHADOW);
    if (!g_note.empty()) g.Text(FONT_SMALL, cx, cy, g_note, g_noteColor, TEXT_SHADOW);
    cy += sh + 12 * s;
    float bx = cx;
    bool closeAfter = false;
    if (g_buyPage && g_chosen >= 0) {
        std::string label = Format(TR("Купить %s: $%d + доставка $%d", "Buy %s: $%d + delivery $%d"), carshop::NameOf((uint16_t)g_chosen).c_str(),
                                   carshop::PriceOf((uint16_t)g_chosen), carshop::kDelivery);
        float bw = g.TextWidth(FONT_MENU, label) + 2 * room;
        if (w::Button("buycar", bx, cy, bw, rowH, label, !carshop::Delivering())) {
            std::string reason;
            bool ok = carshop::Buy((uint16_t)g_chosen, reason);
            answer(ok, reason);
            if (ok) g_chosen = -1, g_buyPage = false, g_top = 0, closeAfter = true;  // off to meet it
        }
    }
    const char* close = TR("Закрыть", "Close");
    bool closing = w::Button("carshopclose", cx + cw - g.TextWidth(FONT_MENU, close) - 2 * room, cy,
                             g.TextWidth(FONT_MENU, close) + 2 * room, rowH, close);
    w::EndFrame();
    w::DrawCursor();
    if (action >= 0) {
        std::string reason;
        bool ok = cars[action].wrecked ? carshop::Repair((size_t)action, reason) : carshop::Deliver((size_t)action, reason);
        answer(ok, reason);
        if (ok && !cars[action].wrecked && carshop::Delivering()) SetCarShopMenuVisible(false);  // off to meet it
    }
    if (closing || closeAfter) SetCarShopMenuVisible(false);
}

}  // namespace coop::ui
