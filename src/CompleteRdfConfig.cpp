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
    }
}
