#ifndef MOD_COMPLETE_RDF_CATALOG_H
#define MOD_COMPLETE_RDF_CATALOG_H

#include "DBCEnums.h"
#include "Define.h"
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class Player;

namespace CompleteRdf
{
    // Lock codes sent to the addon. Anything else is a core lfg::LfgLockStatusType.
    enum LockCode : uint32
    {
        LOCK_NONE        = 0,
        LOCK_PROGRESSION = 2000,
        LOCK_NO_ENTRANCE = 2001,
    };

    struct DungeonInfo
    {
        uint32 id = 0;
        uint32 entry = 0;           // id + (type << 24): the key of the core lfg lock map
        std::string name;
        uint32 mapId = 0;
        Difficulty difficulty = DUNGEON_DIFFICULTY_NORMAL;
        uint8 minLevel = 0;
        uint8 maxLevel = 0;
        uint8 targetLevel = 0;
        uint8 expansion = 0;
        bool heroic = false;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float o = 0.0f;
        std::string dcWing;         // mod-dungeon-clear wing token, for maps whose wing is chosen explicitly
        uint8 requiredProgression = 0;

        [[nodiscard]] bool HasEntrance() const { return x != 0.0f || y != 0.0f || z != 0.0f; }
    };

    class Catalog
    {
    public:
        static Catalog& Instance();

        // Builds the list from LFGDungeons.dbc and the core's LFG entrance data. Call after the LFG manager has loaded.
        void Load();

        [[nodiscard]] DungeonInfo const* Find(uint32 id) const;
        [[nodiscard]] std::vector<DungeonInfo> const& All() const { return _dungeons; }

        // More than one listed dungeon (wing) shares this map and difficulty.
        [[nodiscard]] bool IsMultiWing(uint32 mapId, Difficulty difficulty) const;

        // Every listed dungeon with the player's lock code (LOCK_NONE = can queue).
        std::vector<std::pair<DungeonInfo const*, uint32>> Evaluate(Player* player) const;

    private:
        std::vector<DungeonInfo> _dungeons;
        std::unordered_map<uint32, std::size_t> _index;
        std::unordered_map<uint32, uint32> _wingCount;   // (mapId << 8 | difficulty) -> listed dungeons
    };
}

#endif
