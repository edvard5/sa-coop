#pragma once

#define COOP_NAME "SA:COOP"
#define COOP_VERSION_STR "0.3.6.12"  // the 8-player fork: upstream 0.3.6 + its own build number; tools/build.py gives the version resource its numbers from this

#ifndef RC_INVOKED  // the resource compiler reads only the macros above (VersionInfo.rc)
#include <cstdint>

namespace coop {
// Bumped on any incompatible change of the network protocol.
constexpr uint32_t kProtocolVersion = 72;  // 72: houses of each player's own (G_HOUSES), the profile's stashes and cars, the activities (G_ACTIVITY); 71: the voice in Opus; 70: who plays the host's mission (G_MISSION_JOIN); 69: phone calls (G_PHONE); 68: the key exchange and the sealing of the game (api/net/Kex.h)
constexpr uint16_t kDefaultPort = 7788;
// Size of gta_sa.exe 1.0 US (HOODLUM) — the only supported executable.
constexpr uint32_t kSupportedExeSize = 14383616;
}  // namespace coop
#endif
