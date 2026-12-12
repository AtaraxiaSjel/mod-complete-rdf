-- Per-dungeon overrides for mod-complete-rdf, keyed by LFGDungeons.dbc id.
--   enabled = 0 hides the dungeon from Complete RDF.
--   position_* replaces the core's lfg_dungeon_template entrance (all zero keeps the core one).

CREATE TABLE IF NOT EXISTS `complete_rdf_dungeon_override` (
  `dungeon_id` INT UNSIGNED NOT NULL,
  `enabled` TINYINT UNSIGNED NOT NULL DEFAULT 1,
  `position_x` FLOAT NOT NULL DEFAULT 0,
  `position_y` FLOAT NOT NULL DEFAULT 0,
  `position_z` FLOAT NOT NULL DEFAULT 0,
  `orientation` FLOAT NOT NULL DEFAULT 0,
  `comment` VARCHAR(255) NOT NULL DEFAULT '',
  PRIMARY KEY (`dungeon_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Upper Blackrock Spire has no lfg_dungeon_template row, so the core falls back to the shared
-- LBRS portal. Land the party in the hall facing the Dragonspine Door instead (the start point
-- mod-dungeon-clear uses for UBRS runs).
DELETE FROM `complete_rdf_dungeon_override` WHERE `dungeon_id` = 44;
INSERT INTO `complete_rdf_dungeon_override` (`dungeon_id`, `enabled`, `position_x`, `position_y`, `position_z`, `orientation`, `comment`) VALUES
(44, 1, 105, -320, 65.5, 0.041, 'Upper Blackrock Spire - Dragonspine Door');
