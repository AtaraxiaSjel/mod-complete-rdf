#include "CompleteRdfMgr.h"
#include "Chat.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Group.h"
#include "InstanceSaveMgr.h"
#include "LFG.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotMgr.h"
#include "Playerbots.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "CompleteRdfCatalog.h"
#include "CompleteRdfComms.h"
#include "CompleteRdfConfig.h"
#include "CompleteRdfProgression.h"
#include "CompleteRdfRewards.h"
#include "CompleteRdfScaling.h"
#include "StringConvert.h"
#include "StringFormat.h"
#include "Timer.h"
#include "Tokenize.h"
#include "WorldSession.h"
#include <algorithm>

namespace CompleteRdf
{
    namespace
    {
        constexpr uint32 UPDATE_INTERVAL_MS = 250;
        constexpr uint32 TELEPORT_GRACE_MS  = 5000;
        constexpr uint32 BOT_RESEND_MS      = 3000;
        constexpr uint32 BOT_ARRIVAL_MS     = 12000;
        constexpr uint32 RETURN_TIMEOUT_MS  = 10000;
        constexpr uint32 WING_FIRST_MS      = 500;
        constexpr uint32 WING_RETRY_MS      = 2500;
        constexpr float ENTRANCE_RADIUS     = 30.0f;

        std::vector<Player*> OnlineMembers(Player* player)
        {
            std::vector<Player*> members;
            Group* group = player ? player->GetGroup() : nullptr;
            if (!group)
            {
                if (player)
                    members.push_back(player);
                return members;
            }

            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->GetSource())
                    members.push_back(member);
            return members;
        }

        uint32 OfflineMemberCount(Player* player)
        {
            Group* group = player ? player->GetGroup() : nullptr;
            if (!group)
                return 0;

            uint32 online = 0;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (ref->GetSource())
                    ++online;
            return group->GetMembersCount() > online ? group->GetMembersCount() - online : 0;
        }

        bool InDungeon(Player* player, uint32 mapId, uint32 instanceId)
        {
            return player && player->IsInWorld() && !player->IsBeingTeleported() &&
                   player->GetMapId() == mapId && (!instanceId || player->GetInstanceId() == instanceId);
        }

        std::string JoinOwnedBots(std::vector<BotOwnership> const& bots)
        {
            std::string out;
            for (BotOwnership const& b : bots)
            {
                if (!out.empty())
                    out.push_back(';');
                out += Acore::StringFormat("{}:{}:{}", b.botGuid.GetCounter(), b.ownerGuid.GetCounter(), b.isAlt ? 1 : 0);
            }
            return out;
        }

        std::vector<BotOwnership> ParseOwnedBots(std::string const& text)
        {
            std::vector<BotOwnership> bots;
            for (std::string_view token : Acore::Tokenize(text, ';', false))
            {
                std::vector<std::string_view> parts = Acore::Tokenize(token, ':', true);
                if (parts.size() >= 2)
                {
                    Optional<uint32> botC = Acore::StringTo<uint32>(parts[0]);
                    Optional<uint32> ownerC = Acore::StringTo<uint32>(parts[1]);
                    uint8 isAlt = parts.size() >= 3 ? Acore::StringTo<uint8>(parts[2]).value_or(0) : 0;
                    if (botC && ownerC)
                        bots.push_back({ ObjectGuid::Create<HighGuid::Player>(*botC),
                                         ObjectGuid::Create<HighGuid::Player>(*ownerC), isAlt != 0 });
                }
                else
                {
                    // Legacy comma-separated single-owner guid fallback
                    for (std::string_view legacy : Acore::Tokenize(token, ',', false))
                        if (Optional<uint32> counter = Acore::StringTo<uint32>(legacy))
                            bots.push_back({ ObjectGuid::Create<HighGuid::Player>(*counter), ObjectGuid::Empty, false });
                }
            }
            return bots;
        }

        std::string JoinOwnedAlts(std::vector<BotOwnership> const& bots, ObjectGuid owner)
        {
            std::string out;
            for (BotOwnership const& b : bots)
            {
                if (b.isAlt && b.ownerGuid == owner)
                {
                    if (!out.empty())
                        out.push_back(',');
                    out += std::to_string(b.botGuid.GetCounter());
                }
            }
            return out;
        }

        void Notify(Player* player, std::string const& text)
        {
            if (player && player->GetSession() && !player->GetSession()->IsHeadless())
                ChatHandler(player->GetSession()).PSendSysMessage("|cff66ccff[Dungeon Finder]|r {}", text);
        }

        bool IsGroupLeaderOrSolo(Player* player)
        {
            Group* group = player ? player->GetGroup() : nullptr;
            return !group || group->IsLeader(player->GetGUID());
        }

