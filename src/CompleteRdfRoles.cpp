#include "CompleteRdfRoles.h"
#include "AiFactory.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotFactory.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "Containers.h"
#include "World.h"
#include <algorithm>

namespace CompleteRdf
{
    namespace
    {
        // Premade spec names (Playerbots.PremadeSpecName.<class>.<n>) that fit each role, matched as substrings of the
        // configured name alongside "pve".
        std::vector<char const*> SpecKeywords(uint8 classId, uint8 role)
        {
            switch (classId)
            {
                case CLASS_WARRIOR:
                    return role == ROLE_TANK ? std::vector<char const*>{ "prot" } : std::vector<char const*>{ "arms", "fury" };
                case CLASS_PALADIN:
                    if (role == ROLE_TANK)
                        return { "prot" };
                    return role == ROLE_HEAL ? std::vector<char const*>{ "holy" } : std::vector<char const*>{ "ret" };
                case CLASS_PRIEST:
                    return role == ROLE_HEAL ? std::vector<char const*>{ "holy", "disc" } : std::vector<char const*>{ "shadow" };
                case CLASS_DEATH_KNIGHT:
                    return role == ROLE_TANK ? std::vector<char const*>{ "blood" } : std::vector<char const*>{ "frost", "unholy" };
                case CLASS_SHAMAN:
                    return role == ROLE_HEAL ? std::vector<char const*>{ "resto" } : std::vector<char const*>{ "ele", "enh" };
                case CLASS_DRUID:
                    if (role == ROLE_TANK)
                        return { "bear" };
                    return role == ROLE_HEAL ? std::vector<char const*>{ "resto" } : std::vector<char const*>{ "cat", "balance" };
                default:
                    return { "" };   // pure dps classes: any pve spec
            }
        }

        int FindPremadeSpec(uint8 classId, uint8 role)
        {
            for (char const* keyword : SpecKeywords(classId, role))
            {
                for (int specNo = 0; specNo < MAX_SPECNO; ++specNo)
                {
                    std::string const& name = sPlayerbotAIConfig.PremadeSpecName[classId][specNo];
                    if (name.empty())
                        break;
                    if (name.find("pve") != std::string::npos && name.find(keyword) != std::string::npos)
                        return specNo;
                }
            }
            return -1;
        }

        uint8 RoleCount(uint8 mask)
        {
            return ((mask & ROLE_TANK) ? 1 : 0) + ((mask & ROLE_HEAL) ? 1 : 0) + ((mask & ROLE_DPS) ? 1 : 0);
        }

        bool IsFeral(Player* member)
        {
            return member->getClass() == CLASS_DRUID && AiFactory::GetPlayerSpecTab(member) == DRUID_TAB_FERAL;
        }

        // Respec and re-gear in the order the `talents spec` + `autogear` + `maintenance` chat commands use, at the
        // gear ceiling addclass applied when the bot was pulled from the pool.
        void Respec(Player* human, Player* bot, int specNo)
        {
            uint32 gearScore = PlayerbotAI::GetMixedGearScore(human, true, false, 12) *
                               sPlayerbotAIConfig.AutoInitEquipLevelLimitRatio;
            if (!gearScore)
                gearScore = 1;

            PlayerbotFactory::InitTalentsBySpecNo(bot, specNo, true);

            PlayerbotFactory factory(bot, bot->GetLevel(), ITEM_QUALITY_LEGENDARY, gearScore);
            factory.InitEquipment(false, true);
            factory.InitGlyphs(false);
            if (bot->GetLevel() >= sPlayerbotAIConfig.MinEnchantingBotLevel)
                factory.ApplyEnchantAndGemsNew();
            if (bot->getClass() == CLASS_HUNTER)
                factory.InitPet();
            // The re-gear can swap the ranged weapon; reload ammo for whatever is equipped now.
            factory.InitAmmo();
        }
    }

    char const* RoleName(uint8 role)
    {
        switch (role)
        {
            case ROLE_TANK: return "Tank";
            case ROLE_HEAL: return "Healer";
            case ROLE_DPS:  return "DPS";
            default:        return "Auto";
        }
    }

