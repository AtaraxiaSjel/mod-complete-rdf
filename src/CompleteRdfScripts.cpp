#include "Chat.h"
#include "ChatCommand.h"
#include "Creature.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Unit.h"
#include "CompleteRdfCatalog.h"
#include "CompleteRdfComms.h"
#include "CompleteRdfConfig.h"
#include "CompleteRdfMgr.h"
#include "CompleteRdfRoles.h"
#include "CompleteRdfScaling.h"
#include "StringConvert.h"
#include "StringFormat.h"
#include "WorldSession.h"

using namespace CompleteRdf;

class CompleteRdfWorldScript : public WorldScript
{
public:
    CompleteRdfWorldScript() : WorldScript("CompleteRdfWorldScript", {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_STARTUP,
        WORLDHOOK_ON_UPDATE
    }) { }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        Cfg().Load();
    }

    void OnStartup() override
    {
        Catalog::Instance().Load();
    }

    void OnUpdate(uint32 diff) override
    {
        if (Cfg().enable)
            Mgr::Instance().Update(diff);
    }
};

class CompleteRdfPlayerScript : public PlayerScript
{
public:
    CompleteRdfPlayerScript() : PlayerScript("CompleteRdfPlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        if (Cfg().enable && !player->GetSession()->IsHeadless())
            Mgr::Instance().OnLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        if (!player->GetSession()->IsHeadless())
            Mgr::Instance().OnLogout(player);
    }

    bool OnPlayerCanUseChat(Player* player, uint32 /*type*/, uint32 language, std::string& msg, Player* receiver) override
    {
        std::string body;
        if (receiver != player || !Comms::Extract(language, msg, body))
            return true;

        Mgr::Instance().HandleAddonMessage(player, body);
        return false;
    }
};

class CompleteRdfGlobalScript : public GlobalScript
{
public:
    CompleteRdfGlobalScript() :
        GlobalScript("CompleteRdfGlobalScript", { GLOBALHOOK_ON_AFTER_UPDATE_ENCOUNTER_STATE }) { }

    void OnAfterUpdateEncounterState(Map* map, EncounterCreditType /*type*/, uint32 /*creditEntry*/, Unit* /*source*/,
        Difficulty /*difficulty*/, std::list<DungeonEncounter const*> const* /*encounters*/, uint32 dungeonCompleted,
        bool /*updated*/) override
    {
        if (Cfg().enable && dungeonCompleted && map->IsDungeon())
            Mgr::Instance().OnEncounterCredit(map, dungeonCompleted);
    }
};

class CompleteRdfAllCreatureScript : public AllCreatureScript
{
public:
    CompleteRdfAllCreatureScript() : AllCreatureScript("CompleteRdfAllCreatureScript") { }

    void OnCreatureAddWorld(Creature* creature) override
    {
        Scaling::Instance().OnCreatureAddWorld(creature);
    }
};

class CompleteRdfUnitScript : public UnitScript
{
public:
    CompleteRdfUnitScript() : UnitScript("CompleteRdfUnitScript", true, {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK
    }) { }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        Scaling::Instance().ScaleOutgoingMelee(target, attacker, damage);
    }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* /*spellInfo*/) override
    {
        Scaling::Instance().ScaleOutgoingSpell(target, attacker, damage);
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* /*spellInfo*/) override
    {
        Scaling::Instance().ScaleOutgoingPeriodic(target, attacker, damage);
    }
};

class CompleteRdfGroupScript : public GroupScript
{
public:
    CompleteRdfGroupScript() : GroupScript("CompleteRdfGroupScript", {
        GROUPHOOK_ON_ADD_MEMBER,
        GROUPHOOK_ON_REMOVE_MEMBER,
        GROUPHOOK_ON_CHANGE_LEADER
    }) { }

    void NotifyHumans(Group* group, ObjectGuid extraGuid = ObjectGuid::Empty)
    {
        if (!Cfg().enable || !group)
            return;

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->GetSource())
                if (IsHumanPlayer(member))
                    Mgr::Instance().OnPartyChanged(member);

        if (!extraGuid.IsEmpty())
            if (Player* extra = ObjectAccessor::FindConnectedPlayer(extraGuid))
                if (IsHumanPlayer(extra) && !group->IsMember(extraGuid))
                    Mgr::Instance().OnPartyChanged(extra);
    }

    void OnAddMember(Group* group, ObjectGuid /*guid*/) override
    {
        NotifyHumans(group);
    }

    void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/, char const* /*reason*/) override
    {
        NotifyHumans(group, guid);
    }

    void OnChangeLeader(Group* group, ObjectGuid /*newLeaderGuid*/, ObjectGuid /*oldLeaderGuid*/) override
    {
        NotifyHumans(group);
    }
};

using namespace Acore::ChatCommands;

class CompleteRdfCommandScript : public CommandScript
{
public:
    CompleteRdfCommandScript() : CommandScript("CompleteRdfCommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable rdfCommandTable =
        {
            { "list",   HandleList,   SEC_PLAYER,        Console::No },
            { "party",  HandleParty,  SEC_PLAYER,        Console::No },
            { "tier",   HandleTier,   SEC_PLAYER,        Console::No },
            { "queue",  HandleQueue,  SEC_PLAYER,        Console::No },
            { "random", HandleRandom, SEC_PLAYER,        Console::No },
            { "enter",  HandleEnter,  SEC_PLAYER,        Console::No },
            { "leave",  HandleLeave,  SEC_PLAYER,        Console::No },
            { "cancel", HandleLeave,  SEC_PLAYER,        Console::No },
            { "status", HandleStatus, SEC_PLAYER,        Console::No },
            { "reload", HandleReload, SEC_ADMINISTRATOR, Console::Yes },
        };
        static ChatCommandTable commandTable =
        {
            { "rdf", rdfCommandTable },
        };
        return commandTable;
    }