        Player* FindLeaderOrFirstHuman(GroupRun const& run)
        {
            if (Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid))
                return leader;
            for (auto const& [guid, part] : run.participants)
                if (Player* p = ObjectAccessor::FindConnectedPlayer(guid))
                    return p;
            return nullptr;
        }
    }

    Mgr& Mgr::Instance()
    {
        static Mgr instance;
        return instance;
    }

    HumanSession& Mgr::Session(Player* player)
    {
        return _sessions[player->GetGUID()];
    }

    uint64 Mgr::SetupKey(Player* player) const
    {
        if (Group* group = player->GetGroup())
            return uint64(group->GetGUID().GetCounter());
        return uint64(player->GetGUID().GetCounter()) | (1ULL << 63);
    }

    PartySetup& Mgr::Setup(Player* player)
    {
        return _setups[SetupKey(player)];
    }

    GroupRun* Mgr::FindRunById(uint64 runId)
    {
        if (!runId)
            return nullptr;
        auto itr = _runs.find(runId);
        return itr != _runs.end() ? &itr->second : nullptr;
    }

    GroupRun* Mgr::FindRun(Player* player)
    {
        if (!player)
            return nullptr;
        auto const sItr = _sessions.find(player->GetGUID());
        if (sItr == _sessions.end() || !sItr->second.activeRunId)
            return nullptr;
        return FindRunById(sItr->second.activeRunId);
    }

    GroupRun const* Mgr::FindRun(Player* player) const
    {
        if (!player)
            return nullptr;
        auto const sItr = _sessions.find(player->GetGUID());
        if (sItr == _sessions.end() || !sItr->second.activeRunId)
            return nullptr;
        auto const rItr = _runs.find(sItr->second.activeRunId);
        return rItr != _runs.end() ? &rItr->second : nullptr;
    }

    std::vector<Player*> Mgr::OnlineHumans(Player* player) const
    {
        std::vector<Player*> humans;
        for (Player* member : OnlineMembers(player))
            if (IsHumanPlayer(member))
                humans.push_back(member);
        return humans;
    }

    std::vector<Player*> Mgr::RunHumans(GroupRun const& run) const
    {
        std::vector<Player*> humans;
        for (auto const& [guid, part] : run.participants)
            if (Player* p = ObjectAccessor::FindConnectedPlayer(guid))
                humans.push_back(p);
        return humans;
    }

    void Mgr::NotifyRun(GroupRun const& run, std::string const& text)
    {
        for (Player* human : RunHumans(run))
            Notify(human, text);
    }

    void Mgr::BroadcastParty(Player* context)
    {
        for (Player* human : OnlineHumans(context))
            SendParty(human);
    }

    void Mgr::BroadcastDungeonList(Player* context)
    {
        for (Player* human : OnlineHumans(context))
            SendDungeonList(human);
    }

    void Mgr::BroadcastState(GroupRun const& run)
    {
        for (Player* human : RunHumans(run))
            SendState(human);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Addon protocol

    void Mgr::HandleAddonMessage(Player* player, std::string const& body)
    {
        std::string::size_type const colon = body.find(':');
        std::string const command = body.substr(0, colon);
        std::string const payload = colon == std::string::npos ? std::string() : body.substr(colon + 1);
        std::vector<std::string_view> const fields = Acore::Tokenize(payload, ',', true);

        if (!Cfg().enable)
        {
            Comms::SendError(player, "Complete RDF is disabled on this server.");
            return;
        }

        std::string error;
        if (command == "HELLO")
        {
            Alts(player, Session(player), true);
            SendTiers(player);
            SendDungeonList(player);
            SendParty(player);
            SendState(player);
        }
        else if (command == "LIST")
        {
            SendTiers(player);
            SendDungeonList(player);
        }
        else if (command == "PARTY")
        {
            SendParty(player);
        }
        else if (command == "ROLE")
        {
            uint32 const counter = fields.size() > 0 ? Acore::StringTo<uint32>(fields[0]).value_or(0) : 0;
            uint8 const role = fields.size() > 1 ? Acore::StringTo<uint8>(fields[1]).value_or(ROLE_AUTO) : ROLE_AUTO;
            ObjectGuid const member = counter ? ObjectGuid::Create<HighGuid::Player>(counter) : player->GetGUID();
            if (!SetRole(player, member, role, error))
            {
                Comms::SendError(player, error);
                SendParty(player);
            }
        }
        else if (command == "FILL")
        {
            uint8 const role = fields.size() > 0 ? Acore::StringTo<uint8>(fields[0]).value_or(0) : 0;
            uint32 const oldCounter = fields.size() > 1 ? Acore::StringTo<uint32>(fields[1]).value_or(0) : 0;
            uint32 const newCounter = fields.size() > 2 ? Acore::StringTo<uint32>(fields[2]).value_or(0) : 0;
            ObjectGuid const oldAlt = oldCounter ? ObjectGuid::Create<HighGuid::Player>(oldCounter) : ObjectGuid::Empty;
            ObjectGuid const newAlt = newCounter ? ObjectGuid::Create<HighGuid::Player>(newCounter) : ObjectGuid::Empty;
            if (!SetFill(player, role, oldAlt, newAlt, error))
            {
                Comms::SendError(player, error);
                SendParty(player);
            }
        }
        else if (command == "TIER")
        {
            uint8 const tier = fields.size() > 0 ? Acore::StringTo<uint8>(fields[0]).value_or(0) : 0;
            if (!SetTier(player, tier, error))
            {
                Comms::SendError(player, error);
                SendState(player);
            }
        }
        else if (command == "QSELB")
            Session(player).selection.clear();
        else if (command == "QSEL")
        {
            std::vector<uint32>& selection = Session(player).selection;
            for (std::string_view token : Acore::Tokenize(payload, ';', false))
                if (Optional<uint32> id = Acore::StringTo<uint32>(token))
                    if (selection.size() < 512)
                        selection.push_back(*id);
        }
        else if (command == "QUEUE")
        {
            // QUEUE:<0 specific|1 random>,<heroic 0|1>,<expansion mask>,<tier>[,<id;id;...>]
            bool const randomQueue = fields.size() > 0 && fields[0] == "1";
            bool const heroic = fields.size() > 1 && fields[1] == "1";
            uint8 const expansionMask = fields.size() > 2 ? Acore::StringTo<uint8>(fields[2]).value_or(7) : 7;
            uint8 const tier = fields.size() > 3 ? Acore::StringTo<uint8>(fields[3]).value_or(Setup(player).difficultyTier)
                                                 : Setup(player).difficultyTier;
            std::vector<uint32> ids;
            if (fields.size() > 4)
                for (std::string_view token : Acore::Tokenize(fields[4], ';', false))
                    if (Optional<uint32> id = Acore::StringTo<uint32>(token))
                        ids.push_back(*id);
            if (ids.empty())
                ids.swap(Session(player).selection);
            Session(player).selection.clear();

            if (!Queue(player, randomQueue, heroic, expansionMask, tier, ids, error))
                Comms::SendError(player, error);
        }
        else if (command == "ACCEPT")
        {
            if (!Accept(player, error))
                Comms::SendError(player, error);
        }
        else if (command == "CANCEL" || command == "LEAVE")
            Leave(player);
        else if (command == "DCON")
            StartDungeonClear(player);
    }

    void Mgr::SendTiers(Player* player)
    {
        std::vector<std::string> entries;
        for (uint8 t = 0; t <= MAX_DIFFICULTY_TIER; ++t)
        {
            TierConfig const& tc = Cfg().GetTier(t);
            entries.push_back(Acore::StringFormat("{},{},{:.2f},{:.2f}", t, tc.name, tc.hpMult, tc.dmgMult));
        }
        Comms::SendList(player, "TIERS", entries);
    }

    void Mgr::SendDungeonList(Player* player)
    {
        std::vector<Player*> const humans = OnlineHumans(player);
        std::vector<PartyDungeonEval> const dungeons = Catalog::Instance().EvaluateParty(humans);

        std::vector<std::string> entries;
        entries.reserve(dungeons.size());
        for (PartyDungeonEval const& eval : dungeons)
        {
            DungeonInfo const* dungeon = eval.dungeon;
            // In solo mode, never offer dungeons the account can't load at all.
            if (humans.size() <= 1 && eval.lock == lfg::LFG_LOCKSTATUS_INSUFFICIENT_EXPANSION)
                continue;

            std::string blocker = eval.blockerName;
            if (blocker == player->GetName())
                blocker.clear();

            entries.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{},{}", dungeon->id, dungeon->minLevel,
                dungeon->maxLevel, dungeon->targetLevel, dungeon->expansion, dungeon->heroic ? 1 : 0, eval.lock,
                blocker, dungeon->name));
        }

        Comms::Send(player, "DUNGB", Acore::StringFormat("{},{},{}", entries.size(),
            IsProgressionModuleActive() ? 1 : 0, Cfg().scalingEnable ? 1 : 0));
        Comms::SendList(player, "DUNG", entries);
        Comms::Send(player, "DUNGE");
    }

    std::vector<RoleCandidate> Mgr::BuildCandidates(Player* viewer, PartySetup const& setup, GroupRun const* run) const
    {
        std::vector<RoleCandidate> candidates;
        for (Player* member : OnlineMembers(viewer))
        {
            RoleCandidate candidate;
            candidate.guid = member->GetGUID();
            candidate.name = member->GetName();
            candidate.allowed = AllowedRoles(viewer, member);
            candidate.preferred = AutoRole(member);
            if (!(candidate.allowed & candidate.preferred))
                candidate.preferred = (candidate.allowed & ROLE_DPS) ? ROLE_DPS : candidate.allowed;

            auto const choice = setup.roleChoice.find(member->GetGUID());
            if (choice != setup.roleChoice.end())
                candidate.chosen = choice->second;

            if (run && run->phase != Phase::Idle)
            {
                auto const assigned = run->roles.find(member->GetGUID());
                if (assigned != run->roles.end())
                    candidate.chosen = assigned->second;
            }

            candidates.push_back(std::move(candidate));
        }
        return candidates;
    }

    void Mgr::PruneSetup(Player* player, PartySetup& setup)
    {
        std::set<ObjectGuid> activeHumans;
        for (Player* h : OnlineHumans(player))
            activeHumans.insert(h->GetGUID());

        for (auto itr = setup.altPicks.begin(); itr != setup.altPicks.end();)
        {
            if (!activeHumans.count(itr->ownerGuid))
            {
                itr = setup.altPicks.erase(itr);
                continue;
            }
            Player* owner = ObjectAccessor::FindConnectedPlayer(itr->ownerGuid);
            if (!owner || ObjectAccessor::FindConnectedPlayer(itr->altGuid))
            {
                itr = setup.altPicks.erase(itr);
                continue;
            }
            ++itr;
        }
    }

    void Mgr::SendParty(Player* player)
    {
        HumanSession& sess = Session(player);
        GroupRun const* run = FindRun(player);
        PartySetup& setup = Setup(player);
        if (!run || run->phase == Phase::Idle)
            PruneSetup(player, setup);

        std::vector<RoleCandidate> candidates = BuildCandidates(player, setup, run);
        FillNeed need;
        std::string error;
        bool const solved = SolveComposition(candidates, need, error);

        std::vector<std::string> entries;
        for (RoleCandidate const& candidate : candidates)
        {
            Player* member = ObjectAccessor::FindConnectedPlayer(candidate.guid);
            if (!member)
                continue;

            // guid,class,level,kind,allowed,chosen,assigned,name
            entries.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{}",
                member == player ? 0 : candidate.guid.GetCounter(), member->getClass(), member->GetLevel(),
                uint32(KindOf(player, member)), candidate.allowed, candidate.chosen, solved ? candidate.assigned : 0,
                candidate.name));
        }

        std::vector<std::string> altEntries;
        std::vector<std::string> fillEntries;
        if (!run || run->phase == Phase::Idle)
        {
            std::vector<AltInfo> const& alts = Alts(player, sess, false);
            for (AltInfo const& alt : alts)
                altEntries.push_back(Acore::StringFormat("{},{},{},{},{},{}", alt.guid.GetCounter(), alt.classId,
                    alt.level, alt.specTab, alt.roles, alt.name));

            for (AltPick const& pick : setup.altPicks)
            {
                // altGuid,ownerGuid,role,classId,level,specTab,ownerName,altName
                fillEntries.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{}",
                    pick.altGuid.GetCounter(),
                    pick.ownerGuid == player->GetGUID() ? 0 : pick.ownerGuid.GetCounter(),
                    pick.role, pick.classId, pick.level, pick.specTab, pick.ownerName, pick.altName));
            }
        }

        Comms::Send(player, "PARTYB");
        Comms::SendList(player, "PARTY", entries);
        Comms::SendList(player, "ALT", altEntries);
        Comms::SendList(player, "FILLS", fillEntries);
        Comms::Send(player, "PARTYE", Acore::StringFormat("{},{},{},{},{},{},{}",
            need.tanks, need.healers, need.dps, OfflineMemberCount(player),
            Cfg().coopAllowMemberAlts ? 1 : 0, IsGroupLeaderOrSolo(player) ? 1 : 0,
            solved ? "" : error));
    }

    void Mgr::SendState(Player* player)
    {
        GroupRun const* run = FindRun(player);
        PartySetup const& setup = Setup(player);

        if (!run || run->phase == Phase::Idle)
        {
            uint8 const humanCount = uint8(std::max<std::size_t>(1, OnlineHumans(player).size()));
            // phase,dungeonId,filled,toFill,random,heroic,hasWing,outside,tier,readyAcc,readyTot,selfAcc,isLeader,humans,name
            Comms::Send(player, "STATE", Acore::StringFormat("0,0,0,0,0,0,0,0,{},0,0,0,{},{},",
                setup.difficultyTier, IsGroupLeaderOrSolo(player) ? 1 : 0, humanCount));
            return;
        }

        DungeonInfo const* dungeon = Catalog::Instance().Find(run->dungeonId);

        uint32 filled = 0;
        for (FillSlot const& slot : run->fills)
            if (slot.applied)
                ++filled;

        uint32 readyAccepted = 0;
        uint32 readyTotal = uint32(run->participants.size());
        bool selfAccepted = false;
        bool outside = false;
        bool isLeader = (run->leaderGuid == player->GetGUID());

        for (auto const& [guid, part] : run->participants)
        {
            if (part.accepted)
                ++readyAccepted;
            if (guid == player->GetGUID())
            {
                selfAccepted = part.accepted;
                outside = part.outside;
            }
        }

        Comms::Send(player, "STATE", Acore::StringFormat("{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
            uint32(run->phase), run->dungeonId, filled, run->fills.size(), run->randomQueue ? 1 : 0,
            dungeon && dungeon->heroic ? 1 : 0, dungeon && !dungeon->dcWing.empty() ? 1 : 0,
            outside ? 1 : 0, run->difficultyTier, readyAccepted, readyTotal,
            selfAccepted ? 1 : 0, isLeader ? 1 : 0, readyTotal,
            dungeon ? dungeon->name : ""));
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Queue

    bool Mgr::ValidateOutside(Player* player, std::string& error)
    {
        if (!player->IsInWorld() || player->IsBeingTeleported())
            error = player->GetName() + " is between zones.";
        else if (!player->IsAlive())
            error = player->GetName() + " cannot queue while dead.";
        else if (player->IsInCombat())
            error = player->GetName() + " cannot queue while in combat.";
        else if (player->IsInFlight())
            error = player->GetName() + " cannot queue while flying.";
        else if (player->GetMap()->Instanceable())
            error = player->GetName() + " must leave their current instance first.";
        return error.empty();
    }

    bool Mgr::ValidateParty(Player* leader, std::string& error)
    {
        if (Group* group = leader->GetGroup())
        {
            if (group->isRaidGroup())
                error = "Complete RDF needs a party, not a raid.";
            else if (group->isLFGGroup() || group->isBGGroup() || group->isBFGroup())
                error = "Leave your Dungeon Finder or battleground group first.";
            else if (!group->IsLeader(leader->GetGUID()))
                error = "You need to be the party leader to start the queue.";
            else if (uint32 offline = OfflineMemberCount(leader))
                error = Acore::StringFormat("{} party member(s) are offline - remove them from the party first.", offline);
        }

        return error.empty();
    }

    bool Mgr::Queue(Player* player, bool randomQueue, bool heroic, uint8 expansionMask, uint8 difficultyTier,
                    std::vector<uint32> const& ids, std::string& error)
    {
        if (FindRun(player))
        {
            error = "You are already queued or in a dungeon.";
            return false;
        }

        if (!ValidateParty(player, error))
            return false;

        std::vector<Player*> const humans = OnlineHumans(player);
        for (Player* human : humans)
        {
            if (FindRun(human))
            {
                error = human->GetName() + " is already in a dungeon run.";
                return false;
            }
            if (!ValidateOutside(human, error))
                return false;
        }

        PartySetup& setup = Setup(player);
        PruneSetup(player, setup);
        setup.difficultyTier = std::min<uint8>(difficultyTier, MAX_DIFFICULTY_TIER);

        std::vector<RoleCandidate> candidates = BuildCandidates(player, setup, nullptr);
        FillNeed need;
        if (!SolveComposition(candidates, need, error))
            return false;

        std::set<uint32> const wanted(ids.begin(), ids.end());
        std::vector<DungeonInfo const*> pool;
        std::string firstBlocker;
        for (PartyDungeonEval const& eval : Catalog::Instance().EvaluateParty(humans))
        {
            DungeonInfo const* dungeon = eval.dungeon;
            if (dungeon->heroic != heroic || !(expansionMask & (1 << dungeon->expansion)))
                continue;
            if (!randomQueue && !wanted.count(dungeon->id))
                continue;
            if (eval.lock != LOCK_NONE)
            {
                if (firstBlocker.empty() && !eval.blockerName.empty())
                    firstBlocker = eval.blockerName;
                continue;
            }
            pool.push_back(dungeon);
        }

        if (pool.empty())
        {
            if (!firstBlocker.empty())
                error = Acore::StringFormat("No matching dungeon is unlocked for all members (blocked by {}).", firstBlocker);
            else
                error = randomQueue ? "No dungeon you can enter matches your filters." :
                                      "None of the selected dungeons is available to all party members.";
            return false;
        }

        DungeonInfo const* dungeon = pool[urand(0, uint32(pool.size()) - 1)];

        GroupRun run;
        run.runId = _nextRunId++;
        run.leaderGuid = player->GetGUID();
        run.groupLowGuid = player->GetGroup() ? player->GetGroup()->GetGUID().GetCounter() : 0;
        run.dungeonId = dungeon->id;
        run.randomQueue = randomQueue;
        run.difficultyTier = setup.difficultyTier;
        run.mapId = dungeon->mapId;

        for (RoleCandidate const& candidate : candidates)
            run.roles[candidate.guid] = candidate.assigned;

        for (Player* human : humans)
        {
            Participant part;
            part.guid = human->GetGUID();
            part.isLeader = (human == player);
            run.participants[part.guid] = part;
        }

        std::set<uint8> partyClasses;
        for (Player* member : OnlineMembers(player))
        {
            partyClasses.insert(member->getClass());
            run.knownMembers.insert(member->GetGUID());
        }

        auto const addSlots = [&](uint8 role, uint8 count)
        {
            for (uint8 i = 0; i < count; ++i)
            {
                FillSlot slot;
                slot.role = role;
                slot.ownerGuid = player->GetGUID();
                slot.classOrder = FillClassOrder(role, partyClasses, player->GetLevel());
                if (!slot.classOrder.empty())
                    partyClasses.insert(slot.classOrder.front());
                run.fills.push_back(std::move(slot));
            }
        };
        addSlots(ROLE_TANK, need.tanks);
        addSlots(ROLE_HEAL, need.healers);
        addSlots(ROLE_DPS, need.dps);

        // Assign slotted alts (owned by any co-op human).
        std::set<ObjectGuid> usedAlts;
        for (FillSlot& slot : run.fills)
        {
            for (AltPick const& pick : setup.altPicks)
            {
                if (pick.role != slot.role || usedAlts.count(pick.altGuid))
                    continue;
                Player* owner = ObjectAccessor::FindConnectedPlayer(pick.ownerGuid);
                if (!owner || !GET_PLAYERBOT_MGR(owner))
                    continue;
                slot.ownerGuid = pick.ownerGuid;
                slot.altGuid = pick.altGuid;
                slot.altName = pick.altName;
                slot.classId = pick.classId;
                usedAlts.insert(pick.altGuid);
                break;
            }
        }

        // Check PlayerbotMgr availability for pool slots.
        bool needsPoolBot = false;
        for (FillSlot const& slot : run.fills)
            if (slot.altGuid.IsEmpty())
                needsPoolBot = true;

        if (needsPoolBot && !GET_PLAYERBOT_MGR(player))
        {
            error = "Playerbots is not active for the party leader to summon pool bots.";
            return false;
        }

        GroupRun& storedRun = _runs[run.runId] = std::move(run);
        for (Player* human : humans)
            Session(human).activeRunId = storedRun.runId;

        for (FillSlot& slot : storedRun.fills)
        {
            if (!RequestFill(storedRun, slot))
            {
                CancelRun(storedRun, std::string("No free ") + RoleName(slot.role) +
                    " character in the addclass pool for your faction (Playerbots.AddClassAccountPoolSize).");
                return true;
            }
        }

        LOG_INFO("module", "mod-complete-rdf: {} queued co-op party ({} humans, {} bots) for {} [tier {}]",
            player->GetName(), humans.size(), storedRun.fills.size(), dungeon->name, storedRun.difficultyTier);

        if (storedRun.fills.empty())
        {
            if (!MakeReady(storedRun, error))
            {
                CancelRun(storedRun, error);
                return true;
            }
        }
        else
        {
            SetPhase(storedRun, Phase::Filling);
            NotifyRun(storedRun, Acore::StringFormat("Queued for {} ({}). Adding {} bot(s)...",
                dungeon->name, Cfg().GetTier(storedRun.difficultyTier).name, storedRun.fills.size()));
        }

        return true;
    }

    bool Mgr::RequestFill(GroupRun& run, FillSlot& slot)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        if (!leader)
            return false;

        if (!slot.altGuid.IsEmpty())
        {
            Player* owner = ObjectAccessor::FindConnectedPlayer(slot.ownerGuid);
            PlayerbotMgr* ownerMgr = owner ? GET_PLAYERBOT_MGR(owner) : nullptr;
            if (ownerMgr)
            {
                std::string args = "add " + slot.altName;
                std::vector<std::string> const messages = ownerMgr->HandlePlayerbotCommand(args.data(), owner);
                for (std::string const& message : messages)
                {
                    if (message.size() >= 5 && message.compare(message.size() - 5, 5, " - ok") == 0)
                        return true;
                }
            }

            NotifyRun(run, Acore::StringFormat("Couldn't log in {} - using an addclass bot instead.", slot.altName));
            slot.altGuid.Clear();
            slot.altName.clear();
            slot.ownerGuid = run.leaderGuid;
        }

        PlayerbotMgr* leaderMgr = GET_PLAYERBOT_MGR(leader);
        if (!leaderMgr)
            return false;

        while (slot.nextClass < slot.classOrder.size())
        {
            uint8 const classId = slot.classOrder[slot.nextClass++];
            std::string const token = ClassToken(classId);
            std::string args = "addclass " + token;
            std::vector<std::string> const messages = leaderMgr->HandlePlayerbotCommand(args.data(), leader);

            if (std::find(messages.begin(), messages.end(), "Add class " + token) != messages.end())
            {
                slot.classId = classId;
                return true;
            }
        }

        return false;
    }

    void Mgr::TickFilling(GroupRun& run)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        if (!leader)
        {
            CancelRun(run, "The party leader disconnected.");
            return;
        }

        for (Player* member : OnlineMembers(leader))
        {
            if (run.knownMembers.count(member->GetGUID()) || !member->IsInWorld() || !GET_PLAYERBOT_AI(member))
                continue;

            FillSlot* match = nullptr;
            for (FillSlot& slot : run.fills)
                if (slot.guid.IsEmpty() && slot.altGuid == member->GetGUID())
                {
                    match = &slot;
                    break;
                }

            bool const pool = sRandomPlayerbotMgr.IsAddclassBot(member);
            if (!match && !pool)
                continue;

            run.knownMembers.insert(member->GetGUID());

            if (!match)
                for (FillSlot& slot : run.fills)
                    if (slot.guid.IsEmpty() && slot.altGuid.IsEmpty() && slot.classId == member->getClass())
                    {
                        match = &slot;
                        break;
                    }

            if (!match)
                for (FillSlot& slot : run.fills)
                    if (slot.guid.IsEmpty() && slot.altGuid.IsEmpty() && slot.classId &&
                        (ClassRoles(member->getClass()) & slot.role))
                    {
                        match = &slot;
                        break;
                    }

            if (!match)
                continue;

            match->guid = member->GetGUID();
            run.fillBots.push_back({ member->GetGUID(), match->ownerGuid, !match->altGuid.IsEmpty() });
        }

        bool allApplied = true;
        for (FillSlot& slot : run.fills)
        {
            if (slot.applied)
                continue;

            allApplied = false;
            Player* bot = slot.guid.IsEmpty() ? nullptr : ObjectAccessor::FindConnectedPlayer(slot.guid);
            if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
                continue;

            Player* owner = ObjectAccessor::FindConnectedPlayer(slot.ownerGuid);
            if (!owner)
                owner = leader;

            std::string error;
            if (!ApplyBotRole(owner, bot, slot.role, slot.altGuid.IsEmpty() ? SpecFix::Respec : SpecFix::Trust, error))
            {
                CancelRun(run, error);
                return;
            }

            slot.applied = true;
            run.roles[slot.guid] = slot.role;
            NotifyRun(run, Acore::StringFormat("{} joins as {}.", bot->GetName(), RoleName(slot.role)));
            BroadcastState(run);
            BroadcastParty(leader);
        }

        if (allApplied)
        {
            std::string error;
            if (!MakeReady(run, error))
                CancelRun(run, error);
            return;
        }

        if (run.phaseMs >= Cfg().fillTimeoutSec * IN_MILLISECONDS)
            CancelRun(run, "Timed out waiting for bots to join.");
    }

    bool Mgr::MakeReady(GroupRun& run, std::string& error)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        if (!leader)
        {
            error = "The party leader is offline.";
            return false;
        }

        // Apply roles to pre-existing bots in the group.
        for (Player* member : OnlineMembers(leader))
        {
            if (IsHumanPlayer(member))
                continue;

            bool const isFillBot = std::any_of(run.fillBots.begin(), run.fillBots.end(),
                [&](BotOwnership const& b) { return b.botGuid == member->GetGUID(); });
            if (isFillBot)
                continue;

            auto const role = run.roles.find(member->GetGUID());
            if (role == run.roles.end())
                continue;

            if (!ApplyBotRole(leader, member, role->second,
                    KindOf(leader, member) == KIND_POOL ? SpecFix::Respec : SpecFix::Require, error))
                return false;
        }

        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        if (!dungeon)
        {
            error = "The selected dungeon is no longer available.";
            return false;
        }

        for (auto& [guid, part] : run.participants)
            part.accepted = false;

        SetPhase(run, Phase::Ready);
        uint32 const total = uint32(run.participants.size());
        for (Player* human : RunHumans(run))
        {
            Comms::Send(human, "READY", Acore::StringFormat("{},{},{},{},0,{},{}",
                dungeon->id, Cfg().readyTimeoutSec, dungeon->heroic ? 1 : 0, run.difficultyTier, total, dungeon->name));
            SendParty(human);
        }

        NotifyRun(run, Acore::StringFormat("Your group for {}{} [{}] is ready. All players must type .rdf enter (or click Enter Dungeon).",
            dungeon->name, dungeon->heroic ? " (Heroic)" : "", Cfg().GetTier(run.difficultyTier).name));
        return true;
    }

    bool Mgr::Accept(Player* player, std::string& error)
    {
        GroupRun* run = FindRun(player);
        if (!run || run->phase != Phase::Ready)
        {
            error = "Your dungeon isn't ready yet.";
            return false;
        }

        auto partItr = run->participants.find(player->GetGUID());
        if (partItr == run->participants.end())
        {
            error = "You are not part of this run.";
            return false;
        }

        if (!ValidateOutside(player, error))
            return false;

        if (!partItr->second.accepted)
        {
            partItr->second.accepted = true;
            uint32 acceptedCount = 0;
            for (auto const& [guid, p] : run->participants)
                if (p.accepted)
                    ++acceptedCount;

            BroadcastState(*run);
            if (acceptedCount < run->participants.size())
            {
                NotifyRun(*run, Acore::StringFormat("{} accepted ({}/{} ready).",
                    player->GetName(), acceptedCount, run->participants.size()));
                return true;
            }
        }

        // Check if everyone has accepted now.
        for (auto const& [guid, p] : run->participants)
            if (!p.accepted)
                return true;

        StartTeleportIn(*run);
        return true;
    }

    void Mgr::StartTeleportIn(GroupRun& run)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        std::string error;
        if (!leader || !ValidateParty(leader, error))
        {
            CancelRun(run, error.empty() ? "The party leader is unavailable." : error);
            return;
        }

        std::vector<Player*> const humans = RunHumans(run);
        if (humans.size() != run.participants.size())
        {
            CancelRun(run, "A party member went offline before entering.");
            return;
        }

        for (Player* human : humans)
        {
            if (!ValidateOutside(human, error))
            {
                CancelRun(run, error);
                return;
            }
        }

        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        Group* group = leader->GetGroup();
        if (!dungeon || (run.participants.size() + run.fills.size() > 1 && !group))
        {
            CancelRun(run, "Your party is gone - queue again.");
            return;
        }

        for (Player* human : humans)
        {
            Participant& part = run.participants[human->GetGUID()];
            part.returnMap = human->GetMapId();
            part.returnX = human->GetPositionX();
            part.returnY = human->GetPositionY();
            part.returnZ = human->GetPositionZ();
            part.returnO = human->GetOrientation();
            part.outside = false;
        }

        run.prevDifficulty = group ? group->GetDungeonDifficulty() : leader->GetDungeonDifficulty();
        run.instanceId = 0;
        run.botsSent = false;
        run.botsResent = false;

        if (group && group->GetDungeonDifficulty() != dungeon->difficulty)
            group->SetDungeonDifficulty(dungeon->difficulty);
        else if (!group && leader->GetDungeonDifficulty() != dungeon->difficulty)
            leader->SetDungeonDifficulty(dungeon->difficulty);

        if (Cfg().resetInstanceBeforeRun)
            ResetBinds(leader, *dungeon);

        SaveRun(run);

        if (!leader->TeleportTo(dungeon->mapId, dungeon->x, dungeon->y, dungeon->z, dungeon->o))
        {
            if (group && group->GetDungeonDifficulty() != run.prevDifficulty)
                group->SetDungeonDifficulty(run.prevDifficulty);
            else if (!group && leader->GetDungeonDifficulty() != run.prevDifficulty)
                leader->SetDungeonDifficulty(run.prevDifficulty);
            DeleteRunRows(run.runId);
            SetPhase(run, Phase::Ready);
            for (auto& [guid, p] : run.participants)
                p.accepted = false;
            Comms::SendError(leader, "The teleport into the dungeon was refused.");
            BroadcastState(run);
            return;
        }

        SetPhase(run, Phase::Entering);
    }

    void Mgr::ResetBinds(Player* leader, DungeonInfo const& dungeon)
    {
        for (Player* member : OnlineMembers(leader))
        {
            InstancePlayerBind* bind = sInstanceSaveMgr->PlayerGetBoundInstance(member->GetGUID(), dungeon.mapId,
                dungeon.difficulty);
            if (!bind || !bind->save)
                continue;

            // Keep real humans' permanent heroic lockouts; drop non-permanent binds and bot binds.
            if (bind->perm && IsHumanPlayer(member))
                continue;

            Map* map = sMapMgr->FindMap(dungeon.mapId, bind->save->GetInstanceId());
            if (map && map->HavePlayers())
                continue;

            sInstanceSaveMgr->PlayerUnbindInstance(member->GetGUID(), dungeon.mapId, dungeon.difficulty, true, member);
        }
    }

    void Mgr::TeleportPartyIn(Player* leader, GroupRun& run, DungeonInfo const& dungeon)
    {
        for (Player* member : OnlineMembers(leader))
        {
            if (member == leader || InDungeon(member, run.mapId, run.instanceId) || member->IsBeingTeleported())
                continue;

            member->TeleportTo(dungeon.mapId, dungeon.x, dungeon.y, dungeon.z, dungeon.o);
        }
    }

    void Mgr::TickEntering(GroupRun& run)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        if (!leader || !dungeon)
        {
            FinishRun(run);
            return;
        }

        if (!run.botsSent)
        {
            if (!InDungeon(leader, run.mapId, 0))
            {
                if (!leader->IsBeingTeleported() && run.phaseMs >= TELEPORT_GRACE_MS)
                {
                    if (Group* group = leader->GetGroup())
                    {
                        if (group->GetDungeonDifficulty() != run.prevDifficulty)
                            group->SetDungeonDifficulty(run.prevDifficulty);
                    }
                    else if (leader->GetDungeonDifficulty() != run.prevDifficulty)
                    {
                        leader->SetDungeonDifficulty(run.prevDifficulty);
                    }
                    DeleteRunRows(run.runId);
                    for (auto& [guid, p] : run.participants)
                        p.accepted = false;
                    SetPhase(run, Phase::Ready);
                    NotifyRun(run, "Could not enter the dungeon (instance limit or progression lock?). Your group is still ready.");
                }
                return;
            }

            run.instanceId = leader->GetInstanceId();
            run.botsSent = true;
            run.phaseMs = 0;

            Scaling::Instance().RegisterInstance(run.mapId, run.instanceId, uint8(run.participants.size()), run.difficultyTier);
            SaveRun(run);
            TeleportPartyIn(leader, run, *dungeon);
            return;
        }

        bool everyoneIn = true;
        for (Player* member : OnlineMembers(leader))
            if (!InDungeon(member, run.mapId, run.instanceId))
                everyoneIn = false;

        if (!everyoneIn && !run.botsResent && run.phaseMs >= BOT_RESEND_MS)
        {
            run.botsResent = true;
            TeleportPartyIn(leader, run, *dungeon);
        }

        if (everyoneIn || run.phaseMs >= BOT_ARRIVAL_MS)
        {
            if (!everyoneIn)
                NotifyRun(run, "Some party members didn't make it in yet.");

            SetPhase(run, Phase::InRun);
            ScaleProfile const prof = Scaling::ComputeProfile(run.mapId, run.instanceId,
                uint8(run.participants.size()), run.difficultyTier);
            NotifyRun(run, Acore::StringFormat("Welcome to {}{} [{} | {:.2f}x HP, {:.2f}x DMG].",
                dungeon->name, dungeon->heroic ? " (Heroic)" : "",
                Cfg().GetTier(run.difficultyTier).name, prof.trashHpMult, prof.trashDmgMult));
        }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // In the dungeon

    void Mgr::TickInRun(GroupRun& run)
    {
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        std::string const name = dungeon ? dungeon->name : "the dungeon";

        // Check if leader entered a fresh instanceId after an instance reset while outside.
        if (leader && leader->IsInWorld() && !leader->IsBeingTeleported() &&
            leader->GetMapId() == run.mapId && leader->GetInstanceId() != run.instanceId)
        {
            Scaling::Instance().UnregisterInstance(run.mapId, run.instanceId);
            run.instanceId = leader->GetInstanceId();
            run.wingAttempts = 0;
            run.botsResent = false;
            Scaling::Instance().RegisterInstance(run.mapId, run.instanceId, uint8(run.participants.size()), run.difficultyTier);
            for (auto& [guid, p] : run.participants)
                p.outside = false;
            SetPhase(run, Phase::InRun);
            SaveRun(run);
            if (dungeon)
                TeleportPartyIn(leader, run, *dungeon);
            NotifyRun(run, name + " was reset. Bringing your party into the new instance.");
            return;
        }

        for (auto& [guid, part] : run.participants)
        {
            Player* human = ObjectAccessor::FindConnectedPlayer(guid);
            if (!human || !human->IsInWorld() || human->IsBeingTeleported())
                continue;

            bool const nowOutside = (human->GetMapId() != run.mapId);
            if (nowOutside != part.outside)
            {
                part.outside = nowOutside;
                SendState(human);
                if (nowOutside)
                    Notify(human, "You are outside " + name + ". Your party is still inside: walk back in or use Leave Dungeon.");
                else
                    Notify(human, "Welcome back to " + name + ".");
            }
        }

        // Only the run leader latches the mod-dungeon-clear wing so co-op members never overwrite it.
        if (leader && dungeon && !dungeon->dcWing.empty() && Cfg().dcSetWing && run.phase == Phase::InRun &&
            run.wingAttempts < 2 && run.phaseMs >= (run.wingAttempts ? WING_RETRY_MS : WING_FIRST_MS) &&
            InDungeon(leader, run.mapId, run.instanceId))
        {
            ++run.wingAttempts;
            ChatHandler(leader->GetSession()).ParseCommands(".dc wing " + dungeon->dcWing);
        }
    }

    void Mgr::OnEncounterCredit(Map* map, uint32 dungeonCompleted)
    {
        std::lock_guard<std::mutex> lock(_completionLock);
        _completions.push_back({ map->GetId(), map->GetInstanceId(), dungeonCompleted });
    }

    void Mgr::ProcessCompletions()
    {
        std::vector<Completion> completions;
        {
            std::lock_guard<std::mutex> lock(_completionLock);
            completions.swap(_completions);
        }

        for (Completion const& completion : completions)
        {
            for (auto& [runId, run] : _runs)
            {
                if (run.phase != Phase::InRun || run.mapId != completion.mapId || run.instanceId != completion.instanceId)
                    continue;

                DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
                if (!dungeon)
                    continue;

                bool matches = completion.dungeonId == run.dungeonId;
                if (!matches && !Catalog::Instance().IsMultiWing(dungeon->mapId, dungeon->difficulty))
                    if (LFGDungeonEntry const* entry = sLFGDungeonStore.LookupEntry(completion.dungeonId))
                        matches = entry->MapID == dungeon->mapId;
                if (!matches)
                    continue;

                CompleteRun(run, *dungeon);
                break;
            }
        }
    }

    void Mgr::CompleteRun(GroupRun& run, DungeonInfo const& dungeon)
    {
        SetPhase(run, Phase::Complete);
        CharacterDatabase.Execute("UPDATE complete_rdf_run SET completed = 1 WHERE run_id = {}", run.runId);

        for (Player* human : RunHumans(run))
        {
            RewardResult reward;
            if (Cfg().rewardSpecificRuns || run.randomQueue)
                reward = GrantReward(human, dungeon);

            Comms::Send(human, "COMPLETE", Acore::StringFormat("{},{},{},{},{},{}",
                dungeon.id, reward.granted ? 1 : 0, reward.firstOfDay ? 1 : 0,
                reward.questId, reward.money, reward.xp));

            if (reward.granted)
                Notify(human, Acore::StringFormat("{} complete! {} reward granted. Use Leave Dungeon to return.",
                    dungeon.name, reward.firstOfDay ? "First-run-of-the-day" : "Dungeon"));
            else
                Notify(human, Acore::StringFormat("{} complete! Use Leave Dungeon to return.", dungeon.name));
        }

        LOG_INFO("module", "mod-complete-rdf: run {} completed {} ({} humans)",
            run.runId, dungeon.name, run.participants.size());
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Leaving

    void Mgr::Leave(Player* player)
    {
        GroupRun* run = FindRun(player);
        if (!run)
        {
            SendState(player);
            return;
        }

        switch (run->phase)
        {
            case Phase::Idle:
                SendState(player);
                return;
            case Phase::Filling:
            case Phase::Ready:
                CancelRun(*run, player->GetName() + " left the queue.");
                return;
            case Phase::Returning:
                return;
            default:
                break;
        }

        // If a non-leader leaves mid-run while other humans remain, only return that player & their alts.
        if (run->leaderGuid != player->GetGUID() && run->participants.size() > 1)
        {
            LeaveIndividual(player, *run);
            return;
        }

        // Leader (or the last remaining human) ends the run for everyone.
        Player* leader = FindLeaderOrFirstHuman(*run);
        bool const releasing = Cfg().releaseFillBots;
        if (leader)
        {
            for (Player* member : OnlineMembers(leader))
            {
                if (IsHumanPlayer(member) || member->GetMapId() != run->mapId)
                    continue;
                bool const isFill = std::any_of(run->fillBots.begin(), run->fillBots.end(),
                    [&](BotOwnership const& b) { return b.botGuid == member->GetGUID(); });
                if (releasing && isFill)
                    continue;
                member->TeleportTo(leader->GetMapId() == run->mapId ? run->participants[run->leaderGuid].returnMap : member->GetMapId(),
                    run->participants[run->leaderGuid].returnX,
                    run->participants[run->leaderGuid].returnY,
                    run->participants[run->leaderGuid].returnZ,
                    run->participants[run->leaderGuid].returnO);
            }
        }

        bool anyTeleporting = false;
        for (auto& [guid, part] : run->participants)
        {
            Player* human = ObjectAccessor::FindConnectedPlayer(guid);
            if (!human)
                continue;

            bool atEntrance = human->GetMapId() == run->mapId;
            if (!atEntrance)
                if (AreaTriggerTeleport const* exit = sObjectMgr->GetGoBackTrigger(run->mapId))
                    atEntrance = human->GetMapId() == exit->target_mapId &&
                        human->GetDistance(exit->target_X, exit->target_Y, exit->target_Z) <= ENTRANCE_RADIUS;

            if (atEntrance && human->TeleportTo(part.returnMap, part.returnX, part.returnY, part.returnZ, part.returnO))
            {
                part.returning = true;
                anyTeleporting = true;
            }
        }

        if (anyTeleporting)
        {
            SetPhase(*run, Phase::Returning);
            return;
        }

        FinishRun(*run);
    }

    void Mgr::LeaveIndividual(Player* player, GroupRun& run)
    {
        auto itr = run.participants.find(player->GetGUID());
        if (itr == run.participants.end())
            return;

        Participant const part = itr->second;
        bool atEntrance = player->GetMapId() == run.mapId;
        if (!atEntrance)
            if (AreaTriggerTeleport const* exit = sObjectMgr->GetGoBackTrigger(run.mapId))
                atEntrance = player->GetMapId() == exit->target_mapId &&
                    player->GetDistance(exit->target_X, exit->target_Y, exit->target_Z) <= ENTRANCE_RADIUS;

        if (Cfg().releaseFillBots)
            ReleaseFillBots(run, player->GetGUID());

        // Remove released bots owned by this player from run.fillBots.
        run.fillBots.erase(std::remove_if(run.fillBots.begin(), run.fillBots.end(),
            [&](BotOwnership const& b) { return b.ownerGuid == player->GetGUID() && b.isAlt; }),
            run.fillBots.end());

        run.participants.erase(itr);
        Session(player).activeRunId = 0;
        DeleteParticipantRow(player->GetGUID());

        if (atEntrance)
            player->TeleportTo(part.returnMap, part.returnX, part.returnY, part.returnZ, part.returnO);

        Notify(player, "You left the Complete RDF run.");
        SendState(player);
        SendParty(player);

        NotifyRun(run, player->GetName() + " left the dungeon run.");
        BroadcastState(run);
        if (Player* leader = FindLeaderOrFirstHuman(run))
            BroadcastParty(leader);
    }

    void Mgr::TickReturning(GroupRun& run)
    {
        bool allHome = true;
        for (auto const& [guid, part] : run.participants)
        {
            if (!part.returning)
                continue;
            Player* human = ObjectAccessor::FindConnectedPlayer(guid);
            if (!human)
                continue;
            if (!human->IsInWorld() || human->IsBeingTeleported() || human->GetMapId() == run.mapId)
            {
                allHome = false;
                break;
            }
        }

        if (allHome || run.phaseMs >= RETURN_TIMEOUT_MS)
            FinishRun(run);
    }

    void Mgr::CancelRun(GroupRun& run, std::string const& reason)
    {
        uint64 const runId = run.runId;
        Player* leader = ObjectAccessor::FindConnectedPlayer(run.leaderGuid);

        if (Cfg().releaseFillBots)
        {
            ReleaseFillBots(run);
            if (leader)
            {
                HumanSession& lSess = Session(leader);
                lSess.strayClasses.clear();
                lSess.strayAlts.clear();
                lSess.strayBaseline.clear();
                for (Player* m : OnlineMembers(leader))
                    lSess.strayBaseline.insert(m->GetGUID());
                lSess.strayMs = 0;

                for (FillSlot const& slot : run.fills)
                {
                    if (!slot.classId || !slot.guid.IsEmpty())
                        continue;
                    if (slot.altGuid.IsEmpty())
                        lSess.strayClasses.push_back(slot.classId);
                    else
                        lSess.strayAlts.push_back({ slot.ownerGuid, slot.altGuid });
                }
            }
        }

        std::vector<Player*> const humans = RunHumans(run);
        for (auto const& [guid, part] : run.participants)
        {
            auto sItr = _sessions.find(guid);
            if (sItr != _sessions.end() && sItr->second.activeRunId == runId)
                sItr->second.activeRunId = 0;
        }

        _runs.erase(runId);

        for (Player* human : humans)
        {
            Comms::SendError(human, reason);
            Notify(human, reason);
            SendState(human);
            SendParty(human);
        }
    }

    void Mgr::FinishRun(GroupRun& run)
    {
        uint64 const runId = run.runId;
        Player* leader = FindLeaderOrFirstHuman(run);

        if (leader)
        {
            if (Group* group = leader->GetGroup())
            {
                if (group->GetDungeonDifficulty() != run.prevDifficulty && leader->IsInWorld() &&
                    !leader->GetMap()->Instanceable())
                    group->SetDungeonDifficulty(run.prevDifficulty);
            }
            else if (leader->GetDungeonDifficulty() != run.prevDifficulty && !leader->GetMap()->Instanceable())
            {
                leader->SetDungeonDifficulty(run.prevDifficulty);
            }
        }

        if (Cfg().releaseFillBots)
            ReleaseFillBots(run);

        Scaling::Instance().UnregisterInstance(run.mapId, run.instanceId);
        DeleteRunRows(runId);

        std::vector<Player*> const humans = RunHumans(run);
        for (auto const& [guid, part] : run.participants)
        {
            auto sItr = _sessions.find(guid);
            if (sItr != _sessions.end() && sItr->second.activeRunId == runId)
                sItr->second.activeRunId = 0;
        }

        _runs.erase(runId);

        for (Player* human : humans)
        {
            SendState(human);
            SendParty(human);
        }
    }

    void Mgr::ReleaseFillBots(GroupRun const& run, ObjectGuid onlyOwner)
    {
        Player* groupRef = FindLeaderOrFirstHuman(run);
        std::vector<BotOwnership> subset;
        for (BotOwnership const& b : run.fillBots)
        {
            if (!onlyOwner.IsEmpty() && (!b.isAlt || b.ownerGuid != onlyOwner))
                continue;
            subset.push_back(b);
        }
        ReleaseBotList(groupRef, subset);
    }

    void Mgr::ReleaseBotList(Player* groupRef, std::vector<BotOwnership> const& bots)
    {
        for (BotOwnership const& b : bots)
        {
            if (groupRef)
                if (Group* group = groupRef->GetGroup())
                    if (group->IsMember(b.botGuid))
                        group->RemoveMember(b.botGuid);

            Player* owner = b.ownerGuid.IsEmpty() ? groupRef : ObjectAccessor::FindConnectedPlayer(b.ownerGuid);
            PlayerbotMgr* mgr = owner ? GET_PLAYERBOT_MGR(owner) : nullptr;
            if (!mgr && groupRef)
                mgr = GET_PLAYERBOT_MGR(groupRef);

            if (mgr && mgr->GetPlayerBot(b.botGuid))
                mgr->LogoutPlayerBot(b.botGuid);
        }
    }

    void Mgr::ReleaseStrays(Player* player, HumanSession& session, uint32 elapsed)
    {
        session.strayMs += elapsed;
        if (session.strayMs >= Cfg().fillTimeoutSec * IN_MILLISECONDS)
        {
            session.strayClasses.clear();
            session.strayAlts.clear();
            session.strayBaseline.clear();
            return;
        }

        std::vector<BotOwnership> strayBots;
        for (Player* member : OnlineMembers(player))
        {
            if (session.strayBaseline.count(member->GetGUID()) || !member->IsInWorld() || !GET_PLAYERBOT_AI(member))
                continue;

            auto altItr = std::find_if(session.strayAlts.begin(), session.strayAlts.end(),
                [&](StrayBotTrack const& t) { return t.altGuid == member->GetGUID(); });
            if (altItr != session.strayAlts.end())
            {
                session.strayBaseline.insert(member->GetGUID());
                strayBots.push_back({ member->GetGUID(), altItr->ownerGuid, true });
                session.strayAlts.erase(altItr);
                continue;
            }

            if (!sRandomPlayerbotMgr.IsAddclassBot(member))
                continue;

            auto const itr = std::find(session.strayClasses.begin(), session.strayClasses.end(), member->getClass());
            if (itr == session.strayClasses.end())
                continue;

            session.strayClasses.erase(itr);
            session.strayBaseline.insert(member->GetGUID());
            strayBots.push_back({ member->GetGUID(), player->GetGUID(), false });
        }

        if (!strayBots.empty())
            ReleaseBotList(player, strayBots);
    }

    void Mgr::SetPhase(GroupRun& run, Phase phase)
    {
        run.phase = phase;
        run.phaseMs = 0;
        BroadcastState(run);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Roles, fills, tiers, commands

    bool Mgr::SetRole(Player* player, ObjectGuid member, uint8 role, std::string& error)
    {
        if (FindRun(player))
        {
            error = "Roles are locked while you are queued or in a dungeon.";
            return false;
        }

        if (role != ROLE_AUTO && role != ROLE_TANK && role != ROLE_HEAL && role != ROLE_DPS)
        {
            error = "Unknown role.";
            return false;
        }

        Player* target = ObjectAccessor::FindConnectedPlayer(member);
        if (!target || (target != player && (!player->GetGroup() || !player->GetGroup()->IsMember(member))))
        {
            error = "That character is not in your party.";
            return false;
        }

        // In co-op, a player can always change their own role; only the leader can change other humans or bots.
        if (target != player && !IsGroupLeaderOrSolo(player))
        {
            error = "Only the party leader can change other members' roles.";
            return false;
        }

        if (role != ROLE_AUTO && !(AllowedRoles(player, target) & role))
        {
            error = target->GetName() + " can't play " + RoleName(role) + ".";
            return false;
        }

        PartySetup& setup = Setup(player);
        if (role == ROLE_AUTO)
            setup.roleChoice.erase(member);
        else
            setup.roleChoice[member] = role;

        BroadcastParty(player);
        return true;
    }

    std::vector<AltInfo> const& Mgr::Alts(Player* player, HumanSession& session, bool refresh)
    {
        constexpr uint32 MAX_AGE_MS = 15000;
        if (refresh || !session.altsLoaded || GetMSTimeDiffToNow(session.altsLoadedAt) > MAX_AGE_MS)
        {
            session.alts = ListAlts(player);
            session.altsLoadedAt = getMSTime();
            session.altsLoaded = true;
        }
        return session.alts;
    }

    AltInfo const* Mgr::FindAlt(HumanSession const& session, ObjectGuid guid) const
    {
        for (AltInfo const& alt : session.alts)
            if (alt.guid == guid)
                return &alt;
        return nullptr;
    }

    FillNeed Mgr::CurrentNeed(Player* player, PartySetup& setup, GroupRun const* run)
    {
        std::vector<RoleCandidate> candidates = BuildCandidates(player, setup, run);
        FillNeed need;
        std::string error;
        SolveComposition(candidates, need, error);
        return need;
    }

    bool Mgr::SetFill(Player* player, uint8 role, ObjectGuid oldAlt, ObjectGuid newAlt, std::string& error)
    {
        if (FindRun(player))
        {
            error = "The party is locked while you are queued or in a dungeon.";
            return false;
        }

        if (!Cfg().coopAllowMemberAlts && !IsGroupLeaderOrSolo(player))
        {
            error = "Only the party leader can slot alts on this server.";
            return false;
        }

        if (role != ROLE_TANK && role != ROLE_HEAL && role != ROLE_DPS)
        {
            error = "Unknown role.";
            return false;
        }

        PartySetup& setup = Setup(player);
        PruneSetup(player, setup);

        if (!oldAlt.IsEmpty())
        {
            auto oldItr = std::find_if(setup.altPicks.begin(), setup.altPicks.end(),
                [&](AltPick const& p) { return p.altGuid == oldAlt; });
            if (oldItr != setup.altPicks.end())
            {
                if (oldItr->ownerGuid != player->GetGUID() && !IsGroupLeaderOrSolo(player))
                {
                    error = "Only " + oldItr->ownerName + " or the party leader can remove that alt.";
                    return false;
                }
                setup.altPicks.erase(oldItr);
            }
        }

        if (newAlt.IsEmpty())
        {
            BroadcastParty(player);
            return true;
        }

        HumanSession& sess = Session(player);
        Alts(player, sess, true);
        AltInfo const* alt = FindAlt(sess, newAlt);
        if (!alt)
        {
            error = "That character is online or not on your account.";
            return false;
        }

        if (!(alt->roles & role))
        {
            error = alt->name + "'s active spec doesn't support " + RoleName(role) + ".";
            return false;
        }

        setup.altPicks.erase(std::remove_if(setup.altPicks.begin(), setup.altPicks.end(),
            [&](AltPick const& p) { return p.altGuid == newAlt; }),
            setup.altPicks.end());

        FillNeed const need = CurrentNeed(player, setup, nullptr);
        uint8 const open = role == ROLE_TANK ? need.tanks : role == ROLE_HEAL ? need.healers : need.dps;
        uint8 taken = 0;
        for (AltPick const& pick : setup.altPicks)
            if (pick.role == role)
                ++taken;

        if (taken >= open)
        {
            error = std::string("No open ") + RoleName(role) + " slot left to fill.";
            return false;
        }

        AltPick pick;
        pick.ownerGuid = player->GetGUID();
        pick.ownerName = player->GetName();
        pick.altGuid = alt->guid;
        pick.altName = alt->name;
        pick.classId = alt->classId;
        pick.level = alt->level;
        pick.specTab = alt->specTab;
        pick.role = role;
        setup.altPicks.push_back(std::move(pick));

        BroadcastParty(player);
        return true;
    }

    bool Mgr::SetTier(Player* player, uint8 tier, std::string& error)
    {
        if (FindRun(player))
        {
            error = "Difficulty tier is locked while queued or in a dungeon.";
            return false;
        }

        if (!IsGroupLeaderOrSolo(player))
        {
            error = "Only the party leader can change the difficulty tier.";
            return false;
        }

        if (tier > MAX_DIFFICULTY_TIER)
        {
            error = "Unknown difficulty tier.";
            return false;
        }

        Setup(player).difficultyTier = tier;
        for (Player* human : OnlineHumans(player))
            SendState(human);
        return true;
    }

    uint8 Mgr::CurrentTier(Player* player) const
    {
        if (!player)
            return 0;
        if (GroupRun const* run = FindRun(player))
            return run->difficultyTier;
        uint64 const key = SetupKey(player);
        auto const itr = _setups.find(key);
        return itr != _setups.end() ? itr->second.difficultyTier : 0;
    }

    void Mgr::StartDungeonClear(Player* player)
    {
        GroupRun const* run = FindRun(player);
        if (!run || (run->phase != Phase::InRun && run->phase != Phase::Complete))
        {
            Comms::SendError(player, "You are not in a dungeon run.");
            return;
        }

        if (Cfg().coopLeaderOnlyDungeonClear && run->leaderGuid != player->GetGUID())
        {
            Comms::SendError(player, "Only the party leader can start Dungeon Clear in co-op.");
            return;
        }

        auto itr = run->participants.find(player->GetGUID());
        if (itr != run->participants.end() && itr->second.outside)
        {
            Comms::SendError(player, "Go back inside the dungeon first.");
            return;
        }

        if (!ChatHandler(player->GetSession()).ParseCommands(".dc on"))
            Comms::SendError(player, "mod-dungeon-clear is not installed.");
    }

    std::string Mgr::Describe(Player* player)
    {
        GroupRun const* run = FindRun(player);
        if (!run || run->phase == Phase::Idle)
            return Acore::StringFormat("Not queued. Difficulty tier: {} ({}).",
                Setup(player).difficultyTier, Cfg().GetTier(Setup(player).difficultyTier).name);

        DungeonInfo const* dungeon = Catalog::Instance().Find(run->dungeonId);
        std::string const name = dungeon ? dungeon->name + (dungeon->heroic ? " (Heroic)" : "") : "";
        std::string const tierName = Cfg().GetTier(run->difficultyTier).name;

        switch (run->phase)
        {
            case Phase::Filling:
                return Acore::StringFormat("Adding bots for {} [{}]...", name, tierName);
            case Phase::Ready:
            {
                uint32 ready = 0;
                for (auto const& [guid, p] : run->participants)
                    if (p.accepted)
                        ++ready;
                return Acore::StringFormat("{} [{}] is ready ({}/{} accepted). Type .rdf enter to go in.",
                    name, tierName, ready, run->participants.size());
            }
            case Phase::Entering:
                return "Entering " + name + ".";
            case Phase::InRun:
            case Phase::Complete:
            {
                auto itr = run->participants.find(player->GetGUID());
                if (itr != run->participants.end() && itr->second.outside)
                    return "Outside " + name + ", your party is waiting inside. Walk back in or type .rdf leave.";
                if (run->phase == Phase::Complete)
                    return name + " complete. Type .rdf leave to go back.";
                return Acore::StringFormat("In {} [{}].", name, tierName);
            }
            case Phase::Returning:
                return "Returning from " + name + ".";
            default:
                return "";
        }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Ticking, login, persistence

    void Mgr::Update(uint32 diff)
    {
        _updateTimer += diff;
        if (_updateTimer < UPDATE_INTERVAL_MS)
            return;

        uint32 const elapsed = _updateTimer;
        _updateTimer = 0;

        ProcessCompletions();

        for (auto& [guid, sess] : _sessions)
        {
            if (sess.strayClasses.empty() && sess.strayAlts.empty())
                continue;
            if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
                if (player->IsInWorld())
                    ReleaseStrays(player, sess, elapsed);
        }

        // Snapshot runIds because callbacks may erase runs from `_runs`.
        std::vector<uint64> runIds;
        runIds.reserve(_runs.size());
        for (auto const& [id, run] : _runs)
            runIds.push_back(id);

        for (uint64 const id : runIds)
        {
            GroupRun* run = FindRunById(id);
            if (!run)
                continue;

            run->phaseMs += elapsed;
            switch (run->phase)
            {
                case Phase::Filling:
                    TickFilling(*run);
                    break;
                case Phase::Ready:
                    if (Cfg().readyTimeoutSec && run->phaseMs >= Cfg().readyTimeoutSec * IN_MILLISECONDS)
                        CancelRun(*run, "The dungeon invitation expired.");
                    break;
                case Phase::Entering:
                    TickEntering(*run);
                    break;
                case Phase::InRun:
                case Phase::Complete:
                    TickInRun(*run);
                    break;
                case Phase::Returning:
                    TickReturning(*run);
                    break;
                default:
                    break;
            }
        }
    }

    void Mgr::OnPartyChanged(Player* player)
    {
        if (!player || player->GetSession()->IsHeadless())
            return;

        if (!FindRun(player))
        {
            SendDungeonList(player);
            SendParty(player);
            SendState(player);
        }
    }

    void Mgr::OnLogin(Player* player)
    {
        QueryResult result = CharacterDatabase.Query(
            "SELECT run_id, is_leader, dungeon_id, random_queue, difficulty_tier, map_id, instance_id, "
            "return_map, return_x, return_y, return_z, return_o, prev_difficulty, completed, fill_bots "
            "FROM complete_rdf_run WHERE guid = {}",
            player->GetGUID().GetCounter());
        if (!result)
            return;

        Field* fields = result->Fetch();
        uint64 const runId = fields[0].Get<uint64>();
        bool const isLeader = fields[1].Get<uint8>() != 0;
        uint32 const dungeonId = fields[2].Get<uint32>();
        bool const randomQueue = fields[3].Get<uint8>() != 0;
        uint8 const tier = fields[4].Get<uint8>();
        uint32 const mapId = fields[5].Get<uint16>();
        uint32 const instanceId = fields[6].Get<uint32>();
        uint32 const returnMap = fields[7].Get<uint16>();
        float const returnX = fields[8].Get<float>();
        float const returnY = fields[9].Get<float>();
        float const returnZ = fields[10].Get<float>();
        float const returnO = fields[11].Get<float>();
        Difficulty const prevDifficulty = Difficulty(fields[12].Get<uint8>());
        bool const completed = fields[13].Get<uint8>() != 0;
        std::vector<BotOwnership> const fillBots = ParseOwnedBots(fields[14].Get<std::string>());

        if (player->GetMapId() == mapId && Catalog::Instance().Find(dungeonId))
        {
            uint64 const activeKey = runId ? runId : _nextRunId++;
            if (runId >= _nextRunId)
                _nextRunId = runId + 1;

            GroupRun* existing = FindRunById(activeKey);
            if (!existing)
            {
                GroupRun run;
                run.runId = activeKey;
                run.phase = completed ? Phase::Complete : Phase::InRun;
                run.leaderGuid = isLeader ? player->GetGUID() : ObjectGuid::Empty;
                run.groupLowGuid = player->GetGroup() ? player->GetGroup()->GetGUID().GetCounter() : 0;
                run.dungeonId = dungeonId;
                run.randomQueue = randomQueue;
                run.difficultyTier = tier;
                run.mapId = mapId;
                run.instanceId = player->GetInstanceId();
                run.prevDifficulty = prevDifficulty;
                run.fillBots = fillBots;
                run.botsSent = true;
                run.wingAttempts = 2;
                existing = &(_runs[activeKey] = std::move(run));
            }
            else if (isLeader || existing->leaderGuid.IsEmpty())
            {
                existing->leaderGuid = player->GetGUID();
            }

            Participant part;
            part.guid = player->GetGUID();
            part.isLeader = isLeader;
            part.accepted = true;
            part.returnMap = returnMap;
            part.returnX = returnX;
            part.returnY = returnY;
            part.returnZ = returnZ;
            part.returnO = returnO;
            part.outside = false;
            existing->participants[player->GetGUID()] = part;

            Session(player).activeRunId = existing->runId;
            Scaling::Instance().RegisterInstance(existing->mapId, existing->instanceId,
                uint8(existing->participants.size()), existing->difficultyTier);
            SaveParticipant(*existing, part);
            Notify(player, Describe(player));
            return;
        }

        // The run ended while this player was offline: tidy up their row & bots if solo/leader.
        DeleteParticipantRow(player->GetGUID());
        if (!runId || !FindRunById(runId))
        {
            if (Group* group = player->GetGroup())
                if (group->GetDungeonDifficulty() != prevDifficulty && !player->GetMap()->Instanceable())
                    group->SetDungeonDifficulty(prevDifficulty);
            if (Cfg().releaseFillBots && isLeader && !fillBots.empty())
                ReleaseBotList(player, fillBots);
        }
    }

    void Mgr::OnLogout(Player* player)
    {
        auto sItr = _sessions.find(player->GetGUID());
        if (sItr == _sessions.end())
            return;

        uint64 const runId = sItr->second.activeRunId;
        _sessions.erase(sItr);

        GroupRun* run = FindRunById(runId);
        if (!run)
            return;

        if (run->phase == Phase::Filling || run->phase == Phase::Ready)
        {
            CancelRun(*run, player->GetName() + " logged out.");
            return;
        }

        // InRun / Complete persists in DB, so only erase the in-memory run if no human remains online.
        if (RunHumans(*run).empty())
            _runs.erase(runId);
    }

    void Mgr::SaveParticipant(GroupRun const& run, Participant const& part)
    {
        std::string const ownedBots = JoinOwnedBots(run.fillBots);
        std::string const ownedAlts = JoinOwnedAlts(run.fillBots, part.guid);

        CharacterDatabase.Execute(
            "REPLACE INTO complete_rdf_run (guid, run_id, is_leader, dungeon_id, random_queue, difficulty_tier, "
            "map_id, instance_id, return_map, return_x, return_y, return_z, return_o, prev_difficulty, completed, "
            "fill_bots, owned_alts) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, '{}', '{}')",
            part.guid.GetCounter(), run.runId, part.isLeader ? 1 : 0, run.dungeonId, run.randomQueue ? 1 : 0,
            run.difficultyTier, run.mapId, run.instanceId, part.returnMap, part.returnX, part.returnY,
            part.returnZ, part.returnO, uint32(run.prevDifficulty),
            run.phase == Phase::Complete ? 1 : 0, ownedBots, ownedAlts);
    }

    void Mgr::SaveRun(GroupRun const& run)
    {
        for (auto const& [guid, part] : run.participants)
            SaveParticipant(run, part);
    }

    void Mgr::DeleteRunRows(uint64 runId)
    {
        CharacterDatabase.Execute("DELETE FROM complete_rdf_run WHERE run_id = {}", runId);
    }

    void Mgr::DeleteParticipantRow(ObjectGuid guid)
    {
        CharacterDatabase.Execute("DELETE FROM complete_rdf_run WHERE guid = {}", guid.GetCounter());
    }
}
