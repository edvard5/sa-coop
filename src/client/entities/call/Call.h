#pragma once
// The phone call between two players as the voice chat needs it (features/voice plays it, features/phone answers these).
#include <cstdint>
#include <vector>

namespace coop::call {

enum class Tone : uint8_t { None, Ring, Ringback };  // our phone rings; the other one's does, as its caller hears it

// the player ours talks to on the phone (0xFF: none): heard at full volume wherever it is
uint8_t Partner();
// the calls whose voices may reach us: our own, and the others' with a speaker on
struct Link {
    uint8_t a, b;
    bool speakerA, speakerB;  // that end's phone is on its speaker: who stands by it hears the call and is heard in it
};
std::vector<Link> Links();
// what our phone sounds like now
Tone Sounding();

}  // namespace coop::call
