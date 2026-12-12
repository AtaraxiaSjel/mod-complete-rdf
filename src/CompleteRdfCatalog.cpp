#include "CompleteRdfCatalog.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "LFG.h"
#include "LFGMgr.h"
#include "Log.h"
#include "Player.h"
#include "CompleteRdfConfig.h"
#include "CompleteRdfProgression.h"
#include <algorithm>

namespace CompleteRdf
{
    namespace
    {
        constexpr uint32 DUNGEON_UPPER_BLACKROCK_SPIRE = 44;

        struct Override
        {
            bool enabled = true;
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
            float o = 0.0f;
        };

        char const* DungeonClearWing(uint32 dungeonId)
        {
            switch (dungeonId)
            {
                case 32:  return "lbrs";
                case 44:  return "ubrs";
                case 30:  return "brd-db";
                case 276: return "brd-uc";
                case 26:  return "mara-orange";
                case 272: return "mara-purple";
                case 273: return "mara-pw";
                default:  return "";
            }
        }

        std::string SanitizeName(std::string name)
        {
            std::replace(name.begin(), name.end(), ',', ' ');
            std::replace(name.begin(), name.end(), ';', ' ');
            return name;
        }

        std::unordered_map<uint32, Override> LoadOverrides()
        {
            std::unordered_map<uint32, Override> overrides;
            QueryResult result = WorldDatabase.Query(
                "SELECT dungeon_id, enabled, position_x, position_y, position_z, orientation "
                "FROM complete_rdf_dungeon_override");
            if (!result)
                return overrides;

            do
            {
                Field* fields = result->Fetch();
                Override& entry = overrides[fields[0].Get<uint32>()];
                entry.enabled = fields[1].Get<uint8>() != 0;
                entry.x = fields[2].Get<float>();
                entry.y = fields[3].Get<float>();
                entry.z = fields[4].Get<float>();
                entry.o = fields[5].Get<float>();
            } while (result->NextRow());

            return overrides;
        }

        uint32 WingKey(uint32 mapId, Difficulty difficulty)
        {
            return (mapId << 8) | uint32(difficulty);
        }

        uint32 EvaluateSingle(Player* player, DungeonInfo const& dungeon, lfg::LfgLockMap const& locks)
        {
            uint32 lock = LOCK_NONE;
            auto const itr = locks.find(dungeon.entry);
            if (itr != locks.end())
                lock = itr->second;

            if (lock == lfg::LFG_LOCKSTATUS_TOO_HIGH_LEVEL || Cfg().ignoreLockReasons.count(lock))
                lock = LOCK_NONE;

            if (lock == LOCK_NONE && !dungeon.HasEntrance())
                lock = LOCK_NO_ENTRANCE;

            if (lock == LOCK_NONE && Cfg().respectProgression && !HasProgression(player, dungeon.requiredProgression))
                lock = LOCK_PROGRESSION;

            return lock;
        }
    }

    Catalog& Catalog::Instance()
    {
        static Catalog instance;
        return instance;
    }

