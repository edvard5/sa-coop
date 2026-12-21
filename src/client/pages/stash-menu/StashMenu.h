#pragma once

namespace coop::ui {

// The weapons' stash of a house of one's own (H, features/property): for each of CJ's slots what he carries and what the
// stash keeps, a click moves it over. It takes the mouse and the keys while open, as F3 does.
void SetStashMenuVisible(bool visible);
bool IsStashMenuVisible();
// opens it in a house of ours; false (the key goes on to the game) outside any house, with a word in the chat in another's
bool ToggleStashMenu();
void RenderStashMenu();

}  // namespace coop::ui
