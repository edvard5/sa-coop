#include "shared/game/Water.h"

#include "common/lib/util/Util.h"
#include "shared/game/Game.h"

namespace game {

bool Sinking::Sunk(CVehicle* v, uint64_t forMs) {
    CVector p = v->GetPosition();
    float level = 0.0f;
    bool under = Call<0x6EB690, bool>(p.x, p.y, p.z, &level, (uint8_t)0, (CVector*)nullptr) && level - p.z > 0.6f;
    if (!under) {
        sinceMs = 0;
        return false;
    }
    if (!sinceMs) sinceMs = coop::NowMs();
    return coop::NowMs() - sinceMs >= forMs;
}

}  // namespace game
