#include "entities/fleet/Fleet.h"

#include <algorithm>
#include <utility>

namespace coop::fleet {

namespace {
std::vector<Car> g_cars;
constexpr size_t kMaxCars = 100;
}  // namespace

std::vector<Car>& Cars() { return g_cars; }

void WriteCars(Writer& w) {
    size_t n = std::min(g_cars.size(), kMaxCars);
    w.U8((uint8_t)n);
    for (size_t i = 0; i < n; ++i) {
        const Car& c = g_cars[i];
        w.U16(c.model);
        w.Raw(c.colors, 4);
        for (int16_t u : c.upgrades) w.I16(u);
        w.I8(c.paintjob);
        w.U8(c.wrecked ? 1 : 0);
    }
}

bool ReadCars(Reader& r) {
    std::vector<Car> read;
    uint8_t n = r.U8();
    for (uint8_t i = 0; i < n && r.Ok(); ++i) {
        Car c;
        c.model = r.U16();
        for (uint8_t& b : c.colors) b = r.U8();
        for (int16_t& u : c.upgrades) u = r.I16();
        c.paintjob = r.I8();
        c.wrecked = r.U8() != 0;
        if (c.model >= 400 && c.model < 612) read.push_back(c);  // the game's vehicles' ids
    }
    if (!r.Ok()) return false;
    g_cars = std::move(read);
    return true;
}

}  // namespace coop::fleet
