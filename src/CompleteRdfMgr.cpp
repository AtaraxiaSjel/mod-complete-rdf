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
#include "PlayerbotMgr.h"
#include "Playerbots.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "CompleteRdfCatalog.h"
#include "CompleteRdfComms.h"
#include "CompleteRdfConfig.h"
#include "CompleteRdfProgression.h"
#include "CompleteRdfRewards.h"
#include "StringConvert.h"
#include "StringFormat.h"
#include "Timer.h"
#include "Tokenize.h"
#include <algorithm>

namespace CompleteRdf
{
    namespace
    {
        constexpr uint32 UPDATE_INTERVAL_MS = 250;
        constexpr uint32 TELEPORT_GRACE_MS = 10000;     // player still not on the dungeon map after this = teleport refused
        constexpr uint32 BOT_ARRIVAL_MS = 30000;        // stop waiting for stragglers and start the run
        constexpr uint32 BOT_RESEND_MS = 10000;
        constexpr uint32 RETURN_TIMEOUT_MS = 30000;
        constexpr uint32 WING_FIRST_MS = 3000;          // give the bots' dungeon-clear strategies time to install
        constexpr uint32 WING_RETRY_MS = 12000;
        constexpr float ENTRANCE_RADIUS = 200.0f;       // Leave from outside sends you home only near the portal

        std::vector<Player*> OnlineMembers(Player* player)
        {
            std::vector<Player*> members{ player };
            if (Group* group = player->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Player* member = ref->GetSource())
                        if (member != player)
                            members.push_back(member);
            return members;
        }

        uint32 OfflineMemberCount(Player* player)
        {
            Group* group = player->GetGroup();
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
            return player->IsInWorld() && !player->IsBeingTeleported() && player->GetMapId() == mapId &&
                   (!instanceId || player->GetInstanceId() == instanceId);
        }

        std::string JoinGuids(std::vector<ObjectGuid> const& guids)
        {
            std::string out;
            for (ObjectGuid const& guid : guids)
            {
                if (!out.empty())
                    out.push_back(',');
                out += std::to_string(guid.GetCounter());
            }
            return out;
        }

        std::vector<ObjectGuid> ParseGuids(std::string const& text)
        {
            std::vector<ObjectGuid> guids;
            for (std::string_view token : Acore::Tokenize(text, ',', false))
                if (Optional<uint32> counter = Acore::StringTo<uint32>(token))
                    guids.push_back(ObjectGuid::Create<HighGuid::Player>(*counter));
            return guids;
        }

        void Notify(Player* player, std::string const& text)
        {
            ChatHandler(player->GetSession()).PSendSysMessage("|cff66ccff[Dungeon Finder]|r {}", text);
        }
    }

    Mgr& Mgr::Instance()
    {
        static Mgr instance;
        return instance;
    }

    PlayerState& Mgr::State(Player* player)
    {
        return _states[player->GetGUID()];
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
            Alts(player, State(player), true);
            SendDungeonList(player);
            SendParty(player);
            SendState(player);
        }
        else if (command == "LIST")
            SendDungeonList(player);
        else if (command == "PARTY")
            SendParty(player);
        else if (command == "ROLE")
        {
            uint32 const counter = fields.size() > 0 ? Acore::StringTo<uint32>(fields[0]).value_or(0) : 0;
            uint8 const role = fields.size() > 1 ? Acore::StringTo<uint8>(fields[1]).value_or(ROLE_AUTO) : ROLE_AUTO;
            ObjectGuid const member = counter ? ObjectGuid::Create<HighGuid::Player>(counter) : player->GetGUID();
            if (!SetRole(player, member, role, error))
                Comms::SendError(player, error);
            SendParty(player);
        }
        else if (command == "FILL")
        {
            // FILL:<role>,<old alt guid or 0>,<new alt guid or 0 for the addclass pool>
            uint8 const role = fields.size() > 0 ? Acore::StringTo<uint8>(fields[0]).value_or(0) : 0;
            uint32 const oldCounter = fields.size() > 1 ? Acore::StringTo<uint32>(fields[1]).value_or(0) : 0;
            uint32 const newCounter = fields.size() > 2 ? Acore::StringTo<uint32>(fields[2]).value_or(0) : 0;
            ObjectGuid const oldAlt = oldCounter ? ObjectGuid::Create<HighGuid::Player>(oldCounter) : ObjectGuid::Empty;
            ObjectGuid const newAlt = newCounter ? ObjectGuid::Create<HighGuid::Player>(newCounter) : ObjectGuid::Empty;
            if (!SetFill(player, role, oldAlt, newAlt, error))
                Comms::SendError(player, error);
            SendParty(player);
        }
        else if (command == "QSELB")
            State(player).selection.clear();
        else if (command == "QSEL")
        {
            // A long selection doesn't fit one addon message, so it arrives in chunks: QSEL:<id;id;...>
            std::vector<uint32>& selection = State(player).selection;
            for (std::string_view token : Acore::Tokenize(payload, ';', false))
                if (Optional<uint32> id = Acore::StringTo<uint32>(token))
                    if (selection.size() < 512)
                        selection.push_back(*id);
        }
        else if (command == "QUEUE")
        {
            // QUEUE:<0 specific|1 random>,<heroic 0|1>,<expansion mask>[,<id;id;...>]; without ids the QSEL
            // selection is used.
            bool const randomQueue = fields.size() > 0 && fields[0] == "1";
            bool const heroic = fields.size() > 1 && fields[1] == "1";
            uint8 const expansionMask = fields.size() > 2 ? Acore::StringTo<uint8>(fields[2]).value_or(7) : 7;
            std::vector<uint32> ids;
            if (fields.size() > 3)
                for (std::string_view token : Acore::Tokenize(fields[3], ';', false))
                    if (Optional<uint32> id = Acore::StringTo<uint32>(token))
                        ids.push_back(*id);
            if (ids.empty())
                ids.swap(State(player).selection);
            State(player).selection.clear();

            if (!Queue(player, randomQueue, heroic, expansionMask, ids, error))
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

    void Mgr::SendDungeonList(Player* player)
    {
        std::vector<std::pair<DungeonInfo const*, uint32>> const dungeons = Catalog::Instance().Evaluate(player);

        std::vector<std::string> entries;
        entries.reserve(dungeons.size());
        for (auto const& [dungeon, lock] : dungeons)
        {
            // Never offer what the account can't load at all.
            if (lock == lfg::LFG_LOCKSTATUS_INSUFFICIENT_EXPANSION)
                continue;

            entries.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{}", dungeon->id, dungeon->minLevel,
                dungeon->maxLevel, dungeon->targetLevel, dungeon->expansion, dungeon->heroic ? 1 : 0, lock,
                dungeon->name));
        }

