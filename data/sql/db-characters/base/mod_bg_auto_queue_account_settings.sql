CREATE TABLE IF NOT EXISTS `mod_bg_auto_queue_account_settings` (
    `account_id` INT UNSIGNED NOT NULL,
    `opted_out` TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`account_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