    char const* ClassToken(uint8 classId)
    {
        switch (classId)
        {
            case CLASS_WARRIOR:      return "warrior";
            case CLASS_PALADIN:      return "paladin";
            case CLASS_HUNTER:       return "hunter";
            case CLASS_ROGUE:        return "rogue";
            case CLASS_PRIEST:       return "priest";
            case CLASS_DEATH_KNIGHT: return "dk";
            case CLASS_SHAMAN:       return "shaman";
            case CLASS_MAGE:         return "mage";
            case CLASS_WARLOCK:      return "warlock";
            case CLASS_DRUID:        return "druid";
            default:                 return "";
        }
    }

    uint8 ClassRoles(uint8 classId)
    {
        switch (classId)
        {
            case CLASS_WARRIOR:
            case CLASS_DEATH_KNIGHT:
                return ROLE_TANK | ROLE_DPS;
            case CLASS_PALADIN:
            case CLASS_DRUID:
                return ROLE_ALL;
            case CLASS_PRIEST:
            case CLASS_SHAMAN:
                return ROLE_HEAL | ROLE_DPS;
            default:
                return ROLE_DPS;
        }
    }

    uint8 RolesForSpecTab(uint8 classId, uint8 tab)
    {
        // Mirrors PlayerbotAI::IsTank / IsHeal with bySpec, minus the live checks (bear form, frost presence).
        switch (classId)
        {
            case CLASS_WARRIOR:
                return tab == 2 ? ROLE_TANK : ROLE_DPS;
            case CLASS_PALADIN:
                return tab == 0 ? ROLE_HEAL : tab == 1 ? ROLE_TANK : ROLE_DPS;
            case CLASS_PRIEST:
                return tab == 2 ? ROLE_DPS : ROLE_HEAL;
            case CLASS_DEATH_KNIGHT:
                return tab == 0 ? ROLE_TANK : ROLE_DPS;
            case CLASS_SHAMAN:
                return tab == 2 ? ROLE_HEAL : ROLE_DPS;
            case CLASS_DRUID:
                return tab == 1 ? (ROLE_TANK | ROLE_DPS) : tab == 2 ? ROLE_HEAL : ROLE_DPS;
            default:
                return ROLE_DPS;
        }
    }

    uint8 SpecRoles(Player* member)
    {
        if (PlayerbotAI::IsHeal(member, true))
            return ROLE_HEAL;
        // A feral druid swaps between bear and cat without a respec.
        if (IsFeral(member))
            return ROLE_TANK | ROLE_DPS;
        if (PlayerbotAI::IsTank(member, true))
            return ROLE_TANK;
        return ROLE_DPS;
    }

    uint8 AutoRole(Player* member)
    {
        if (PlayerbotAI::IsHeal(member, true))
            return ROLE_HEAL;
        if (PlayerbotAI::IsTank(member, true))
            return ROLE_TANK;
        return ROLE_DPS;
    }

    bool SpecFits(Player* member, uint8 role)
    {
        return (SpecRoles(member) & role) != 0;
    }

    MemberKind KindOf(Player* human, Player* member)
    {
        if (member == human)
            return KIND_SELF;
        if (!GET_PLAYERBOT_AI(member))
            return KIND_OTHER;
        if (sRandomPlayerbotMgr.IsAddclassBot(member))
            return KIND_POOL;
        return KIND_ALT;
    }

    uint8 AllowedRoles(Player* human, Player* member)
    {
        switch (KindOf(human, member))
        {
            case KIND_SELF:
            case KIND_POOL:
                return ClassRoles(member->getClass());
            default:
                return SpecRoles(member);
        }
    }

