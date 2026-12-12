#ifndef MOD_COMPLETE_RDF_PROGRESSION_H
#define MOD_COMPLETE_RDF_PROGRESSION_H

#include "Define.h"

class Player;

namespace CompleteRdf
{
    enum ProgressionTier : uint8
    {
        TIER_NONE         = 0,
        TIER_PRE_TBC      = 8,
        TIER_TBC_TIER_4   = 12,
        TIER_TBC_TIER_5   = 13,
        TIER_WOTLK_TIER_2 = 15,
        TIER_WOTLK_TIER_3 = 16,
    };

    uint8 RequiredProgression(uint32 mapId, uint8 expansion);
    bool HasProgression(Player* player, uint8 tier);
    bool IsProgressionModuleActive();
}

#endif
