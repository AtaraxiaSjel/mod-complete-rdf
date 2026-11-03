#ifndef MOD_COMPLETE_RDF_ALTS_H
#define MOD_COMPLETE_RDF_ALTS_H

#include "Define.h"
#include "ObjectGuid.h"
#include <string>
#include <vector>

class Player;

namespace CompleteRdf
{
    // An offline character on the player's account that can be logged in as a bot to fill a role.
    struct AltInfo
    {
        ObjectGuid guid;
        std::string name;
        uint8 classId = 0;
        uint8 level = 0;
        uint8 specTab = 0;      // talent tab with the most points in the active spec, as AiFactory::GetPlayerSpecTab
        uint8 roles = 0;        // RoleMask the active spec supports
    };

    // The player's other characters that are offline and could join their party, read from the character database.
    std::vector<AltInfo> ListAlts(Player* player);
}

#endif
