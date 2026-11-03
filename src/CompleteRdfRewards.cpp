#include "CompleteRdfRewards.h"
#include "LFGMgr.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "CompleteRdfCatalog.h"
#include "CompleteRdfConfig.h"
#include "World.h"
#include "WorldSession.h"
#include <algorithm>

namespace CompleteRdf
{
    namespace
    {
        // LFGDungeons.dbc random entries, the keys of lfg_dungeon_rewards.
        constexpr uint32 RANDOM_CLASSIC      = 258;
        constexpr uint32 RANDOM_TBC          = 259;
        constexpr uint32 RANDOM_TBC_HEROIC   = 260;
        constexpr uint32 RANDOM_WOTLK        = 261;
        constexpr uint32 RANDOM_WOTLK_HEROIC = 262;
    }

    uint32 RandomDungeonForLevel(uint8 level, bool heroic)
    {
        if (heroic)
            return level >= 80 ? RANDOM_WOTLK_HEROIC : RANDOM_TBC_HEROIC;
        if (level <= 60)
            return RANDOM_CLASSIC;
        if (level <= 70)
            return RANDOM_TBC;
        return RANDOM_WOTLK;
    }

    RewardResult GrantReward(Player* player, DungeonInfo const& dungeon)
    {
        RewardResult result;

        // CAIS full restriction: no reward, and the daily stays available, as in LFGMgr::FinishDungeon.
        if (player->HasPlayerFlag(PLAYER_FLAGS_NO_PLAY_TIME))
            return result;

        uint32 const randomId = RandomDungeonForLevel(player->GetLevel(), dungeon.heroic);
        lfg::LfgReward const* reward = sLFGMgr->GetRandomDungeonReward(randomId, player->GetLevel());
        if (!reward)
            return result;

        Quest const* quest = sObjectMgr->GetQuestTemplate(reward->firstQuest);
        if (!quest)
            return result;

        // The reward quests carry the Dungeon Finder daily flag, so "can reward" means "not done today".
        result.firstOfDay = player->CanRewardQuest(quest, false);
        if (!result.firstOfDay)
        {
            quest = sObjectMgr->GetQuestTemplate(reward->otherQuest);
            if (!quest)
                return result;
        }

        result.questId = quest->GetQuestId();
        result.money = uint32(std::max<int32>(0, quest->GetRewOrReqMoney(player->GetLevel())));
        result.xp = player->GetLevel() < sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL) ? quest->XPValue(player->GetLevel()) : 0;

        player->RewardQuest(quest, 0, nullptr, false, true);
        result.granted = true;

        if (Cfg().nativeRewardPopup)
        {
            lfg::LfgPlayerRewardData data(sLFGMgr->GetLFGDungeonEntry(randomId), dungeon.entry, !result.firstOfDay, quest);
            player->GetSession()->SendLfgPlayerReward(data);
        }

        return result;
    }
}
