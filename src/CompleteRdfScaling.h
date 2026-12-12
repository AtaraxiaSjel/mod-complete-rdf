#ifndef MOD_COMPLETE_RDF_SCALING_H
#define MOD_COMPLETE_RDF_SCALING_H

#include "Define.h"
#include "ObjectGuid.h"
#include <mutex>
#include <unordered_map>
#include <unordered_set>

class Creature;
class Map;
class Unit;

namespace CompleteRdf
{
    struct ScaleProfile
    {
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint8 humanCount = 1;
        uint8 difficultyTier = 0;
        float trashHpMult = 1.0f;
        float trashDmgMult = 1.0f;
        float bossHpMult = 1.0f;
        float bossDmgMult = 1.0f;
    };

    class Scaling
    {
    public:
        static Scaling& Instance();

        // Computes multipliers for a given human player count and tier.
        static ScaleProfile ComputeProfile(uint32 mapId, uint32 instanceId, uint8 humanCount, uint8 difficultyTier);

        // World thread: register or update scaling for an active Complete RDF instance.
        void RegisterInstance(uint32 mapId, uint32 instanceId, uint8 humanCount, uint8 difficultyTier);
        void UnregisterInstance(uint32 mapId, uint32 instanceId);

        // Map/combat threads: thread-safe lookups & hooks.
        bool TryGetProfile(uint32 mapId, uint32 instanceId, ScaleProfile& out);
        void OnCreatureAddWorld(Creature* creature);
        void ScaleOutgoingMelee(Unit* target, Unit* attacker, uint32& damage);
        void ScaleOutgoingSpell(Unit* target, Unit* attacker, int32& damage);
        void ScaleOutgoingPeriodic(Unit* target, Unit* attacker, uint32& damage);

    private:
        static uint64 Key(uint32 mapId, uint32 instanceId);
        bool IsScaledTargetValid(Unit* target, Unit* attacker, ScaleProfile& profile);

        struct Entry
        {
            ScaleProfile profile;
            std::unordered_set<ObjectGuid> scaledCreatures;
        };

        std::mutex _lock;
        std::unordered_map<uint64, Entry> _instances;
    };
}

#endif
