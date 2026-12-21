#pragma once
// The houses: each player's own, and the stash of weapons in each (entities/house). For the stash's window (pages).
#include <string>

namespace coop::property {

// the house we stand in when its stash may open now (-1, and why not, for the chat: empty when we are in no house)
int StashHouse(std::string& why);
// moves the weapon of that slot (0..12) into the house's stash or out of it; swaps with what is on the other side
bool PutIn(int slot);
bool TakeOut(int slot);
void PutAllIn();
void TakeAllOut();

}  // namespace coop::property
