#pragma once
// The cars a player bought in the car shop (features/car-shop, 21.12.2026, the players' wish): each with its paint, parts
// and paint job as it last was (tuned in the game's own garages), and whether it was destroyed (it then waits for a repair
// before it can be delivered again). The partner's go with its profile (features/progress), the host's in coop_cars.ini.
#include <cstdint>
#include <vector>

#include "common/lib/buffer/Buffer.h"

namespace coop::fleet {

struct Car {
    uint16_t model = 0;
    uint8_t colors[4] = {};
    int16_t upgrades[15];
    int8_t paintjob = -1;
    bool wrecked = false;
    Car() {
        for (int16_t& u : upgrades) u = -1;
    }
};

std::vector<Car>& Cars();
void WriteCars(Writer& w);
bool ReadCars(Reader& r);  // false (and the list as it was) when it does not read whole

}  // namespace coop::fleet
