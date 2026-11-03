#ifndef MOD_COMPLETE_RDF_MGR_H
#define MOD_COMPLETE_RDF_MGR_H

#include "DBCEnums.h"
#include "Define.h"
#include "ObjectGuid.h"
#include "CompleteRdfAlts.h"
#include "CompleteRdfRoles.h"
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class Map;
class Player;

namespace CompleteRdf
{
    struct DungeonInfo;

    // Sent to the addon as a number in STATE.
    enum class Phase : uint8
    {
        Idle      = 0,
        Filling   = 1,   // waiting for addclass bots to log in and join
        Ready     = 2,   // "your dungeon is ready" prompt is open
        Entering  = 3,   // teleporting the party in
        InRun     = 4,
        Complete  = 5,   // final boss dead, reward granted
        Returning = 6,   // teleporting back to where the player queued
    };

    struct FillSlot
    {
        uint8 role = ROLE_DPS;
        std::vector<uint8> classOrder;
        std::size_t nextClass = 0;
        uint8 classId = 0;      // class requested (from the addclass pool, or the chosen alt's)
        ObjectGuid altGuid;     // the player's own character chosen for this slot; empty = addclass pool
        std::string altName;
        ObjectGuid guid;        // the bot that answered
        bool applied = false;   // role (and respec) applied
    };

    struct Run
    {
        Phase phase = Phase::Idle;
        uint32 dungeonId = 0;
        bool randomQueue = false;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 returnMap = 0;
        float returnX = 0.0f;
        float returnY = 0.0f;
        float returnZ = 0.0f;
        float returnO = 0.0f;
        Difficulty prevDifficulty = DUNGEON_DIFFICULTY_NORMAL;
        std::map<ObjectGuid, uint8> roles;
        std::vector<FillSlot> fills;
        std::set<ObjectGuid> knownMembers;
        std::vector<ObjectGuid> fillBots;
        uint32 phaseMs = 0;
        bool botsSent = false;
        bool botsResent = false;
        uint8 wingAttempts = 0;
        bool outside = false;   // the player stepped out of the instance; the party and instance are kept
    };

    struct PlayerState
    {
        std::map<ObjectGuid, uint8> roleChoice;   // ROLE_AUTO entries are erased
        std::map<ObjectGuid, uint8> altChoice;    // offline alt -> the auto-fill role it should take
        std::vector<uint32> selection;            // dungeon ids sent in QSEL chunks ahead of a QUEUE
        std::vector<AltInfo> alts;                // cached ListAlts
        uint32 altsLoadedAt = 0;
        bool altsLoaded = false;
        Run run;

        // addclass logins are asynchronous: bots requested for a queue that was cancelled before they arrived are
        // released when they show up.
        std::vector<uint8> strayClasses;
        std::set<ObjectGuid> strayAlts;
        std::set<ObjectGuid> strayBaseline;
        uint32 strayMs = 0;
    };

    class Mgr
    {
    public:
        static Mgr& Instance();

        // World thread.
        void HandleAddonMessage(Player* player, std::string const& body);
        void Update(uint32 diff);
        void OnLogin(Player* player);
        void OnLogout(Player* player);

        // Any thread: queued and handled on the next world update.
        void OnEncounterCredit(Map* map, uint32 dungeonCompleted);

        // Actions shared by the addon protocol and the .rdf command.
        void SendDungeonList(Player* player);
        void SendParty(Player* player);
        void SendState(Player* player);
        bool Queue(Player* player, bool randomQueue, bool heroic, uint8 expansionMask, std::vector<uint32> const& ids,
                   std::string& error);
        bool Accept(Player* player, std::string& error);
        void Leave(Player* player);
        bool SetRole(Player* player, ObjectGuid member, uint8 role, std::string& error);
        // Puts `newAlt` (empty = the addclass pool) into an auto-fill slot of `role`, replacing `oldAlt`.
        bool SetFill(Player* player, uint8 role, ObjectGuid oldAlt, ObjectGuid newAlt, std::string& error);
        void StartDungeonClear(Player* player);
        std::string Describe(Player* player);

    private:
        struct Completion
        {
            uint32 mapId;
            uint32 instanceId;
            uint32 dungeonId;
        };

        PlayerState& State(Player* player);

        std::vector<RoleCandidate> BuildCandidates(Player* player, PlayerState const& state);
        std::vector<AltInfo> const& Alts(Player* player, PlayerState& state, bool refresh);
        AltInfo const* FindAlt(PlayerState const& state, ObjectGuid guid) const;
        FillNeed CurrentNeed(Player* player, PlayerState const& state);
        bool ValidateOutside(Player* player, std::string& error);
        bool ValidateParty(Player* player, std::string& error);
        bool RequestFill(Player* player, FillSlot& slot);

        void TickFilling(Player* player, PlayerState& state);
        void TickEntering(Player* player, PlayerState& state);
        void TickInRun(Player* player, PlayerState& state);
        void TickReturning(Player* player, PlayerState& state);
        void ProcessCompletions();

        void SetPhase(Player* player, Run& run, Phase phase);
        bool MakeReady(Player* player, PlayerState& state, std::string& error);
        void Complete(Player* player, PlayerState& state, DungeonInfo const& dungeon);
        void Cancel(Player* player, PlayerState& state, std::string const& reason);
        void Finish(Player* player, PlayerState& state);
        void ReleaseFillBots(Player* player, Run const& run);
        void ReleaseStrays(Player* player, PlayerState& state, uint32 elapsed);
        void ResetBinds(Player* player, DungeonInfo const& dungeon);
        void TeleportPartyIn(Player* player, Run& run, DungeonInfo const& dungeon);

        void SaveRun(Player* player, Run const& run);
        void DeleteRun(Player* player);

        std::unordered_map<ObjectGuid, PlayerState> _states;
        uint32 _updateTimer = 0;

        std::mutex _completionLock;
        std::vector<Completion> _completions;
    };
}

#endif
