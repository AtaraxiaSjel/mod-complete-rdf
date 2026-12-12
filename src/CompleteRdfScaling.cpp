#include "CompleteRdfScaling.h"
#include "CompleteRdfConfig.h"
#include "Creature.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "Unit.h"
#include <algorithm>
#include <cmath>

namespace CompleteRdf
{
    Scaling& Scaling::Instance()
    {
        static Scaling instance;
        return instance;
    }

    uint64 Scaling::Key(uint32 mapId, uint32 instanceId)
    {
        return (uint64(mapId) << 32) | uint64(instanceId);
    }

    ScaleProfile Scaling::ComputeProfile(uint32 mapId, uint32 instanceId, uint8 humanCount, uint8 difficultyTier)
    {
        ScaleProfile p;
        p.mapId = mapId;
        p.instanceId = instanceId;
        p.humanCount = std::max<uint8>(1, humanCount);
        p.difficultyTier = std::min<uint8>(difficultyTier, MAX_DIFFICULTY_TIER);

        if (!Cfg().scalingEnable)
            return p;

        TierConfig const& tier = Cfg().GetTier(p.difficultyTier);
        uint8 const extraHumans = p.humanCount > 1 ? p.humanCount - 1 : 0;
        float const humanHpFactor = 1.0f + float(extraHumans) * Cfg().scalingPerExtraHumanHp;
        float const humanDmgFactor = 1.0f + float(extraHumans) * Cfg().scalingPerExtraHumanDmg;

        p.trashHpMult = tier.hpMult * humanHpFactor;
        p.trashDmgMult = tier.dmgMult * humanDmgFactor;

        bool const anyScaling = (p.trashHpMult != 1.0f || p.trashDmgMult != 1.0f);
        p.bossHpMult = p.trashHpMult * (anyScaling ? Cfg().scalingBossHpBonus : 1.0f);
        p.bossDmgMult = p.trashDmgMult * (anyScaling ? Cfg().scalingBossDmgBonus : 1.0f);
        return p;
    }

    void Scaling::RegisterInstance(uint32 mapId, uint32 instanceId, uint8 humanCount, uint8 difficultyTier)
    {
        if (!mapId || !instanceId)
            return;

        ScaleProfile const profile = ComputeProfile(mapId, instanceId, humanCount, difficultyTier);
        std::lock_guard<std::mutex> guard(_lock);
        Entry& entry = _instances[Key(mapId, instanceId)];
        entry.profile = profile;

        LOG_INFO("module", "mod-complete-rdf: scaling registered for map {} inst {} (humans {}, tier {} -> trash {:.2f}x/{:.2f}x, boss {:.2f}x/{:.2f}x)",
            mapId, instanceId, profile.humanCount, profile.difficultyTier,
            profile.trashHpMult, profile.trashDmgMult, profile.bossHpMult, profile.bossDmgMult);
    }

    void Scaling::UnregisterInstance(uint32 mapId, uint32 instanceId)
    {
        if (!mapId || !instanceId)
            return;

        std::lock_guard<std::mutex> guard(_lock);
        _instances.erase(Key(mapId, instanceId));
    }

    bool Scaling::TryGetProfile(uint32 mapId, uint32 instanceId, ScaleProfile& out)
    {
        if (!mapId || !instanceId || !Cfg().scalingEnable)
            return false;

        std::lock_guard<std::mutex> guard(_lock);
        auto const itr = _instances.find(Key(mapId, instanceId));
        if (itr == _instances.end())
            return false;

        out = itr->second.profile;
        return true;
    }

