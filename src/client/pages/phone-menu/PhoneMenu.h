#pragma once

namespace coop::ui {

// The phone's window (F3): the other players by name, a click or the number in front of the name calls. It takes the mouse
// and the keys while open, as F2 does.
void SetPhoneMenuVisible(bool visible);
bool IsPhoneMenuVisible();
void TogglePhoneMenu();  // opened online and in the game only
void RenderPhoneMenu();

}  // namespace coop::ui
