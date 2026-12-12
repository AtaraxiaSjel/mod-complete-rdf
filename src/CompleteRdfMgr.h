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

class Group;
class Map;
class Player;

namespace CompleteRdf
{
    struct DungeonInfo;

    enum class Phase : uint8
    {
        Idle      = 0,
        Filling   = 1,
        Ready     = 2,
        Entering  = 3,
        InRun     = 4,
        Complete  = 5,
        Returning = 6,
    };

    struct AltPick
    {
        ObjectGuid ownerGuid;
        std::string ownerName;
        ObjectGuid altGuid;
        std::string altName;
        uint8 classId = 0;
        uint8 level = 0;
        uint8 specTab = 0;
        uint8 role = ROLE_DPS;
    };

    struct FillSlot
    {
        uint8 role = ROLE_DPS;
        std::vector<uint8> classOrder;
        std::size_t nextClass = 0;
        uint8 classId = 0;
        ObjectGuid ownerGuid;   // alt's owner human, or run leader for addclass pool bots
        ObjectGuid altGuid;
        std::string altName;
        ObjectGuid guid;
        bool applied = false;
    };

    struct BotOwnership
    {
        ObjectGuid botGuid;
        ObjectGuid ownerGuid;
        bool isAlt = false;
    };

    struct Participant
    {
        ObjectGuid guid;
        bool isLeader = false;
        bool accepted = false;
        uint32 returnMap = 0;
        float returnX = 0.0f;
        float returnY = 0.0f;
        float returnZ = 0.0f;
        float returnO = 0.0f;
        bool outside = false;
        bool returning = false;
    };

    struct PartySetup
    {
        uint8 difficultyTier = 0;
        std::map<ObjectGuid, uint8> roleChoice;
        std::vector<AltPick> altPicks;
    };

    struct GroupRun
    {
        uint64 runId = 0;
        Phase phase = Phase::Idle;
        ObjectGuid leaderGuid;
        uint32 groupLowGuid = 0;
        uint32 dungeonId = 0;
        bool randomQueue = false;
        uint8 difficultyTier = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        Difficulty prevDifficulty = DUNGEON_DIFFICULTY_NORMAL;
        std::map<ObjectGuid, uint8> roles;
        std::vector<FillSlot> fills;
        std::set<ObjectGuid> knownMembers;
        std::vector<BotOwnership> fillBots;
        std::map<ObjectGuid, Participant> participants;
        uint32 phaseMs = 0;
        bool botsSent = false;
        bool botsResent = false;
        uint8 wingAttempts = 0;
    };

    struct StrayBotTrack
    {
        ObjectGuid ownerGuid;
        ObjectGuid altGuid;
    };

    struct HumanSession
    {
        std::vector<uint32> selection;
        std::vector<AltInfo> alts;
        uint32 altsLoadedAt = 0;
        bool altsLoaded = false;
        uint64 activeRunId = 0;

        // Asynchronous addclass/alt logins cancelled before arrival.
        std::vector<uint8> strayClasses;
        std::vector<StrayBotTrack> strayAlts;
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
        void OnPartyChanged(Player* player);

        // Any thread: queued and handled on the next world update.
        void OnEncounterCredit(Map* map, uint32 dungeonCompleted);

        // Actions shared by the addon protocol and .rdf commands.
        void SendTiers(Player* player);
        void SendDungeonList(Player* player);
        void SendParty(Player* player);
        void SendState(Player* player);
        bool Queue(Player* player, bool randomQueue, bool heroic, uint8 expansionMask, uint8 difficultyTier,
                   std::vector<uint32> const& ids, std::string& error);
        bool Accept(Player* player, std::string& error);
        void Leave(Player* player);
        bool SetRole(Player* player, ObjectGuid member, uint8 role, std::string& error);
        bool SetFill(Player* player, uint8 role, ObjectGuid oldAlt, ObjectGuid newAlt, std::string& error);
        bool SetTier(Player* player, uint8 tier, std::string& error);
        [[nodiscard]] uint8 CurrentTier(Player* player) const;
        void StartDungeonClear(Player* player);
        std::string Describe(Player* player);

    private:
        struct Completion
        {
            uint32 mapId;
            uint32 instanceId;
            uint32 dungeonId;
        };

        HumanSession& Session(Player* player);
        uint64 SetupKey(Player* player) const;
        PartySetup& Setup(Player* player);
        GroupRun* FindRun(Player* player);
        GroupRun const* FindRun(Player* player) const;
        GroupRun* FindRunById(uint64 runId);

        std::vector<Player*> OnlineHumans(Player* player) const;
        std::vector<Player*> RunHumans(GroupRun const& run) const;
        std::vector<RoleCandidate> BuildCandidates(Player* viewer, PartySetup const& setup, GroupRun const* run) const;
        std::vector<AltInfo> const& Alts(Player* player, HumanSession& session, bool refresh);
        AltInfo const* FindAlt(HumanSession const& session, ObjectGuid guid) const;
        FillNeed CurrentNeed(Player* player, PartySetup& setup, GroupRun const* run);
        void PruneSetup(Player* player, PartySetup& setup);

        void BroadcastParty(Player* context);
        void BroadcastState(GroupRun const& run);
        void BroadcastDungeonList(Player* context);
        void NotifyRun(GroupRun const& run, std::string const& text);

        bool ValidateOutside(Player* player, std::string& error);
        bool ValidateParty(Player* leader, std::string& error);
        bool RequestFill(GroupRun& run, FillSlot& slot);
        void TickFilling(GroupRun& run);
        void TickEntering(GroupRun& run);
        void TickInRun(GroupRun& run);
        void TickReturning(GroupRun& run);
        void ProcessCompletions();

        void SetPhase(GroupRun& run, Phase phase);
        bool MakeReady(GroupRun& run, std::string& error);
        void StartTeleportIn(GroupRun& run);
        void CompleteRun(GroupRun& run, DungeonInfo const& dungeon);
        void CancelRun(GroupRun& run, std::string const& reason);
        void FinishRun(GroupRun& run);
        void LeaveIndividual(Player* player, GroupRun& run);

        void ReleaseFillBots(GroupRun const& run, ObjectGuid onlyOwner = ObjectGuid::Empty);
        void ReleaseBotList(Player* groupRef, std::vector<BotOwnership> const& bots);
        void ReleaseStrays(Player* player, HumanSession& session, uint32 elapsed);
        void ResetBinds(Player* leader, DungeonInfo const& dungeon);
        void TeleportPartyIn(Player* leader, GroupRun& run, DungeonInfo const& dungeon);
        void SaveRun(GroupRun const& run);
        void SaveParticipant(GroupRun const& run, Participant const& part);
        void DeleteRunRows(uint64 runId);
        void DeleteParticipantRow(ObjectGuid guid);

        std::unordered_map<ObjectGuid, HumanSession> _sessions;
        std::unordered_map<uint64, PartySetup> _setups;
        std::unordered_map<uint64, GroupRun> _runs;
        uint64 _nextRunId = 1;
        uint32 _updateTimer = 0;
        std::mutex _completionLock;
        std::vector<Completion> _completions;
    };
}

#endif
