#pragma once
// Phone calls between the players (Phone.cpp): the one called hears a ring and answers or declines, and the two hear
// each other at any distance.
#include <cstdint>

namespace coop::phone {

bool Idle();                // no call of ours: the phone key opens the window
void Dial(uint8_t who);     // calls that player; why not goes to the chat
void HangUp();              // ends our call, or takes back the one that rings there
bool Key(int vk);           // the answer and decline keys while our phone rings, and the answer key for the speaker in a call. True: the key is not the game's

}  // namespace coop::phone
