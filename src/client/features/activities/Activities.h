#pragma once
// Activities for the players together (21.12.2026, the players' wish), each a module of its own here:
//  * fishing (Fishing.cpp): at the water's edge the fishing key casts, a bite comes, the key at the right moment lands the
//    fish; it sells at once, a big one is told to everybody;
//  * the convoy (Convoy.cpp): the host's game puts an armoured truck out now and then in a town's street, everybody hears
//    its district and its drop far away; whoever drives it is hunted by gang cars made in that driver's game; delivered,
//    its pay is split by the players at the drop.
// (A treasure hunt was here till 21.12.2026: the players had it taken out. Its kind number 1 stays unused.)
// They go between the games as G_ACTIVITY: u8 kind, u8 op, then the op's own.
#include <cstdint>
#include <string>
#include <vector>

#include "common/lib/buffer/Buffer.h"

namespace coop::activities {

enum Kind : uint8_t { KIND_FISH = 2, KIND_CONVOY = 3 };

// the fishing key (Core): true when it was taken
bool FishKey();

// ---------------------------------------------------------------- shared by the activities (Activities.cpp)
Writer Message(Kind kind, uint8_t op);
// each activity's handler of G_ACTIVITY (one message for all three)
using Handler = void (*)(uint8_t from, uint8_t op, Reader& r);
void OnMessage(Kind kind, Handler handler);
// the ground at (x, y) below z+3, or z when there is none loaded
float GroundAt(float x, float y, float z);
// the district's name as the map shows it (the smallest navigation zone around the point)
std::string DistrictAt(float x, float y);
void AddMoney(int amount);  // ADD_SCORE

// a spot of a list kept in coop_activities.ini next to the saves (the host adds its own: /convoy add, /convoy street)
struct Spot {
    float x, y, z;
};
std::vector<Spot> Spots(const char* list, const std::vector<Spot>& builtIn);
void AddSpot(const char* list, const Spot& s);
bool ActivityFree(std::string& why);  // no mission, outdoors, playing

}  // namespace coop::activities
