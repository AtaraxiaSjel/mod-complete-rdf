#ifndef MOD_COMPLETE_RDF_ROLES_H
#define MOD_COMPLETE_RDF_ROLES_H

#include "Define.h"
#include "ObjectGuid.h"
#include <set>
#include <string>
#include <vector>

class Player;

namespace CompleteRdf
{
    enum RoleMask : uint8
    {
        ROLE_AUTO = 0x0,
        ROLE_TANK = 0x1,
        ROLE_HEAL = 0x2,
        ROLE_DPS  = 0x4,
        ROLE_ALL  = ROLE_TANK | ROLE_HEAL | ROLE_DPS,
    };

    enum MemberKind : uint8
    {
        KIND_SELF  = 0,   // the human who queues
        KIND_ALT   = 1,   // a bot that is not from the addclass pool (usually the player's own alt); never respecced
        KIND_POOL  = 2,   // an addclass pool bot; respecced to fit its role
        KIND_OTHER = 3,   // another real player (not supported by a solo run)
    };

    constexpr uint8 MAX_TANKS = 1;
    constexpr uint8 MAX_HEALERS = 1;
    constexpr uint8 MAX_DPS = 3;
    constexpr uint8 PARTY_SIZE = MAX_TANKS + MAX_HEALERS + MAX_DPS;

    char const* RoleName(uint8 role);
    char const* ClassToken(uint8 classId);   // the class argument of `.playerbots bot addclass`

    uint8 ClassRoles(uint8 classId);
    uint8 RolesForSpecTab(uint8 classId, uint8 tab);   // offline equivalent of SpecRoles, for a talent tab page
    uint8 SpecRoles(Player* member);         // what the current talents support
    uint8 AutoRole(Player* member);          // a single role picked from the current talents
    bool SpecFits(Player* member, uint8 role);

    MemberKind KindOf(Player* human, Player* member);
    uint8 AllowedRoles(Player* human, Player* member);

    struct RoleCandidate
    {
        ObjectGuid guid;
        std::string name;
        uint8 allowed = ROLE_ALL;
        uint8 chosen = ROLE_AUTO;      // explicit choice from the addon, ROLE_AUTO when unset
        uint8 preferred = ROLE_DPS;    // AutoRole
        uint8 assigned = ROLE_AUTO;    // filled in by SolveComposition
    };

    struct FillNeed
    {
        uint8 tanks = 0;
        uint8 healers = 0;
        uint8 dps = 0;

        [[nodiscard]] uint8 Total() const { return tanks + healers + dps; }
    };

    // Assigns one role per candidate within 1 tank / 1 healer / 3 dps. Explicit choices are honoured first; members on
    // Auto take their preferred role when it is free and otherwise any allowed role that is. `need` receives the roles
    // left for bots to fill. Returns false with `error` set when no valid assignment exists.
    bool SolveComposition(std::vector<RoleCandidate>& candidates, FillNeed& need, std::string& error);

    // Classes to try, best first, when filling `role`: classes not already in the party first, shuffled.
    std::vector<uint8> FillClassOrder(uint8 role, std::set<uint8> const& partyClasses, uint8 level);

    enum class SpecFix : uint8
    {
        Respec,   // pool bot: respec and re-gear when the talents don't fit
        Require,  // alt already in the party: refuse a role its talents don't support
        Trust,    // alt chosen from its saved talents: keep the role even if live checks (frost presence) disagree
    };

    // Makes `bot` play `role` and switches feral druids between bear and cat. Returns false with `error` set when the
    // role can't be applied.
    bool ApplyBotRole(Player* human, Player* bot, uint8 role, SpecFix fix, std::string& error);
}

#endif
