#include "Chat.h"
#include "ChatCommand.h"
#include "Map.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "CompleteRdfCatalog.h"
#include "CompleteRdfComms.h"
#include "CompleteRdfConfig.h"
#include "CompleteRdfMgr.h"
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

    // The LFG manager has loaded its dungeons and entrances by now.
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

    // Bot sessions are headless; only the human has runs to resume.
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

    // The addon whispers itself; swallow those messages so they are never delivered.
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

    // Runs on the map thread; the manager queues it for the world thread.
    void OnAfterUpdateEncounterState(Map* map, EncounterCreditType /*type*/, uint32 /*creditEntry*/, Unit* /*source*/,
        Difficulty /*difficulty*/, std::list<DungeonEncounter const*> const* /*encounters*/, uint32 dungeonCompleted,
        bool /*updated*/) override
    {
        if (Cfg().enable && dungeonCompleted && map->IsDungeon())
            Mgr::Instance().OnEncounterCredit(map, dungeonCompleted);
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

        uint32 available = 0;
        for (auto const& [dungeon, lock] : Catalog::Instance().Evaluate(player))
        {
            if (lock != LOCK_NONE)
                continue;
            ++available;
            handler->PSendSysMessage("  [{}] {}{} (levels {}-{})", dungeon->id, dungeon->name,
                dungeon->heroic ? " |cffff8000Heroic|r" : "", dungeon->minLevel, dungeon->maxLevel);
        }
        handler->PSendSysMessage("{} dungeons available. Queue with .rdf queue <id> or .rdf random [heroic].",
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

    static bool HandleQueue(ChatHandler* handler, uint32 dungeonId)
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
        if (!Mgr::Instance().Queue(player, false, dungeon->heroic, 0x7, { dungeonId }, error))
        {
            handler->SendSysMessage(error);
            return false;
        }
        return true;
    }

    static bool HandleRandom(ChatHandler* handler, Optional<std::string> difficulty)
    {
        Player* player = GetPlayer(handler);
        if (!player)
            return false;

        std::string error;
        if (!Mgr::Instance().Queue(player, true, difficulty && *difficulty == "heroic", 0x7, {}, error))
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
    new CompleteRdfCommandScript();
}
