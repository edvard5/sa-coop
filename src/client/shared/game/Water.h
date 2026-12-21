#pragma once
#include <cstdint>

namespace game {

struct CVehicle;

// A vehicle under water: its middle 0.6 m below the surface (CWaterLevel::GetWaterLevel). The game never wrecks a car that
// sinks (no fire, its health kept): a convoy's truck drove into the sea and its job went on (21.12.2026).
struct Sinking {
    uint64_t sinceMs = 0;
    bool Sunk(CVehicle* v, uint64_t forMs = 3000);  // under water that long, by the calls made meanwhile
};

}  // namespace game
