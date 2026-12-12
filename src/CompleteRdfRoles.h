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
        KIND_SELF   = 0,   // the viewing human
        KIND_ALT    = 1,   // a playerbot alt (never respecced)
        KIND_POOL   = 2,   // an addclass pool bot (respecced to fit its role)
        KIND_PLAYER = 3,   // another real human player in the co-op party
    };

    constexpr uint8 MAX_TANKS = 1;
    constexpr uint8 MAX_HEALERS = 1;
    constexpr uint8 MAX_DPS = 3;
    constexpr uint8 PARTY_SIZE = MAX_TANKS + MAX_HEALERS + MAX_DPS;

    char const* RoleName(uint8 role);
    char const* ClassToken(uint8 classId);
    uint8 ClassRoles(uint8 classId);
    uint8 RolesForSpecTab(uint8 classId, uint8 tab);
    uint8 SpecRoles(Player* member);
    uint8 AutoRole(Player* member);
    bool SpecFits(Player* member, uint8 role);
    bool IsHumanPlayer(Player* member);
    MemberKind KindOf(Player* viewer, Player* member);
    uint8 AllowedRoles(Player* viewer, Player* member);

    struct RoleCandidate
    {
        ObjectGuid guid;
        std::string name;
        uint8 allowed = ROLE_ALL;
        uint8 chosen = ROLE_AUTO;
        uint8 preferred = ROLE_DPS;
        uint8 assigned = ROLE_AUTO;
    };

    struct FillNeed
    {
        uint8 tanks = 0;
        uint8 healers = 0;
        uint8 dps = 0;
        [[nodiscard]] uint8 Total() const { return tanks + healers + dps; }
    };

    bool SolveComposition(std::vector<RoleCandidate>& candidates, FillNeed& need, std::string& error);
    std::vector<uint8> FillClassOrder(uint8 role, std::set<uint8> const& partyClasses, uint8 level);

    enum class SpecFix : uint8
    {
        Respec,
        Require,
        Trust,
    };

    bool ApplyBotRole(Player* owner, Player* bot, uint8 role, SpecFix fix, std::string& error);
}

#endif
