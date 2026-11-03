# mod-complete-rdf

A single-player Dungeon Finder for AzerothCore servers where you play with
playerbots. It comes as a server module plus a 3.3.5a client addon
(`addon/CompleteRDF`). No client patches and no core edits are needed.

<p align="center">
  <img src="addon/shot.png" alt="The Complete RDF addon window: queue options, the dungeon list and the party panel" width="420">
</p>

- **Dungeons:** every dungeon the stock Dungeon Finder knows, including split
  wings (Scarlet Monastery, Dire Maul, Maraudon, Blackrock Depths, Stratholme)
  plus Upper Blackrock Spire. The list is limited by your level and your
  mod-individual-progression tier. Lower-level dungeons are included;
  mod-autobalance scales them to your party.
- **Queues:** specific dungeons (tick one or more) or Random, in normal or
  heroic, filtered by expansion.
- **Roles:** choose a role for yourself and for each bot, or leave a member on
  **Auto** to detect its role from talents. Each empty slot has a dropdown:
  fill it from the **addclass pool**, which is the default and gives a bot
  that is respecced and re-geared for the role, or pick **one of your own
  offline characters** whose active spec supports that role. Your alts are
  never respecced and keep their own level and gear. A feral druid can switch
  between Tank and DPS.
- **Entering and leaving:** a "dungeon is ready" prompt teleports the party
  inside a fresh instance. **Leave Dungeon** sends you back to where you
  queued, and the pool bots that were added for the run are logged out.
  Walking out through the portal doesn't end the run: your party stays
  grouped and inside, so you can run back in (to rez after a wipe, say) to
  the same instance.
- **Rewards:** the Blizzard Dungeon Finder reward, picked by **your level**, not
  the dungeon's. A level 50 clearing Wailing Caverns gets the level-50 random
  dungeon reward. The first run of the day (normal and heroic counted
  separately) gives the bonus satchel or emblems; later runs give the regular
  reward. The run counts as complete when the wing's final boss dies.
- **mod-dungeon-clear:** for maps whose wing is chosen by name (LBRS/UBRS,
  BRD Prison/Upper City, the Maraudon wings), the module sends `.dc wing <wing>`
  once everyone is inside, so a later `.dc on` clears the right half. The clear
  is never started automatically; use the addon's **Start Dungeon Clear**
  button or type `.dc on` yourself.

## Requirements

- mod-playerbots (required)
- mod-individual-progression, mod-autobalance and mod-dungeon-clear are
  optional and are detected automatically.

## Installation

1. Clone the module into your AzerothCore `modules` folder, then re-run CMake
   and rebuild:
   ```bash
   git clone https://github.com/slugslime14/mod-complete-rdf.git modules/mod-complete-rdf
   ```
2. The SQL in `data/sql/world` and `data/sql/characters` is applied by the
   database updater. You can also import it by hand into `acore_world` and
   `acore_characters`.
3. Copy `conf/mod_complete_rdf.conf.dist` to your server's `etc/modules/` as
   `mod_complete_rdf.conf` and adjust it if needed.
4. Copy `addon/CompleteRDF` into your client's `Interface/AddOns/` folder.

### One-time setup

- **Addclass pool:** fill bots come from the pool playerbots creates from
  `Playerbots.AddClassAccountPoolSize`, and `Playerbots.AddClassCommand`
  must be `1`. Set `Playerbots.AddClassRandomCharacter = 1` if you want
  different filler characters each run instead of the same one per class.
  Death Knights are only drawn once you are level 55 or higher.
- **Raise `AccountInstancesPerHour`** in `worldserver.conf` (default 5).
  Otherwise back-to-back runs hit the "too many instances" limit.
- Optional: mod-autobalance scales split-wing maps per wing only where
  `LevelScaling.DynamicLevel.DistanceCheck.PerInstance` lists them
  (Scarlet Monastery by default). Consider adding Maraudon (349), Dire Maul
  (429) and Stratholme (329).

## Using it

Open the finder with the minimap button, `/rdf` or `/completerdf`. The window
has the queue options at the top, the dungeon list in the middle and your
party at the bottom. Each party row shows the member's role and spec, and empty
rows say whether they'll be filled from the addclass pool or by one of your
alts. Then:

1. Pick Specific or Random, tick Heroic if you want it, and choose the
   expansions.
2. In Specific mode, tick the dungeons you want. Hover a greyed-out dungeon
   (enable "Show unavailable") to see why it is locked.
3. Set roles in the party panel. Empty rows show which roles will be filled;
   use each row's dropdown to choose between the addclass pool and one of your
   alts. If a chosen alt can't be logged in, that slot falls back to a pool bot.
4. Click **Find Group**. Any missing bots join your party, then the ready
   prompt appears. Click **Enter Dungeon**.
5. Clear the dungeon. The reward is granted when the final boss dies.
   **Leave Dungeon** takes everyone home.

`/rdf minimap` toggles the minimap button.

### Chat commands (work without the addon)

| Command | Effect |
|---|---|
| `.rdf list` | Dungeons you can queue for, with ids |
| `.rdf queue <id>` | Queue for one dungeon |
| `.rdf random [heroic]` | Queue for a random dungeon (all expansions) |
| `.rdf enter` | Enter when your group is ready |
| `.rdf leave` / `.rdf cancel` | Leave the queue or the dungeon |
| `.rdf status` | Where your run stands |
| `.rdf reload` | Reload config and the dungeon list (admin) |

## Notes

- You must be the party leader, outside any instance and out of combat. The
  party can only hold you plus bots, and offline members have to be removed
  first.
- The core's own lock reasons still apply: heroic lockouts, keys, attunement
  quests and item level. Too-high-level locks are always ignored. To ignore
  others, list their codes in `CompleteRDF.IgnoreLockReasons`.
- Alts picked for a slot are logged out at the end of the run, like pool bots
  (`CompleteRDF.ReleaseFillBots`). Only the alt's active spec is considered.
- A run survives a logout: log back in inside the dungeon and it carries on,
  and Leave still returns you to where you queued.
- Only Leave Dungeon (or `.rdf leave`) ends a run. Pressed from outside, it
  sends you home if you're still near the portal; after a hearth you stay
  where you are. Logging out while outside ends the run.
- `complete_rdf_dungeon_override` (world DB) can hide a dungeon or move its
  entrance. It ships with the UBRS entrance at the Dragonspine Door.

## License

AGPL-3.0. See [LICENSE](LICENSE).
