#ifndef MOD_COMPLETE_RDF_PROGRESSION_H
#define MOD_COMPLETE_RDF_PROGRESSION_H

#include "Define.h"

class Player;

namespace CompleteRdf
{
    // mod-individual-progression tiers (ProgressionState in IndividualProgression.h). Mirrored here so the
    // module builds without it.
    enum ProgressionTier : uint8
    {
        TIER_NONE         = 0,
        TIER_PRE_TBC      = 8,
        TIER_TBC_TIER_4   = 12,
        TIER_TBC_TIER_5   = 13,
        TIER_WOTLK_TIER_2 = 15,
        TIER_WOTLK_TIER_3 = 16,
    };

    // The tier individual-progression's teleport gate demands before it lets a player into `mapId`.
    uint8 RequiredProgression(uint32 mapId, uint8 expansion);

    // True when individual-progression is absent, disabled or not tracking this player, or the player has passed `tier`.
    bool HasProgression(Player* player, uint8 tier);

    bool IsProgressionModuleActive();
}

#endif
