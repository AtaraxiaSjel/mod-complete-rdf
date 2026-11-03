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

    // The random-dungeon reward bracket for the player's level rather than the dungeon's: a level 50 clearing
    // Wailing Caverns is rewarded as a level 50 random classic dungeon.
    uint32 RandomDungeonForLevel(uint8 level, bool heroic);

    // Grants the first-of-the-day reward quest when it is still available today, otherwise the repeat reward,
    // exactly as LFGMgr::FinishDungeon does for a real Dungeon Finder group.
    RewardResult GrantReward(Player* player, DungeonInfo const& dungeon);
}

#endif
