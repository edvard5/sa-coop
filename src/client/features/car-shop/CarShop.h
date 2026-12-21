#pragma once
// The car shop (F6, 21.12.2026, the players' wish): any road car, bike or truck of the game at the game's own price
// (handling.cfg's value), delivered next to the player for $100. A car comes back as it was tuned in the game's garages,
// one delivered at a time; destroyed, it is repaired for 15% of its price before it can come again. For the window.
#include <cstdint>
#include <string>
#include <vector>

namespace coop::carshop {

constexpr int kDelivery = 100;
constexpr int kRepairPercent = 15;

struct Offer {
    uint16_t model;
    std::string name;
    int price;
};
const std::vector<Offer>& Catalogue();  // by price, cheapest first (empty before the game's world)
int PriceOf(uint16_t model);
std::string NameOf(uint16_t model);
int RepairCost(uint16_t model);

// the shop opens now (false, and why, for the chat)
bool Usable(std::string& why);
// what each does costs the player; false (and why) when it cannot be done
bool Buy(uint16_t model, std::string& why);   // the price and the delivery: the car comes at once
bool Deliver(size_t car, std::string& why);   // an owned car, $100
bool Repair(size_t car, std::string& why);    // a destroyed one, 15% of its price
int DeliveredCar();                           // the owned car out in the world, -1 for none
bool Delivering();                            // a delivery waits for its models

}  // namespace coop::carshop
