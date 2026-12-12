# mod-complete-rdf (Co-op & Difficulty Scaling)

A solo and co-op Dungeon Finder for AzerothCore servers with `mod-playerbots`. Supports **1–5 human players** with optional bot/alt backfill, synced ready checks, individual return spots, and built-in C++ group/tier difficulty scaling. Pairs with the 3.3.5a client addon (`addon/CompleteRDF`). No client patches and no core edits are needed.

## What's New in Co-op & Scaling

- **Hybrid Co-op (1–5 Humans + Optional Bot Backfill):** Party up with friends and fill remaining slots (1 Tank / 1 Healer / 3 DPS) from the `addclass` pool or with **any human member's own offline alts**. Five human players can run pure co-op with zero bots.
- **Strict Party Lock & All-Humans Ready Check:** Dungeons are evaluated against every human party member's level, heroic lockouts, keys, attunements, and `mod-individual-progression` tier. Tooltips show which friend is locking a dungeon. Everyone must click **Enter Dungeon** (`.rdf enter`) before the teleport fires.
- **Synced UI & Personal Return Spots:** All human party members receive live party composition, alt assignments, ready-check counters, and completion rewards scaled to their own level. Each player saves their own return coordinates in `complete_rdf_run`; non-leaders leaving mid-run return home without ending the dungeon for remaining friends.
- **Built-in C++ Difficulty Scaling + UI Tiers:** Selectable difficulty tiers (`Standard`, `Veteran`, `Heroic+`, `Mythic`) in the addon UI combine with per-extra-human multipliers (`PerExtraHumanHP`, `PerExtraHumanDMG`, `BossHPBonus`, `BossDMGBonus`) to scale creature HP and melee/spell/periodic damage inside Complete RDF instances.
- **Co-op `mod-dungeon-clear`:** Split-wing latching (`.dc wing <wing>`) is handled cleanly by the run leader once inside.

## Requirements

- `mod-playerbots` (required)
- `mod-individual-progression`, `mod-autobalance`, and `mod-dungeon-clear` are optional and detected automatically.

## Installation & Upgrading

1. Copy `mod-complete-rdf` into your AzerothCore `modules/mod-complete-rdf` folder, re-run CMake, and rebuild.
2. Apply the SQL in `data/sql/world` and `data/sql/characters` (`complete_rdf_run.sql` for fresh installs, or `data/sql/characters/updates/2026_12_12_00_complete_rdf_coop.sql` if upgrading an existing database).
3. Copy `conf/mod_complete_rdf.conf.dist` to `etc/modules/mod_complete_rdf.conf` and adjust co-op or scaling multipliers.
4. Copy `addon/CompleteRDF` into every player's `Interface/AddOns/` folder.

## Chat Commands

| Command | Effect |
|---|---|
| `.rdf list` | Dungeons unlocked for the whole party, with ids |
| `.rdf tier [0-3]` | View or set the difficulty scaling tier |
| `.rdf queue <id> [tier]` | Queue for one dungeon |
| `.rdf random [heroic] [tier]` | Queue for a random dungeon |
| `.rdf enter` | Accept the ready prompt (all humans must accept) |
| `.rdf leave` / `.rdf cancel` | Leave the queue or the dungeon |
| `.rdf status` | Show current queue / run / ready state |
| `.rdf reload` | Reload config and dungeon catalog (admin) |

## License

AGPL-3.0. See `LICENSE`.
