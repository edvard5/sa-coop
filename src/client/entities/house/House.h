#pragma once
// The houses for sale (main.scm's 32 properties, 3..31 the ordinary ones) as each player owns them. A house is its buyer's
// own (21.12.2026, the players' wish): the others see it for sale and may buy one of their own, go in with its owner as
// guests, but neither save there nor open its stash. The host's game keeps who owns what (features/property) and tells
// the others; each owner has a stash of weapons in each house of its own.
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "common/lib/buffer/Buffer.h"

namespace coop::house {

constexpr int kHouses = 32;
constexpr int kStoryHouses = 3;  // 0 Wang Cars, 1 Zero's RC shop, 2 Verdant Meadows: the story's, everybody's
constexpr int kSlots = 13;       // a weapon for each of CJ's slots

struct Slot {
    uint8_t type = 0;
    int32_t ammo = 0;
};
using Stash = std::array<Slot, kSlots>;

// who owns each house, by nickname in lower case, as the host last said (G_HOUSES)
using Owners = std::map<int, std::set<std::string>>;
const Owners& AllOwners();
void SetOwners(Owners owners);
bool Known();        // the host's word has come in this session (a host of an older version, a phone host: never)
void Forget();       // the session is over
bool Mine(int k);    // ours
bool Anyone(int k);  // somebody's: its door stays open for the guests
std::string Me();    // our nickname as the owners hold it

// The house whose interior our player is in (by the door it came in through), -1 outside or in another interior
int Here();
// its door outside, from the world's own list of the houses (main.scm's $6096, $6224, $6352)
bool HouseDoor(int k, float& x, float& y, float& z);
std::string HouseName(int k);  // the area it is in, for the chat

// our stashes, by house
std::map<int, Stash>& Stashes();
// in the partner's profile (features/progress) and the host's file (features/property)
void WriteStashes(Writer& w);
bool ReadStashes(Reader& r);

}  // namespace coop::house
