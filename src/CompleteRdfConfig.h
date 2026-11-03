#ifndef MOD_COMPLETE_RDF_CONFIG_H
#define MOD_COMPLETE_RDF_CONFIG_H

#include "Define.h"
#include <set>

namespace CompleteRdf
{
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

        void Load();
    };

    Config& Cfg();
}

#endif
