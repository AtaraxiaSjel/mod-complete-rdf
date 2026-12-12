#include "CompleteRdfConfig.h"
#include "Config.h"
#include "StringConvert.h"
#include "Tokenize.h"
#include <algorithm>
#include <string>

namespace CompleteRdf
{
    Config& Cfg()
    {
        static Config config;
        return config;
    }

    TierConfig const& Config::GetTier(uint8 tier) const
    {
        return tiers[std::min<uint8>(tier, MAX_DIFFICULTY_TIER)];
    }

    void Config::Load()
    {
        enable = sConfigMgr->GetOption<bool>("CompleteRDF.Enable", true);
        fillTimeoutSec = sConfigMgr->GetOption<uint32>("CompleteRDF.FillTimeoutSec", 60);
        readyTimeoutSec = sConfigMgr->GetOption<uint32>("CompleteRDF.ReadyTimeoutSec", 0);
        releaseFillBots = sConfigMgr->GetOption<bool>("CompleteRDF.ReleaseFillBots", true);
        resetInstanceBeforeRun = sConfigMgr->GetOption<bool>("CompleteRDF.ResetInstanceBeforeRun", true);
        rewardSpecificRuns = sConfigMgr->GetOption<bool>("CompleteRDF.RewardSpecificRuns", true);
        nativeRewardPopup = sConfigMgr->GetOption<bool>("CompleteRDF.NativeRewardPopup", true);
        dcSetWing = sConfigMgr->GetOption<bool>("CompleteRDF.DungeonClear.SetWing", true);
        respectProgression = sConfigMgr->GetOption<bool>("CompleteRDF.RespectProgression", true);

        ignoreLockReasons.clear();
        std::string ignore = sConfigMgr->GetOption<std::string>("CompleteRDF.IgnoreLockReasons", "");
        ignore.erase(std::remove(ignore.begin(), ignore.end(), ' '), ignore.end());
        for (std::string_view token : Acore::Tokenize(ignore, ',', false))
            if (Optional<uint32> code = Acore::StringTo<uint32>(token))
                ignoreLockReasons.insert(*code);

        coopAllowMemberAlts = sConfigMgr->GetOption<bool>("CompleteRDF.Coop.AllowMemberAlts", true);
        coopLeaderOnlyDungeonClear = sConfigMgr->GetOption<bool>("CompleteRDF.Coop.LeaderOnlyDungeonClear", true);

        scalingEnable = sConfigMgr->GetOption<bool>("CompleteRDF.Scaling.Enable", true);
        scalingPerExtraHumanHp = std::max(0.0f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.PerExtraHumanHP", 0.15f));
        scalingPerExtraHumanDmg = std::max(0.0f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.PerExtraHumanDMG", 0.10f));
        scalingBossHpBonus = std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.BossHPBonus", 1.10f));
        scalingBossDmgBonus = std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.BossDMGBonus", 1.05f));

        tiers[0] = { "Standard", 1.00f, 1.00f };
        tiers[1] = {
            sConfigMgr->GetOption<std::string>("CompleteRDF.Scaling.Tier1.Name", "Veteran"),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier1.HP", 1.35f)),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier1.DMG", 1.20f))
        };
        tiers[2] = {
            sConfigMgr->GetOption<std::string>("CompleteRDF.Scaling.Tier2.Name", "Heroic+"),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier2.HP", 1.75f)),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier2.DMG", 1.45f))
        };
        tiers[3] = {
            sConfigMgr->GetOption<std::string>("CompleteRDF.Scaling.Tier3.Name", "Mythic"),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier3.HP", 2.35f)),
            std::max(0.1f, sConfigMgr->GetOption<float>("CompleteRDF.Scaling.Tier3.DMG", 1.75f))
        };

        for (TierConfig& tier : tiers)
        {
            std::replace(tier.name.begin(), tier.name.end(), ',', ' ');
            std::replace(tier.name.begin(), tier.name.end(), ';', ' ');
            if (tier.name.empty())
                tier.name = "Custom";
        }
    }
}
