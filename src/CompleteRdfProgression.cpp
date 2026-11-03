#include "CompleteRdfProgression.h"
#include "Player.h"

#if __has_include("IndividualProgression.h")
#include "IndividualProgression.h"
#define COMPLETE_RDF_HAS_INDIVIDUAL_PROGRESSION 1
#endif

namespace CompleteRdf
{
    namespace
    {
        constexpr uint32 MAP_MAGISTERS_TERRACE    = 585;
        constexpr uint32 MAP_TRIAL_OF_THE_CHAMPION = 650;
        constexpr uint32 MAP_FORGE_OF_SOULS       = 632;
        constexpr uint32 MAP_PIT_OF_SARON         = 658;
        constexpr uint32 MAP_HALLS_OF_REFLECTION  = 668;
    }

    uint8 RequiredProgression(uint32 mapId, uint8 expansion)
    {
        // Same thresholds as IndividualProgressionPlayer::OnPlayerBeforeTeleport. That gate keys Outland and Northrend
        // on the instance's parent continent, which misses the Caverns of Time and the Frozen Halls, so the expansion
        // is the base requirement here.
        uint8 tier = TIER_NONE;
        if (expansion == 1)
            tier = TIER_PRE_TBC;
        else if (expansion >= 2)
            tier = TIER_TBC_TIER_5;

        switch (mapId)
        {
            case MAP_MAGISTERS_TERRACE:
                return TIER_TBC_TIER_4;
            case MAP_TRIAL_OF_THE_CHAMPION:
                return TIER_WOTLK_TIER_2;
            case MAP_FORGE_OF_SOULS:
            case MAP_PIT_OF_SARON:
            case MAP_HALLS_OF_REFLECTION:
                return TIER_WOTLK_TIER_3;
            default:
                return tier;
        }
    }

    bool IsProgressionModuleActive()
    {
#ifdef COMPLETE_RDF_HAS_INDIVIDUAL_PROGRESSION
        return sIndividualProgression->enabled;
#else
        return false;
#endif
    }

    bool HasProgression(Player* player, uint8 tier)
    {
        if (tier == TIER_NONE || !player)
            return true;

#ifdef COMPLETE_RDF_HAS_INDIVIDUAL_PROGRESSION
        if (!sIndividualProgression->enabled || player->IsGameMaster() || !sIndividualProgression->isNormalAccount(player))
            return true;

        return sIndividualProgression->hasPassedProgression(player, ProgressionState(tier));
#else
        return true;
#endif
    }
}
