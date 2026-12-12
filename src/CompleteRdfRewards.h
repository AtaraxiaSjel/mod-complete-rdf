#ifndef MOD_COMPLETE_RDF_REWARDS_H
#define MOD_COMPLETE_RDF_REWARDS_H

#include "Define.h"

class Player;

namespace CompleteRdf
{
    struct DungeonInfo;

    struct RewardResult
    {
        bool granted = false;
        bool firstOfDay = false;
        uint32 questId = 0;
        uint32 money = 0;
        uint32 xp = 0;
    };

    uint32 RandomDungeonForLevel(uint8 level, bool heroic);
    RewardResult GrantReward(Player* player, DungeonInfo const& dungeon);
}

#endif