    static Player* GetPlayer(ChatHandler* handler)
    {
        if (!Cfg().enable)
        {
            handler->SendSysMessage("Complete RDF is disabled.");
            return nullptr;
        }
        return handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    }

    static bool HandleList(ChatHandler* handler)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        std::vector<Player*> humans;
        humans.push_back(player);
        if (Group* group = player->GetGroup())
        {
            humans.clear();
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* m = ref->GetSource())
                    if (IsHumanPlayer(m))
                        humans.push_back(m);
        }

        uint32 available = 0;
        for (PartyDungeonEval const& eval : Catalog::Instance().EvaluateParty(humans))
        {
            if (eval.lock != LOCK_NONE)
                continue;
            ++available;
            handler->PSendSysMessage("  [{}] {}{} (levels {}-{})", eval.dungeon->id, eval.dungeon->name,
                eval.dungeon->heroic ? " |cffff8000Heroic|r" : "", eval.dungeon->minLevel, eval.dungeon->maxLevel);
        }
        handler->PSendSysMessage("{} dungeons available for your party. Queue with .rdf queue <id> or .rdf random [heroic].",
            available);
        return true;
    }

    static bool HandleParty(ChatHandler* handler)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        Mgr::Instance().SendParty(player);
        handler->SendSysMessage(Mgr::Instance().Describe(player));
        return true;
    }

    static bool HandleTier(ChatHandler* handler, Optional<uint8> tierArg)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        if (!tierArg)
        {
            for (uint8 t = 0; t <= MAX_DIFFICULTY_TIER; ++t)
            {
                TierConfig const& tc = Cfg().GetTier(t);
                handler->PSendSysMessage("  Tier {}: {} ({:.2f}x HP, {:.2f}x DMG)", t, tc.name, tc.hpMult, tc.dmgMult);
            }
            handler->SendSysMessage(Mgr::Instance().Describe(player));
            return true;
        }

        std::string error;
        if (!Mgr::Instance().SetTier(player, *tierArg, error))
        {
            handler->SendSysMessage(error);
            return false;
        }

        TierConfig const& tc = Cfg().GetTier(*tierArg);
        handler->PSendSysMessage("Complete RDF difficulty tier set to {} ({} - {:.2f}x HP, {:.2f}x DMG).",
            *tierArg, tc.name, tc.hpMult, tc.dmgMult);
        return true;
    }

    static bool HandleQueue(ChatHandler* handler, uint32 dungeonId, Optional<uint8> tierArg)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        DungeonInfo const* dungeon = Catalog::Instance().Find(dungeonId);
        if (!dungeon)
        {
            handler->SendSysMessage("Unknown dungeon id - see .rdf list.");
            return false;
        }

        std::string error;
        uint8 const tier = tierArg.value_or(Mgr::Instance().CurrentTier(player));
        if (tierArg && !Mgr::Instance().SetTier(player, tier, error))
        {
            handler->SendSysMessage(error);
            return false;
        }

        if (!Mgr::Instance().Queue(player, false, dungeon->heroic, 0x7, tier, { dungeonId }, error))
        {
            handler->SendSysMessage(error);
            return false;
        }
        return true;
    }

    static bool HandleRandom(ChatHandler* handler, Optional<std::string> difficulty, Optional<uint8> tierArg)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        std::string error;
        uint8 const tier = tierArg.value_or(Mgr::Instance().CurrentTier(player));
        if (tierArg && !Mgr::Instance().SetTier(player, tier, error))
        {
            handler->SendSysMessage(error);
            return false;
        }

        if (!Mgr::Instance().Queue(player, true, difficulty && *difficulty == "heroic", 0x7, tier, {}, error))
        {
            handler->SendSysMessage(error);
            return false;
        }
        return true;
    }

    static bool HandleEnter(ChatHandler* handler)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        std::string error;
        if (!Mgr::Instance().Accept(player, error))
        {
            handler->SendSysMessage(error);
            return false;
        }
        return true;
    }

    static bool HandleLeave(ChatHandler* handler)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        Mgr::Instance().Leave(player);
        return true;
    }

    static bool HandleStatus(ChatHandler* handler)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        handler->SendSysMessage(Mgr::Instance().Describe(player));
        return true;
    }

    static bool HandleReload(ChatHandler* handler)
    {
        Cfg().Load();
        Catalog::Instance().Load();
        handler->PSendSysMessage("mod-complete-rdf: reloaded config and {} dungeons.",
            Catalog::Instance().All().size());
        return true;
    }
};

void AddSC_complete_rdf_scripts()
{
    new CompleteRdfWorldScript();
    new CompleteRdfPlayerScript();
    new CompleteRdfGlobalScript();
    new CompleteRdfAllCreatureScript();
    new CompleteRdfUnitScript();
    new CompleteRdfGroupScript();
    new CompleteRdfCommandScript();
}
