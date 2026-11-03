#include "CompleteRdfAlts.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "CompleteRdfRoles.h"
#include "World.h"
#include "WorldSession.h"
#include <array>
#include <unordered_map>

namespace CompleteRdf
{
    namespace
    {
        constexpr uint8 MIN_TALENT_LEVEL = 10;

        // AiFactory::GetPlayerSpecTab's answer for a character with no talent points spent.
        uint8 DefaultSpecTab(uint8 classId)
        {
            switch (classId)
            {
                case CLASS_MAGE:    return 2;   // frost
                case CLASS_PALADIN: return 2;   // retribution
                case CLASS_PRIEST:  return 1;   // holy
                case CLASS_WARLOCK: return 1;   // demonology
                default:            return 0;
            }
        }

        // Talent tab page (0-2) of a learned talent spell, or -1 if it isn't a talent.
        int TalentTabPage(uint32 spellId)
        {
            TalentSpellPos const* pos = GetTalentSpellPos(spellId);
            if (!pos)
                return -1;
            TalentEntry const* talent = sTalentStore.LookupEntry(pos->talent_id);
            if (!talent)
                return -1;
            TalentTabEntry const* tab = sTalentTabStore.LookupEntry(talent->TalentTab);
            return tab && tab->tabpage < 3 ? int(tab->tabpage) : -1;
        }
    }

    std::vector<AltInfo> ListAlts(Player* player)
    {
        std::vector<AltInfo> alts;

        QueryResult result = CharacterDatabase.Query(
            "SELECT guid, name, race, class, level, activeTalentGroup FROM characters "
            "WHERE account = {} AND guid <> {} AND online = 0",
            player->GetSession()->GetAccountId(), player->GetGUID().GetCounter());
        if (!result)
            return alts;

        bool const crossFaction = sWorld->getBoolConfig(CONFIG_ALLOW_TWO_SIDE_INTERACTION_GROUP);
        std::unordered_map<uint32, uint8> activeGroup;   // guid counter -> active talent group
        std::unordered_map<uint32, std::size_t> index;

        do
        {
            Field* fields = result->Fetch();
            ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(fields[0].Get<uint32>());
            uint8 const race = fields[2].Get<uint8>();

            // The online flag lags a login by a moment; the live check doesn't.
            if (ObjectAccessor::FindConnectedPlayer(guid))
                continue;
            if (!crossFaction && Player::TeamIdForRace(race) != player->GetTeamId(true))
                continue;

            AltInfo alt;
            alt.guid = guid;
            alt.name = fields[1].Get<std::string>();
            alt.classId = fields[3].Get<uint8>();
            alt.level = fields[4].Get<uint8>();
            activeGroup[guid.GetCounter()] = fields[5].Get<uint8>();
            index[guid.GetCounter()] = alts.size();
            alts.push_back(std::move(alt));
        } while (result->NextRow());

        if (alts.empty())
            return alts;

        std::string guidList;
        for (AltInfo const& alt : alts)
        {
            if (!guidList.empty())
                guidList.push_back(',');
            guidList += std::to_string(alt.guid.GetCounter());
        }

        // Points per tab in each alt's active spec: one point per rank of every learned talent.
        std::unordered_map<uint32, std::array<uint32, 3>> points;
        if (QueryResult talents = CharacterDatabase.Query(
                "SELECT guid, spell, specMask FROM character_talent WHERE guid IN ({})", guidList))
        {
            do
            {
                Field* fields = talents->Fetch();
                uint32 const counter = fields[0].Get<uint32>();
                uint32 const spellId = fields[1].Get<uint32>();
                uint8 const specMask = fields[2].Get<uint8>();
                if (!(specMask & (1 << activeGroup[counter])))
                    continue;

                int const tab = TalentTabPage(spellId);
                TalentSpellPos const* pos = GetTalentSpellPos(spellId);
                if (tab < 0 || !pos)
                    continue;

                points.try_emplace(counter, std::array<uint32, 3>{ 0, 0, 0 });
                points[counter][tab] += pos->rank + 1;
            } while (talents->NextRow());
        }

        for (AltInfo& alt : alts)
        {
            std::array<uint32, 3> const spent = points.count(alt.guid.GetCounter()) ?
                points[alt.guid.GetCounter()] : std::array<uint32, 3>{ 0, 0, 0 };

            // Same tie-break as AiFactory::GetPlayerSpecTab: the first tab with the most points.
            if (alt.level >= MIN_TALENT_LEVEL && spent[0] + spent[1] + spent[2] > 0)
            {
                alt.specTab = 0;
                for (uint8 tab = 1; tab < 3; ++tab)
                    if (spent[tab] > spent[alt.specTab])
                        alt.specTab = tab;
            }
            else
                alt.specTab = DefaultSpecTab(alt.classId);

            alt.roles = RolesForSpecTab(alt.classId, alt.specTab);
        }

        return alts;
    }
}