    void Catalog::Load()
    {
        _dungeons.clear();
        _index.clear();
        _wingCount.clear();

        std::unordered_map<uint32, Override> const overrides = LoadOverrides();

        for (uint32 i = 0; i < sLFGDungeonStore.GetNumRows(); ++i)
        {
            LFGDungeonEntry const* dbc = sLFGDungeonStore.LookupEntry(i);
            if (!dbc)
                continue;

            bool listed = (dbc->TypeID == lfg::LFG_TYPE_DUNGEON || dbc->TypeID == lfg::LFG_TYPE_HEROIC) &&
                          dbc->GroupID >= 1 && dbc->GroupID <= 5 && !(dbc->Flags & lfg::LFG_FLAG_SEASONAL);
            if (dbc->ID == DUNGEON_UPPER_BLACKROCK_SPIRE)
                listed = true;
            if (!listed)
                continue;

            auto const custom = overrides.find(dbc->ID);
            if (custom != overrides.end() && !custom->second.enabled)
                continue;

            lfg::LFGDungeonData const* data = sLFGMgr->GetLFGDungeon(dbc->ID);
            if (!data)
                continue;

            DungeonInfo info;
            info.id = dbc->ID;
            info.entry = dbc->Entry();
            info.name = SanitizeName(data->name);
            info.mapId = data->map;
            info.difficulty = Difficulty(dbc->Difficulty);
            info.heroic = info.difficulty == DUNGEON_DIFFICULTY_HEROIC;
            info.minLevel = uint8(dbc->MinLevel);
            info.maxLevel = uint8(dbc->MaxLevel);
            info.targetLevel = uint8(dbc->TargetLevel);
            info.expansion = uint8(dbc->ExpansionLevel);
            info.x = data->x;
            info.y = data->y;
            info.z = data->z;
            info.o = data->o;
            if (custom != overrides.end() &&
                (custom->second.x != 0.0f || custom->second.y != 0.0f || custom->second.z != 0.0f))
            {
                info.x = custom->second.x;
                info.y = custom->second.y;
                info.z = custom->second.z;
                info.o = custom->second.o;
            }
            info.dcWing = DungeonClearWing(info.id);
            info.requiredProgression = RequiredProgression(info.mapId, info.expansion);

            _dungeons.push_back(std::move(info));
        }

        std::sort(_dungeons.begin(), _dungeons.end(), [](DungeonInfo const& a, DungeonInfo const& b)
        {
            if (a.expansion != b.expansion)
                return a.expansion < b.expansion;
            if (a.heroic != b.heroic)
                return !a.heroic;
            if (a.minLevel != b.minLevel)
                return a.minLevel < b.minLevel;
            return a.name < b.name;
        });

        for (std::size_t i = 0; i < _dungeons.size(); ++i)
        {
            _index[_dungeons[i].id] = i;
            ++_wingCount[WingKey(_dungeons[i].mapId, _dungeons[i].difficulty)];
        }

        LOG_INFO("module", "mod-complete-rdf: loaded {} dungeons ({} overrides)", _dungeons.size(), overrides.size());
    }

    DungeonInfo const* Catalog::Find(uint32 id) const
    {
        auto const itr = _index.find(id);
        return itr != _index.end() ? &_dungeons[itr->second] : nullptr;
    }

    bool Catalog::IsMultiWing(uint32 mapId, Difficulty difficulty) const
    {
        auto const itr = _wingCount.find(WingKey(mapId, difficulty));
        return itr != _wingCount.end() && itr->second > 1;
    }

    std::vector<std::pair<DungeonInfo const*, uint32>> Catalog::Evaluate(Player* player) const
    {
        sLFGMgr->InitializeLockedDungeons(player);
        lfg::LfgLockMap const locks = sLFGMgr->GetLockedDungeons(player->GetGUID());

        std::vector<std::pair<DungeonInfo const*, uint32>> result;
        result.reserve(_dungeons.size());
        for (DungeonInfo const& dungeon : _dungeons)
            result.emplace_back(&dungeon, EvaluateSingle(player, dungeon, locks));
        return result;
    }

    std::vector<PartyDungeonEval> Catalog::EvaluateParty(std::vector<Player*> const& humans) const
    {
        std::vector<lfg::LfgLockMap> lockMaps;
        lockMaps.reserve(humans.size());
        for (Player* human : humans)
        {
            sLFGMgr->InitializeLockedDungeons(human);
            lockMaps.push_back(sLFGMgr->GetLockedDungeons(human->GetGUID()));
        }

        std::vector<PartyDungeonEval> result;
        result.reserve(_dungeons.size());

        for (DungeonInfo const& dungeon : _dungeons)
        {
            PartyDungeonEval eval;
            eval.dungeon = &dungeon;

            for (std::size_t i = 0; i < humans.size(); ++i)
            {
                uint32 const lock = EvaluateSingle(humans[i], dungeon, lockMaps[i]);
                if (lock != LOCK_NONE)
                {
                    eval.lock = lock;
                    eval.blockerName = humans[i]->GetName();
                    break;
                }
            }

            result.push_back(std::move(eval));
        }

        return result;
    }
}