    void Scaling::OnCreatureAddWorld(Creature* creature)
    {
        if (!Cfg().enable || !Cfg().scalingEnable || !creature || !creature->IsInWorld())
            return;

        Map* map = creature->GetMap();
        if (!map || !map->IsDungeon() || !map->GetInstanceId())
            return;

        if (creature->IsPet() || creature->IsTotem() || creature->IsCritter() || creature->IsTrigger() ||
            creature->GetOwnerGUID().IsPlayer() || creature->IsHunterPet() || !creature->IsAlive())
            return;

        float hpMult = 1.0f;
        {
            std::lock_guard<std::mutex> guard(_lock);
            auto itr = _instances.find(Key(map->GetId(), map->GetInstanceId()));
            if (itr == _instances.end())
                return;

            if (!itr->second.scaledCreatures.insert(creature->GetGUID()).second)
                return;

            bool const isBoss = creature->isWorldBoss() || creature->IsDungeonBoss();
            hpMult = isBoss ? itr->second.profile.bossHpMult : itr->second.profile.trashHpMult;
        }

        if (std::abs(hpMult - 1.0f) < 0.005f)
            return;

        uint32 const baseMax = creature->GetMaxHealth();
        if (!baseMax)
            return;

        uint32 const scaledMax = std::max<uint32>(1, uint32(std::llround(double(baseMax) * double(hpMult))));
        uint32 const currentPctHealth = creature->GetHealth() == baseMax ?
            scaledMax : std::max<uint32>(1, uint32(std::llround(double(creature->GetHealth()) * double(hpMult))));

        creature->SetCreateHealth(scaledMax);
        creature->SetMaxHealth(scaledMax);
        creature->SetHealth(std::min(scaledMax, currentPctHealth));
    }

    bool Scaling::IsScaledTargetValid(Unit* target, Unit* attacker, ScaleProfile& profile)
    {
        if (!Cfg().enable || !Cfg().scalingEnable || !target || !attacker || target == attacker)
            return false;

        Creature* creature = attacker->ToCreature();
        if (!creature || creature->GetOwnerGUID().IsPlayer() || creature->IsPet() || creature->IsTotem())
            return false;

        // Only scale damage dealt to real players or their bots/pets inside the RDF instance.
        Player* victimPlayer = target->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (!victimPlayer)
            return false;

        Map* map = creature->GetMap();
        if (!map || !map->IsDungeon() || !map->GetInstanceId())
            return false;

        return TryGetProfile(map->GetId(), map->GetInstanceId(), profile);
    }

    void Scaling::ScaleOutgoingMelee(Unit* target, Unit* attacker, uint32& damage)
    {
        if (!damage)
            return;

        ScaleProfile profile;
        if (!IsScaledTargetValid(target, attacker, profile))
            return;

        Creature* creature = attacker->ToCreature();
        bool const isBoss = creature && (creature->isWorldBoss() || creature->IsDungeonBoss());
        float const mult = isBoss ? profile.bossDmgMult : profile.trashDmgMult;
        if (std::abs(mult - 1.0f) < 0.005f)
            return;

        damage = std::max<uint32>(1, uint32(std::llround(double(damage) * double(mult))));
    }

    void Scaling::ScaleOutgoingSpell(Unit* target, Unit* attacker, int32& damage)
    {
        if (damage <= 0)
            return;

        ScaleProfile profile;
        if (!IsScaledTargetValid(target, attacker, profile))
            return;

        Creature* creature = attacker->ToCreature();
        bool const isBoss = creature && (creature->isWorldBoss() || creature->IsDungeonBoss());
        float const mult = isBoss ? profile.bossDmgMult : profile.trashDmgMult;
        if (std::abs(mult - 1.0f) < 0.005f)
            return;

        damage = std::max<int32>(1, int32(std::llround(double(damage) * double(mult))));
    }

    void Scaling::ScaleOutgoingPeriodic(Unit* target, Unit* attacker, uint32& damage)
    {
        if (!damage)
            return;

        ScaleProfile profile;
        if (!IsScaledTargetValid(target, attacker, profile))
            return;

        Creature* creature = attacker->ToCreature();
        bool const isBoss = creature && (creature->isWorldBoss() || creature->IsDungeonBoss());
        float const mult = isBoss ? profile.bossDmgMult : profile.trashDmgMult;
        if (std::abs(mult - 1.0f) < 0.005f)
            return;

        damage = std::max<uint32>(1, uint32(std::llround(double(damage) * double(mult))));
    }
}
