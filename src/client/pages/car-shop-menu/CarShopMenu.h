#pragma once

namespace coop::ui {

// The car shop's window (F6, features/car-shop): "My cars" delivers or repairs the cars bought, "Buy" lists the game's road
// vehicles at their prices. It takes the mouse and the keys while open, as F3 does.
void SetCarShopMenuVisible(bool visible);
bool IsCarShopMenuVisible();
void ToggleCarShopMenu();  // in the game only; a word in the chat where the shop is closed
void RenderCarShopMenu();

}  // namespace coop::ui
