#ifndef MOD_COMPLETE_RDF_CONFIG_H
#define MOD_COMPLETE_RDF_CONFIG_H

#include "Define.h"
#include <array>
#include <set>
#include <string>

namespace CompleteRdf
{
    constexpr uint8 MAX_DIFFICULTY_TIER = 3;

    struct TierConfig
    {
        std::string name;
        float hpMult = 1.0f;
        float dmgMult = 1.0f;
    };

    struct Config
    {
        bool enable = true;
        uint32 fillTimeoutSec = 60;
        uint32 readyTimeoutSec = 0;
        bool releaseFillBots = true;
        bool resetInstanceBeforeRun = true;
        bool rewardSpecificRuns = true;
        bool nativeRewardPopup = true;
        bool dcSetWing = true;
        bool respectProgression = true;
        std::set<uint32> ignoreLockReasons;

        // Co-op options
        bool coopAllowMemberAlts = true;
        bool coopLeaderOnlyDungeonClear = true;

        // Built-in group & tier difficulty scaling
        bool scalingEnable = true;
        float scalingPerExtraHumanHp = 0.15f;
        float scalingPerExtraHumanDmg = 0.10f;
        float scalingBossHpBonus = 1.10f;
        float scalingBossDmgBonus = 1.05f;
        std::array<TierConfig, MAX_DIFFICULTY_TIER + 1> tiers;

        void Load();
        [[nodiscard]] TierConfig const& GetTier(uint8 tier) const;
    };

    Config& Cfg();
}

#endif