        Comms::Send(player, "DUNGB", Acore::StringFormat("{},{}", entries.size(), IsProgressionModuleActive() ? 1 : 0));
        Comms::SendList(player, "DUNG", entries);
        Comms::Send(player, "DUNGE");
    }

    std::vector<RoleCandidate> Mgr::BuildCandidates(Player* player, PlayerState const& state)
    {
        std::vector<RoleCandidate> candidates;
        for (Player* member : OnlineMembers(player))
        {
            RoleCandidate candidate;
            candidate.guid = member->GetGUID();
            candidate.name = member->GetName();
            candidate.allowed = AllowedRoles(player, member);
            candidate.preferred = AutoRole(member);
            if (!(candidate.allowed & candidate.preferred))
                candidate.preferred = (candidate.allowed & ROLE_DPS) ? ROLE_DPS : candidate.allowed;

            auto const choice = state.roleChoice.find(member->GetGUID());
            if (choice != state.roleChoice.end())
                candidate.chosen = choice->second;

            // A run in progress keeps the roles it was formed with.
            auto const assigned = state.run.roles.find(member->GetGUID());
            if (state.run.phase != Phase::Idle && assigned != state.run.roles.end())
                candidate.chosen = assigned->second;

            candidates.push_back(std::move(candidate));
        }
        return candidates;
    }

    void Mgr::SendParty(Player* player)
    {
        PlayerState& state = State(player);
        std::vector<RoleCandidate> candidates = BuildCandidates(player, state);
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

        // The player's offline characters, for the auto-fill slots: guid,class,level,specTab,roles,name
        std::vector<std::string> altEntries;
        std::vector<std::string> fillEntries;
        if (state.run.phase == Phase::Idle)
        {
            std::vector<AltInfo> const& alts = Alts(player, state, false);
            for (AltInfo const& alt : alts)
                altEntries.push_back(Acore::StringFormat("{},{},{},{},{},{}", alt.guid.GetCounter(), alt.classId,
                    alt.level, alt.specTab, alt.roles, alt.name));

            // Drop choices for alts that logged in or vanished since they were picked.
            for (auto itr = state.altChoice.begin(); itr != state.altChoice.end();)
            {
                if (FindAlt(state, itr->first))
                {
                    fillEntries.push_back(Acore::StringFormat("{},{}", itr->first.GetCounter(), itr->second));
                    ++itr;
                }
                else
                    itr = state.altChoice.erase(itr);
            }
        }

        Comms::Send(player, "PARTYB");
        Comms::SendList(player, "PARTY", entries);
        Comms::SendList(player, "ALT", altEntries);
        Comms::Send(player, "FILLS", [&]
        {
            std::string joined;
            for (std::string const& entry : fillEntries)
                joined += (joined.empty() ? "" : ";") + entry;
            return joined;
        }());
        // need tanks,healers,dps,offline members,error
        Comms::Send(player, "PARTYE", Acore::StringFormat("{},{},{},{},{}", need.tanks, need.healers, need.dps,
            OfflineMemberCount(player), solved ? "" : error));
    }

    void Mgr::SendState(Player* player)
    {
        PlayerState& state = State(player);
        Run const& run = state.run;
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);

        uint32 filled = 0;
        for (FillSlot const& slot : run.fills)
            if (slot.applied)
                ++filled;

        // phase,dungeonId,filled,toFill,random,heroic,hasWing,outside,name
        Comms::Send(player, "STATE", Acore::StringFormat("{},{},{},{},{},{},{},{},{}", uint32(run.phase), run.dungeonId,
            filled, run.fills.size(), run.randomQueue ? 1 : 0, dungeon && dungeon->heroic ? 1 : 0,
            dungeon && !dungeon->dcWing.empty() ? 1 : 0, run.outside ? 1 : 0, dungeon ? dungeon->name : ""));
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Queue

    bool Mgr::ValidateOutside(Player* player, std::string& error)
    {
        if (!player->IsInWorld() || player->IsBeingTeleported())
            error = "You are between zones.";
        else if (!player->IsAlive())
            error = "You can't queue while dead.";
        else if (player->IsInCombat())
            error = "You can't queue while in combat.";
        else if (player->IsInFlight())
            error = "You can't queue while flying.";
        else if (player->GetMap()->Instanceable())
            error = "Leave your current instance first.";
        return error.empty();
    }

    bool Mgr::ValidateParty(Player* player, std::string& error)
    {
        if (Group* group = player->GetGroup())
        {
            if (group->isRaidGroup())
                error = "Complete RDF needs a party, not a raid.";
            else if (group->isLFGGroup() || group->isBGGroup() || group->isBFGroup())
                error = "Leave your Dungeon Finder or battleground group first.";
            else if (!group->IsLeader(player->GetGUID()))
                error = "You need to be the party leader.";
            else if (uint32 offline = OfflineMemberCount(player))
                error = Acore::StringFormat("{} party member(s) are offline - remove them from the party first.", offline);
        }

        if (error.empty())
            for (Player* member : OnlineMembers(player))
                if (member != player && KindOf(player, member) == KIND_OTHER)
                    error = member->GetName() + " is a real player; Complete RDF only groups you with bots.";

        return error.empty();
    }

    bool Mgr::Queue(Player* player, bool randomQueue, bool heroic, uint8 expansionMask, std::vector<uint32> const& ids,
                    std::string& error)
    {
        PlayerState& state = State(player);
        if (state.run.phase != Phase::Idle)
        {
            error = "You are already queued or in a dungeon.";
            return false;
        }

        if (!ValidateOutside(player, error) || !ValidateParty(player, error))
            return false;

        if (!GET_PLAYERBOT_MGR(player))
        {
            error = "Playerbots is not active for your character.";
            return false;
        }

        std::vector<RoleCandidate> candidates = BuildCandidates(player, state);
        FillNeed need;
        if (!SolveComposition(candidates, need, error))
            return false;

        std::set<uint32> const wanted(ids.begin(), ids.end());
        std::vector<DungeonInfo const*> pool;
        for (auto const& [dungeon, lock] : Catalog::Instance().Evaluate(player))
        {
            if (lock != LOCK_NONE || dungeon->heroic != heroic || !(expansionMask & (1 << dungeon->expansion)))
                continue;
            if (!randomQueue && !wanted.count(dungeon->id))
                continue;
            pool.push_back(dungeon);
        }

        if (pool.empty())
        {
            error = randomQueue ? "No dungeon you can enter matches your filters." :
                                  "None of the selected dungeons is available to you.";
            return false;
        }

        DungeonInfo const* dungeon = pool[urand(0, uint32(pool.size()) - 1)];

        Run run;
        run.dungeonId = dungeon->id;
        run.randomQueue = randomQueue;
        run.mapId = dungeon->mapId;
        for (RoleCandidate const& candidate : candidates)
            run.roles[candidate.guid] = candidate.assigned;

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
                slot.classOrder = FillClassOrder(role, partyClasses, player->GetLevel());
                if (!slot.classOrder.empty())
                    partyClasses.insert(slot.classOrder.front());
                run.fills.push_back(std::move(slot));
            }
        };
        // Tank and healer first: they have the fewest classes to draw from.
        addSlots(ROLE_TANK, need.tanks);
        addSlots(ROLE_HEAL, need.healers);
        addSlots(ROLE_DPS, need.dps);

        // Slots the player gave to one of their own characters.
        Alts(player, state, true);
        std::set<ObjectGuid> usedAlts;
        for (FillSlot& slot : run.fills)
        {
            for (auto const& [altGuid, altRole] : state.altChoice)
            {
                AltInfo const* alt = FindAlt(state, altGuid);
                if (altRole != slot.role || usedAlts.count(altGuid) || !alt || !(alt->roles & slot.role))
                    continue;

                slot.altGuid = altGuid;
                slot.altName = alt->name;
                usedAlts.insert(altGuid);
                break;
            }
        }

        state.run = std::move(run);

        for (FillSlot& slot : state.run.fills)
        {
            if (!RequestFill(player, slot))
            {
                Cancel(player, state, std::string("No free ") + RoleName(slot.role) +
                    " character in the addclass pool for your faction (Playerbots.AddClassAccountPoolSize).");
                return true;
            }
        }

        LOG_INFO("module", "mod-complete-rdf: {} queued for {} ({} bots to fill)", player->GetName(), dungeon->name,
            state.run.fills.size());

        if (state.run.fills.empty())
        {
            if (!MakeReady(player, state, error))
            {
                Cancel(player, state, error);
                return true;
            }
        }
        else
        {
            SetPhase(player, state.run, Phase::Filling);
            Notify(player, Acore::StringFormat("Queued for {}. Adding {} bot(s) to your party...", dungeon->name,
                state.run.fills.size()));
        }

        return true;
    }

    bool Mgr::RequestFill(Player* player, FillSlot& slot)
    {
        PlayerbotMgr* mgr = GET_PLAYERBOT_MGR(player);
        if (!mgr)
            return false;

        if (!slot.altGuid.IsEmpty())
        {
            std::string args = "add " + slot.altName;
            std::vector<std::string> const messages = mgr->HandlePlayerbotCommand(args.data(), player);
            // Each result reads "add: <name> - <outcome>".
            for (std::string const& message : messages)
            {
                if (message.size() >= 5 && message.compare(message.size() - 5, 5, " - ok") == 0)
                {
                    if (AltInfo const* alt = FindAlt(State(player), slot.altGuid))
                        slot.classId = alt->classId;
                    return true;
                }
            }

            for (std::string const& message : messages)
                LOG_DEBUG("module", "mod-complete-rdf: add {} for {}: {}", slot.altName, player->GetName(), message);
            Notify(player, Acore::StringFormat("Couldn't log in {} - using an addclass bot for that slot instead.",
                slot.altName));
            slot.altGuid.Clear();
            slot.altName.clear();
        }

        while (slot.nextClass < slot.classOrder.size())
        {
            uint8 const classId = slot.classOrder[slot.nextClass++];
            std::string const token = ClassToken(classId);
            // HandlePlayerbotCommand tokenizes its argument in place.
            std::string args = "addclass " + token;
            std::vector<std::string> const messages = mgr->HandlePlayerbotCommand(args.data(), player);

            if (std::find(messages.begin(), messages.end(), "Add class " + token) != messages.end())
            {
                slot.classId = classId;
                return true;
            }

            for (std::string const& message : messages)
                LOG_DEBUG("module", "mod-complete-rdf: addclass {} for {}: {}", token, player->GetName(), message);
        }

        return false;
    }

    void Mgr::TickFilling(Player* player, PlayerState& state)
    {
        Run& run = state.run;

        // Match bots that joined since the queue to the slots that asked for their class.
        for (Player* member : OnlineMembers(player))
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
            run.fillBots.push_back(member->GetGUID());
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

            std::string error;
            if (!ApplyBotRole(player, bot, slot.role, slot.altGuid.IsEmpty() ? SpecFix::Respec : SpecFix::Trust, error))
            {
                Cancel(player, state, error);
                return;
            }

            slot.applied = true;
            run.roles[slot.guid] = slot.role;
            Notify(player, Acore::StringFormat("{} joins as {}.", bot->GetName(), RoleName(slot.role)));
            SendState(player);
            SendParty(player);
        }

        if (allApplied)
        {
            std::string error;
            if (!MakeReady(player, state, error))
                Cancel(player, state, error);
            return;
        }

        if (run.phaseMs >= Cfg().fillTimeoutSec * IN_MILLISECONDS)
            Cancel(player, state, "Timed out waiting for bots to join.");
    }

    bool Mgr::MakeReady(Player* player, PlayerState& state, std::string& error)
    {
        Run& run = state.run;

        // Bots that were already in the party: alts are never respecced, pool bots are.
        for (Player* member : OnlineMembers(player))
        {
            if (member == player || std::find(run.fillBots.begin(), run.fillBots.end(), member->GetGUID()) != run.fillBots.end())
                continue;

            auto const role = run.roles.find(member->GetGUID());
            if (role == run.roles.end())
                continue;

            if (!ApplyBotRole(player, member, role->second,
                    KindOf(player, member) == KIND_POOL ? SpecFix::Respec : SpecFix::Require, error))
                return false;
        }

        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        if (!dungeon)
        {
            error = "The selected dungeon is no longer available.";
            return false;
        }

        SetPhase(player, run, Phase::Ready);
        Comms::Send(player, "READY", Acore::StringFormat("{},{},{},{}", dungeon->id, Cfg().readyTimeoutSec,
            dungeon->heroic ? 1 : 0, dungeon->name));
        SendParty(player);
        Notify(player, Acore::StringFormat("Your group for {}{} is ready. Type .rdf enter (or use the addon) to go in.",
            dungeon->name, dungeon->heroic ? " (Heroic)" : ""));
        return true;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Entering

    bool Mgr::Accept(Player* player, std::string& error)
    {
        PlayerState& state = State(player);
        Run& run = state.run;
        if (run.phase != Phase::Ready)
        {
            error = "Your dungeon isn't ready yet.";
            return false;
        }

        if (!ValidateOutside(player, error) || !ValidateParty(player, error))
            return false;

        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        Group* group = player->GetGroup();
        if (!dungeon || !group)
        {
            error = "Your party is gone - queue again.";
            return false;
        }

        run.returnMap = player->GetMapId();
        run.returnX = player->GetPositionX();
        run.returnY = player->GetPositionY();
        run.returnZ = player->GetPositionZ();
        run.returnO = player->GetOrientation();
        run.prevDifficulty = group->GetDungeonDifficulty();
        run.instanceId = 0;
        run.botsSent = false;
        run.botsResent = false;

        if (group->GetDungeonDifficulty() != dungeon->difficulty)
            group->SetDungeonDifficulty(dungeon->difficulty);

        if (Cfg().resetInstanceBeforeRun)
            ResetBinds(player, *dungeon);

        // Persist the way home before leaving, so a crash mid-run still knows it.
        SaveRun(player, run);

        if (!player->TeleportTo(dungeon->mapId, dungeon->x, dungeon->y, dungeon->z, dungeon->o))
        {
            if (group->GetDungeonDifficulty() != run.prevDifficulty)
                group->SetDungeonDifficulty(run.prevDifficulty);
            DeleteRun(player);
            error = "The teleport into the dungeon was refused.";
            return false;
        }

        SetPhase(player, run, Phase::Entering);
        return true;
    }

    void Mgr::ResetBinds(Player* player, DungeonInfo const& dungeon)
    {
        for (Player* member : OnlineMembers(player))
        {
            InstancePlayerBind* bind = sInstanceSaveMgr->PlayerGetBoundInstance(member->GetGUID(), dungeon.mapId,
                dungeon.difficulty);
            if (!bind || !bind->save)
                continue;

            // The player's own heroic lockout is a real lockout (the core lock list already hides that dungeon);
            // a bot's is not worth keeping.
            if (bind->perm && member == player)
                continue;

            Map* map = sMapMgr->FindMap(dungeon.mapId, bind->save->GetInstanceId());
            if (map && map->HavePlayers())
                continue;

            sInstanceSaveMgr->PlayerUnbindInstance(member->GetGUID(), dungeon.mapId, dungeon.difficulty, true, member);
        }
    }

    void Mgr::TeleportPartyIn(Player* player, Run& run, DungeonInfo const& dungeon)
    {
        for (Player* member : OnlineMembers(player))
        {
            if (member == player || InDungeon(member, run.mapId, run.instanceId) || member->IsBeingTeleported())
                continue;

            member->TeleportTo(dungeon.mapId, dungeon.x, dungeon.y, dungeon.z, dungeon.o);
        }
    }

    void Mgr::TickEntering(Player* player, PlayerState& state)
    {
        Run& run = state.run;
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        if (!dungeon)
        {
            Finish(player, state);
            return;
        }

        if (!run.botsSent)
        {
            if (!InDungeon(player, run.mapId, 0))
            {
                // The core or another module (individual-progression, the instance-per-hour cap) can refuse the far
                // teleport after TeleportTo accepted it; the player simply never arrives.
                if (!player->IsBeingTeleported() && run.phaseMs >= TELEPORT_GRACE_MS)
                {
                    if (Group* group = player->GetGroup())
                        if (group->GetDungeonDifficulty() != run.prevDifficulty)
                            group->SetDungeonDifficulty(run.prevDifficulty);
                    DeleteRun(player);
                    SetPhase(player, run, Phase::Ready);
                    Comms::SendError(player, "You couldn't enter the dungeon (instance limit or progression lock?). "
                        "Your group is still ready.");
                }
                return;
            }

            // Follow the leader into the instance they just created.
            run.instanceId = player->GetInstanceId();
            run.botsSent = true;
            run.phaseMs = 0;
            SaveRun(player, run);
            TeleportPartyIn(player, run, *dungeon);
            return;
        }

        bool everyoneIn = true;
        for (Player* member : OnlineMembers(player))
            if (!InDungeon(member, run.mapId, run.instanceId))
                everyoneIn = false;

        if (!everyoneIn && !run.botsResent && run.phaseMs >= BOT_RESEND_MS)
        {
            run.botsResent = true;
            TeleportPartyIn(player, run, *dungeon);
        }

        if (everyoneIn || run.phaseMs >= BOT_ARRIVAL_MS)
        {
            if (!everyoneIn)
                Notify(player, "Some party members didn't make it in.");

            SetPhase(player, run, Phase::InRun);
            Notify(player, Acore::StringFormat("Welcome to {}{}.", dungeon->name,
                dungeon->dcWing.empty() || !Cfg().dcSetWing ? "" : " (dungeon-clear wing: " + dungeon->dcWing + ")"));
        }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // In the dungeon

    void Mgr::TickInRun(Player* player, PlayerState& state)
    {
        Run& run = state.run;
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        if (!player->IsInWorld() || player->IsBeingTeleported())
            return;

        // Walking out through the portal (to escape a wipe, or to run back in and rez the party) keeps the run. The
        // bots stay grouped and inside, so the group keeps its instance: removing them from the group would reset it.
        // Only Leave Dungeon ends the run.
        std::string const name = dungeon ? dungeon->name : "the dungeon";
        if (player->GetMapId() != run.mapId)
        {
            if (!run.outside)
            {
                run.outside = true;
                SendState(player);
                Notify(player, "You are outside " + name + ". Your party is still inside: go back in through the "
                    "portal, or use Leave Dungeon to end the run.");
            }
            return;
        }

        if (player->GetInstanceId() != run.instanceId)
        {
            // The old instance was reset while you were out. Carry on in the new one.
            run.instanceId = player->GetInstanceId();
            run.outside = false;
            run.wingAttempts = 0;
            run.botsResent = false;
            SetPhase(player, run, Phase::InRun);
            SaveRun(player, run);
            if (dungeon)
                TeleportPartyIn(player, run, *dungeon);
            Notify(player, name + " was reset. Bringing your party into the new instance.");
            return;
        }

        if (run.outside)
        {
            run.outside = false;
            SendState(player);
            Notify(player, "Welcome back to " + name + ".");
        }

        // A wing that mod-dungeon-clear picks by name (LBRS vs UBRS share a portal). `.dc wing` latches it on the run
        // owner for this instance, so a later manual `.dc on` clears the right half. Sent twice: the first can land
        // before the tank's dungeon-clear strategies are installed.
        if (dungeon && !dungeon->dcWing.empty() && Cfg().dcSetWing && run.phase == Phase::InRun && run.wingAttempts < 2 &&
            run.phaseMs >= (run.wingAttempts ? WING_RETRY_MS : WING_FIRST_MS) && InDungeon(player, run.mapId, 0))
        {
            ++run.wingAttempts;
            ChatHandler(player->GetSession()).ParseCommands(".dc wing " + dungeon->dcWing);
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
            for (auto& [guid, state] : _states)
            {
                Run const& run = state.run;
                if (run.phase != Phase::InRun || run.mapId != completion.mapId || run.instanceId != completion.instanceId)
                    continue;

                DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
                if (!dungeon)
                    continue;

                // instance_encounters.lastEncounterDungeon names the wing whose final boss died. On a map with one
                // listed dungeon any final boss for the map counts (some heroic rows point at the normal id).
                bool matches = completion.dungeonId == run.dungeonId;
                if (!matches && !Catalog::Instance().IsMultiWing(dungeon->mapId, dungeon->difficulty))
                    if (LFGDungeonEntry const* entry = sLFGDungeonStore.LookupEntry(completion.dungeonId))
                        matches = entry->MapID == dungeon->mapId;
                if (!matches)
                    continue;

                if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
                    Complete(player, state, *dungeon);
                break;
            }
        }
    }

    void Mgr::Complete(Player* player, PlayerState& state, DungeonInfo const& dungeon)
    {
        Run& run = state.run;
        SetPhase(player, run, Phase::Complete);
        CharacterDatabase.Execute("UPDATE complete_rdf_run SET completed = 1 WHERE guid = {}",
            player->GetGUID().GetCounter());

        RewardResult reward;
        if (Cfg().rewardSpecificRuns || run.randomQueue)
            reward = GrantReward(player, dungeon);

        // dungeonId,granted,firstOfDay,questId,money,xp
        Comms::Send(player, "COMPLETE", Acore::StringFormat("{},{},{},{},{},{}", dungeon.id, reward.granted ? 1 : 0,
            reward.firstOfDay ? 1 : 0, reward.questId, reward.money, reward.xp));

        if (reward.granted)
            Notify(player, Acore::StringFormat("{} complete! {} reward granted. Type .rdf leave to go back.",
                dungeon.name, reward.firstOfDay ? "First-run-of-the-day" : "Dungeon"));
        else
            Notify(player, Acore::StringFormat("{} complete! Type .rdf leave to go back.", dungeon.name));

        LOG_INFO("module", "mod-complete-rdf: {} completed {} (reward quest {}, first of day {})", player->GetName(),
            dungeon.name, reward.questId, reward.firstOfDay);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Leaving

    void Mgr::Leave(Player* player)
    {
        PlayerState& state = State(player);
        Run& run = state.run;

        switch (run.phase)
        {
            case Phase::Idle:
                SendState(player);
                return;
            case Phase::Filling:
            case Phase::Ready:
                Cancel(player, state, "You left the queue.");
                return;
            case Phase::Returning:
                return;
            default:
                break;
        }

        // Bring home everyone who is still inside. Fill bots that are about to be logged out stay where they are.
        bool const releasing = Cfg().releaseFillBots;
        for (Player* member : OnlineMembers(player))
        {
            if (member == player || member->GetMapId() != run.mapId)
                continue;
            if (releasing && std::find(run.fillBots.begin(), run.fillBots.end(), member->GetGUID()) != run.fillBots.end())
                continue;
            member->TeleportTo(run.returnMap, run.returnX, run.returnY, run.returnZ, run.returnO);
        }

        // From outside, only someone still at the portal is sent home; after a hearth they stay where they are.
        bool atEntrance = player->GetMapId() == run.mapId;
        if (!atEntrance)
            if (AreaTriggerTeleport const* exit = sObjectMgr->GetGoBackTrigger(run.mapId))
                atEntrance = player->GetMapId() == exit->target_mapId &&
                    player->GetDistance(exit->target_X, exit->target_Y, exit->target_Z) <= ENTRANCE_RADIUS;

        if (atEntrance && player->TeleportTo(run.returnMap, run.returnX, run.returnY, run.returnZ, run.returnO))
        {
            SetPhase(player, run, Phase::Returning);
            return;
        }

        Finish(player, state);
    }

    void Mgr::TickReturning(Player* player, PlayerState& state)
    {
        Run& run = state.run;
        bool const home = player->IsInWorld() && !player->IsBeingTeleported() && player->GetMapId() != run.mapId;
        if (home || run.phaseMs >= RETURN_TIMEOUT_MS)
            Finish(player, state);
    }

    void Mgr::Cancel(Player* player, PlayerState& state, std::string const& reason)
    {
        if (Cfg().releaseFillBots)
        {
            ReleaseFillBots(player, state.run);

            state.strayClasses.clear();
            state.strayAlts.clear();
            for (FillSlot const& slot : state.run.fills)
            {
                if (!slot.classId || !slot.guid.IsEmpty())
                    continue;
                if (slot.altGuid.IsEmpty())
                    state.strayClasses.push_back(slot.classId);
                else
                    state.strayAlts.insert(slot.altGuid);
            }
            state.strayBaseline.clear();
            for (Player* member : OnlineMembers(player))
                state.strayBaseline.insert(member->GetGUID());
            state.strayMs = 0;
        }

        state.run = Run();
        Comms::SendError(player, reason);
        Notify(player, reason);
        SendState(player);
        SendParty(player);
    }

    void Mgr::Finish(Player* player, PlayerState& state)
    {
        Run& run = state.run;

        if (Group* group = player->GetGroup())
            if (group->GetDungeonDifficulty() != run.prevDifficulty && player->IsInWorld() &&
                !player->GetMap()->Instanceable())
                group->SetDungeonDifficulty(run.prevDifficulty);

        if (Cfg().releaseFillBots)
            ReleaseFillBots(player, run);

        DeleteRun(player);
        state.run = Run();
        SendState(player);
        SendParty(player);
    }

    void Mgr::ReleaseFillBots(Player* player, Run const& run)
    {
        PlayerbotMgr* mgr = GET_PLAYERBOT_MGR(player);
        for (ObjectGuid const& guid : run.fillBots)
        {
            // Re-read the group each time: removing the last bot disbands it.
            if (Group* group = player->GetGroup())
                if (group->IsMember(guid))
                    group->RemoveMember(guid);

            if (mgr && mgr->GetPlayerBot(guid))
                mgr->LogoutPlayerBot(guid);
        }
    }

    void Mgr::ReleaseStrays(Player* player, PlayerState& state, uint32 elapsed)
    {
        state.strayMs += elapsed;
        if (state.strayMs >= Cfg().fillTimeoutSec * IN_MILLISECONDS)
        {
            state.strayClasses.clear();
            state.strayAlts.clear();
            state.strayBaseline.clear();
            return;
        }

        Run stray;
        for (Player* member : OnlineMembers(player))
        {
            if (state.strayBaseline.count(member->GetGUID()) || !member->IsInWorld() || !GET_PLAYERBOT_AI(member))
                continue;

            if (state.strayAlts.erase(member->GetGUID()))
            {
                state.strayBaseline.insert(member->GetGUID());
                stray.fillBots.push_back(member->GetGUID());
                continue;
            }

            if (!sRandomPlayerbotMgr.IsAddclassBot(member))
                continue;

            auto const itr = std::find(state.strayClasses.begin(), state.strayClasses.end(), member->getClass());
            if (itr == state.strayClasses.end())
                continue;

            state.strayClasses.erase(itr);
            state.strayBaseline.insert(member->GetGUID());
            stray.fillBots.push_back(member->GetGUID());
        }

        if (!stray.fillBots.empty())
            ReleaseFillBots(player, stray);
    }

    void Mgr::SetPhase(Player* player, Run& run, Phase phase)
    {
        run.phase = phase;
        run.phaseMs = 0;
        SendState(player);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Roles, commands

    bool Mgr::SetRole(Player* player, ObjectGuid member, uint8 role, std::string& error)
    {
        PlayerState& state = State(player);
        if (state.run.phase != Phase::Idle)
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

        if (role != ROLE_AUTO && !(AllowedRoles(player, target) & role))
        {
            error = target->GetName() + " can't play " + RoleName(role) + ".";
            return false;
        }

        if (role == ROLE_AUTO)
            state.roleChoice.erase(member);
        else
            state.roleChoice[member] = role;
        return true;
    }

    std::vector<AltInfo> const& Mgr::Alts(Player* player, PlayerState& state, bool refresh)
    {
        // Two small queries; cached so the party refreshes a joining bot triggers don't each hit the database.
        constexpr uint32 MAX_AGE_MS = 15000;
        if (refresh || !state.altsLoaded || GetMSTimeDiffToNow(state.altsLoadedAt) > MAX_AGE_MS)
        {
            state.alts = ListAlts(player);
            state.altsLoadedAt = getMSTime();
            state.altsLoaded = true;
        }
        return state.alts;
    }

    AltInfo const* Mgr::FindAlt(PlayerState const& state, ObjectGuid guid) const
    {
        for (AltInfo const& alt : state.alts)
            if (alt.guid == guid)
                return &alt;
        return nullptr;
    }

    FillNeed Mgr::CurrentNeed(Player* player, PlayerState const& state)
    {
        std::vector<RoleCandidate> candidates = BuildCandidates(player, state);
        FillNeed need;
        std::string error;
        SolveComposition(candidates, need, error);
        return need;
    }

    bool Mgr::SetFill(Player* player, uint8 role, ObjectGuid oldAlt, ObjectGuid newAlt, std::string& error)
    {
        PlayerState& state = State(player);
        if (state.run.phase != Phase::Idle)
        {
            error = "The party is locked while you are queued or in a dungeon.";
            return false;
        }

        if (role != ROLE_TANK && role != ROLE_HEAL && role != ROLE_DPS)
        {
            error = "Unknown role.";
            return false;
        }

        if (!oldAlt.IsEmpty())
            state.altChoice.erase(oldAlt);

        if (newAlt.IsEmpty())
            return true;

        Alts(player, state, true);
        AltInfo const* alt = FindAlt(state, newAlt);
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

        // A character fills one slot; moving it to another role frees the old one.
        state.altChoice.erase(newAlt);

        FillNeed const need = CurrentNeed(player, state);
        uint8 const open = role == ROLE_TANK ? need.tanks : role == ROLE_HEAL ? need.healers : need.dps;
        uint8 taken = 0;
        for (auto const& [guid, chosenRole] : state.altChoice)
            if (chosenRole == role)
                ++taken;

        if (taken >= open)
        {
            error = std::string("No open ") + RoleName(role) + " slot left to fill.";
            return false;
        }

        state.altChoice[newAlt] = role;
        return true;
    }

    void Mgr::StartDungeonClear(Player* player)
    {
        Run const& run = State(player).run;
        if (run.phase != Phase::InRun && run.phase != Phase::Complete)
        {
            Comms::SendError(player, "You are not in a dungeon run.");
            return;
        }
        if (run.outside)
        {
            Comms::SendError(player, "Go back inside the dungeon first.");
            return;
        }

        if (!ChatHandler(player->GetSession()).ParseCommands(".dc on"))
            Comms::SendError(player, "mod-dungeon-clear is not installed.");
    }

    std::string Mgr::Describe(Player* player)
    {
        Run const& run = State(player).run;
        DungeonInfo const* dungeon = Catalog::Instance().Find(run.dungeonId);
        std::string const name = dungeon ? dungeon->name + (dungeon->heroic ? " (Heroic)" : "") : "";

        switch (run.phase)
        {
            case Phase::Idle:      return "Not queued.";
            case Phase::Filling:   return "Adding bots to your party for " + name + ".";
            case Phase::Ready:     return name + " is ready. Type .rdf enter to go in.";
            case Phase::Entering:  return "Entering " + name + ".";
            case Phase::InRun:
            case Phase::Complete:
                if (run.outside)
                    return "Outside " + name + ", your party is waiting inside. Go back in through the portal, or "
                           "type .rdf leave to end the run.";
                if (run.phase == Phase::Complete)
                    return name + " complete. Type .rdf leave to go back.";
                return "In " + name + ".";
            case Phase::Returning: return "Returning from " + name + ".";
        }
        return "";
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

        for (auto& [guid, state] : _states)
        {
            if (state.run.phase == Phase::Idle && state.strayClasses.empty() && state.strayAlts.empty())
                continue;

            Player* player = ObjectAccessor::FindConnectedPlayer(guid);
            if (!player || !player->IsInWorld())
                continue;

            if (!state.strayClasses.empty() || !state.strayAlts.empty())
                ReleaseStrays(player, state, elapsed);

            Run& run = state.run;
            run.phaseMs += elapsed;

            switch (run.phase)
            {
                case Phase::Filling:
                    TickFilling(player, state);
                    break;
                case Phase::Ready:
                    if (Cfg().readyTimeoutSec && run.phaseMs >= Cfg().readyTimeoutSec * IN_MILLISECONDS)
                        Cancel(player, state, "The dungeon invitation expired.");
                    break;
                case Phase::Entering:
                    TickEntering(player, state);
                    break;
                case Phase::InRun:
                case Phase::Complete:
                    TickInRun(player, state);
                    break;
                case Phase::Returning:
                    TickReturning(player, state);
                    break;
                default:
                    break;
            }
        }
    }

    void Mgr::OnLogin(Player* player)
    {
        QueryResult result = CharacterDatabase.Query(
            "SELECT dungeon_id, random_queue, map_id, instance_id, return_map, return_x, return_y, return_z, return_o, "
            "prev_difficulty, completed, fill_bots FROM complete_rdf_run WHERE guid = {}",
            player->GetGUID().GetCounter());
        if (!result)
            return;

        Field* fields = result->Fetch();
        Run run;
        run.dungeonId = fields[0].Get<uint32>();
        run.randomQueue = fields[1].Get<uint8>() != 0;
        run.mapId = fields[2].Get<uint16>();
        run.instanceId = fields[3].Get<uint32>();
        run.returnMap = fields[4].Get<uint16>();
        run.returnX = fields[5].Get<float>();
        run.returnY = fields[6].Get<float>();
        run.returnZ = fields[7].Get<float>();
        run.returnO = fields[8].Get<float>();
        run.prevDifficulty = Difficulty(fields[9].Get<uint8>());
        bool const completed = fields[10].Get<uint8>() != 0;
        run.fillBots = ParseGuids(fields[11].Get<std::string>());

        PlayerState& state = State(player);
        if (player->GetMapId() == run.mapId && Catalog::Instance().Find(run.dungeonId))
        {
            // Logged back in inside the run: keep going, but don't re-send the dungeon-clear wing.
            run.phase = completed ? Phase::Complete : Phase::InRun;
            run.instanceId = player->GetInstanceId();
            run.botsSent = true;
            run.wingAttempts = 2;
            state.run = run;
            SaveRun(player, state.run);
            Notify(player, Describe(player));
            return;
        }

        // The run ended while offline (instance reset, crash, logged in elsewhere): tidy up.
        state.run = run;
        Finish(player, state);
    }

    void Mgr::OnLogout(Player* player)
    {
        auto const itr = _states.find(player->GetGUID());
        if (itr == _states.end())
            return;

        // A run inside the dungeon is persisted and resumes on login; a queue does not survive logging out.
        Phase const phase = itr->second.run.phase;
        if ((phase == Phase::Filling || phase == Phase::Ready) && Cfg().releaseFillBots)
            ReleaseFillBots(player, itr->second.run);

        _states.erase(itr);
    }

    void Mgr::SaveRun(Player* player, Run const& run)
    {
        CharacterDatabase.Execute(
            "REPLACE INTO complete_rdf_run (guid, dungeon_id, random_queue, map_id, instance_id, return_map, return_x, "
            "return_y, return_z, return_o, prev_difficulty, completed, fill_bots) VALUES "
            "({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, '{}')",
            player->GetGUID().GetCounter(), run.dungeonId, run.randomQueue ? 1 : 0, run.mapId, run.instanceId,
            run.returnMap, run.returnX, run.returnY, run.returnZ, run.returnO, uint32(run.prevDifficulty),
            run.phase == Phase::Complete ? 1 : 0, JoinGuids(run.fillBots));
    }

    void Mgr::DeleteRun(Player* player)
    {
        CharacterDatabase.Execute("DELETE FROM complete_rdf_run WHERE guid = {}", player->GetGUID().GetCounter());
    }
}
