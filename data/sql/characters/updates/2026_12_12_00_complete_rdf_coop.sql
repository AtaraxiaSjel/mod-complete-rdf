-- Upgrade script for existing mod-complete-rdf installations upgrading to co-op support.
-- Uses dynamic SQL via information_schema so it works on both MySQL 8.x and MariaDB
-- and remains safe on fresh installations.

CREATE TABLE IF NOT EXISTS `complete_rdf_run` (
  `guid` INT UNSIGNED NOT NULL,
  `run_id` BIGINT UNSIGNED NOT NULL DEFAULT 0,
  `is_leader` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `dungeon_id` INT UNSIGNED NOT NULL,
  `random_queue` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `difficulty_tier` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `map_id` SMALLINT UNSIGNED NOT NULL,
  `instance_id` INT UNSIGNED NOT NULL DEFAULT 0,
  `return_map` SMALLINT UNSIGNED NOT NULL,
  `return_x` FLOAT NOT NULL,
  `return_y` FLOAT NOT NULL,
  `return_z` FLOAT NOT NULL,
  `return_o` FLOAT NOT NULL,
  `prev_difficulty` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `completed` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `fill_bots` TEXT NOT NULL,
  `owned_alts` VARCHAR(512) NOT NULL DEFAULT '',
  PRIMARY KEY (`guid`),
  KEY `idx_complete_rdf_run_id` (`run_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

SET @db := DATABASE();

SET @sql := (
  SELECT IF(
    EXISTS(
      SELECT 1 FROM information_schema.COLUMNS
      WHERE TABLE_SCHEMA = @db AND TABLE_NAME = 'complete_rdf_run' AND COLUMN_NAME = 'run_id'
    ),
    'SELECT 1',
    'ALTER TABLE `complete_rdf_run` ADD COLUMN `run_id` BIGINT UNSIGNED NOT NULL DEFAULT 0 AFTER `guid`'
  )
);
PREPARE stmt FROM @sql;
EXECUTE stmt;
DEALLOCATE PREPARE stmt;

SET @sql := (
  SELECT IF(
    EXISTS(
      SELECT 1 FROM information_schema.COLUMNS
      WHERE TABLE_SCHEMA = @db AND TABLE_NAME = 'complete_rdf_run' AND COLUMN_NAME = 'is_leader'
    ),
    'SELECT 1',
    'ALTER TABLE `complete_rdf_run` ADD COLUMN `is_leader` TINYINT UNSIGNED NOT NULL DEFAULT 0 AFTER `run_id`'
  )
);
PREPARE stmt FROM @sql;
EXECUTE stmt;
DEALLOCATE PREPARE stmt;

SET @sql := (
  SELECT IF(
    EXISTS(
      SELECT 1 FROM information_schema.COLUMNS
      WHERE TABLE_SCHEMA = @db AND TABLE_NAME = 'complete_rdf_run' AND COLUMN_NAME = 'difficulty_tier'
    ),
    'SELECT 1',
    'ALTER TABLE `complete_rdf_run` ADD COLUMN `difficulty_tier` TINYINT UNSIGNED NOT NULL DEFAULT 0 AFTER `random_queue`'
  )
);
PREPARE stmt FROM @sql;
EXECUTE stmt;
DEALLOCATE PREPARE stmt;

SET @sql := (
  SELECT IF(
    EXISTS(
      SELECT 1 FROM information_schema.COLUMNS
      WHERE TABLE_SCHEMA = @db AND TABLE_NAME = 'complete_rdf_run' AND COLUMN_NAME = 'owned_alts'
    ),
    'SELECT 1',
    'ALTER TABLE `complete_rdf_run` ADD COLUMN `owned_alts` VARCHAR(512) NOT NULL DEFAULT '''' AFTER `fill_bots`'
  )
);
PREPARE stmt FROM @sql;
EXECUTE stmt;
DEALLOCATE PREPARE stmt;

SET @sql := (
  SELECT IF(
    EXISTS(
      SELECT 1 FROM information_schema.STATISTICS
      WHERE TABLE_SCHEMA = @db AND TABLE_NAME = 'complete_rdf_run' AND INDEX_NAME = 'idx_complete_rdf_run_id'
    ),
    'SELECT 1',
    'ALTER TABLE `complete_rdf_run` ADD KEY `idx_complete_rdf_run_id` (`run_id`)'
  )
);
PREPARE stmt FROM @sql;
EXECUTE stmt;
DEALLOCATE PREPARE stmt;