    bool SolveComposition(std::vector<RoleCandidate>& candidates, FillNeed& need, std::string& error)
    {
        uint8 free[3] = { MAX_TANKS, MAX_HEALERS, MAX_DPS };
        auto const slot = [](uint8 role) -> int
        {
            switch (role)
            {
                case ROLE_TANK: return 0;
                case ROLE_HEAL: return 1;
                case ROLE_DPS:  return 2;
                default:        return -1;
            }
        };

        if (candidates.size() > PARTY_SIZE)
        {
            error = "Your party has more than 5 members.";
            return false;
        }

        for (RoleCandidate& candidate : candidates)
        {
            candidate.assigned = ROLE_AUTO;
            if (candidate.chosen == ROLE_AUTO)
                continue;

            if (!(candidate.allowed & candidate.chosen))
            {
                error = candidate.name + " can't play " + RoleName(candidate.chosen) + " with their current talents.";
                return false;
            }

            int const index = slot(candidate.chosen);
            if (index < 0 || !free[index])
            {
                error = std::string("Too many members are set to ") + RoleName(candidate.chosen) + ".";
                return false;
            }

            --free[index];
            candidate.assigned = candidate.chosen;
        }

        // Least flexible members pick first, so a pure dps class never loses the last dps slot to a hybrid.
        std::vector<RoleCandidate*> autos;
        for (RoleCandidate& candidate : candidates)
            if (candidate.assigned == ROLE_AUTO)
                autos.push_back(&candidate);

        std::stable_sort(autos.begin(), autos.end(), [](RoleCandidate const* a, RoleCandidate const* b)
        {
            return RoleCount(a->allowed) < RoleCount(b->allowed);
        });

        for (RoleCandidate* candidate : autos)
        {
            for (uint8 role : { candidate->preferred, uint8(ROLE_TANK), uint8(ROLE_HEAL), uint8(ROLE_DPS) })
            {
                int const index = slot(role);
                if (index < 0 || !(candidate->allowed & role) || !free[index])
                    continue;

                --free[index];
                candidate->assigned = role;
                break;
            }

            if (candidate->assigned == ROLE_AUTO)
            {
                error = "No role is left for " + candidate->name + " - set their role by hand.";
                return false;
            }
        }

        need.tanks = free[0];
        need.healers = free[1];
        need.dps = free[2];
        return true;
    }

    std::vector<uint8> FillClassOrder(uint8 role, std::set<uint8> const& partyClasses, uint8 level)
    {
        std::vector<uint8> fresh;
        std::vector<uint8> repeats;

        for (uint8 classId = CLASS_WARRIOR; classId <= CLASS_DRUID; ++classId)
        {
            if (!*ClassToken(classId) || !(ClassRoles(classId) & role))
                continue;
            if (classId == CLASS_DEATH_KNIGHT && level < sWorld->getIntConfig(CONFIG_START_HEROIC_PLAYER_LEVEL))
                continue;

            (partyClasses.count(classId) ? repeats : fresh).push_back(classId);
        }

        Acore::Containers::RandomShuffle(fresh);
        Acore::Containers::RandomShuffle(repeats);
        fresh.insert(fresh.end(), repeats.begin(), repeats.end());
        return fresh;
    }

    bool ApplyBotRole(Player* human, Player* bot, uint8 role, SpecFix fix, std::string& error)
    {
        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        if (!botAI)
        {
            error = bot->GetName() + " is not a bot.";
            return false;
        }

        if (!SpecFits(bot, role) && fix != SpecFix::Trust)
        {
            if (fix == SpecFix::Require)
            {
                error = bot->GetName() + "'s talents don't support " + RoleName(role) + ".";
                return false;
            }

            int const specNo = FindPremadeSpec(bot->getClass(), role);
            if (specNo < 0)
            {
                error = std::string("No premade ") + RoleName(role) + " spec for " + ClassToken(bot->getClass()) +
                        " (Playerbots.PremadeSpecName.*).";
                return false;
            }

            Respec(human, bot, specNo);
            botAI->ResetStrategies();
        }

        if (IsFeral(bot))
        {
            if (role == ROLE_TANK)
                botAI->ChangeStrategy("+bear,+tank assist,+pull,-dps assist", BOT_STATE_COMBAT);
            else if (role == ROLE_DPS)
                botAI->ChangeStrategy("+cat,+dps assist,-tank assist,-pull", BOT_STATE_COMBAT);
        }

        return true;
    }
}
