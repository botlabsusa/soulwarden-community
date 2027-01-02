#include "state/store.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <random>
#include <utility>

#include <sqlite3.h>

#include "core/logging/log.h"
#include "state/character_name.h"

namespace soulwarden::backend::state {
namespace {

constexpr int kSchemaVersion = 36;

constexpr const char* kMigration28GuestAccounts = R"sql(
CREATE TABLE IF NOT EXISTS guest_accounts(
    account_id INTEGER PRIMARY KEY AUTOINCREMENT,
    username TEXT NOT NULL UNIQUE COLLATE NOCASE,
    password_hash TEXT NOT NULL,
    steam_id TEXT NOT NULL UNIQUE,
    display_name TEXT NOT NULL DEFAULT '',
    enabled INTEGER NOT NULL DEFAULT 1,
    created_ns INTEGER NOT NULL DEFAULT 0,
    last_login_ns INTEGER NOT NULL DEFAULT 0
);
)sql";

/**
 * Stage B (Aeternum parity): the Styleselector / transmog appearances that a character collected by having the gear.
 * One row is one appearance (the CRC-32 of the lower-case ArmorAppearanceM or ArmorAppearanceF name of the item catalog).
 * A row that is there stays: a grant again changes nothing.
 */
constexpr const char* kMigration29TransmogUnlocks = R"sql(
CREATE TABLE IF NOT EXISTS character_transmog_unlocks (
    character_id TEXT NOT NULL,
    appearance_crc INTEGER NOT NULL,
    item_id TEXT NOT NULL DEFAULT '',
    unlocked_at TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (character_id, appearance_crc)
);
)sql";

/** Phase 5B (schema version 30): per-character unlocked mounts and active mount / daily feed state. */
constexpr const char* kMigration30Mounts = R"sql(
CREATE TABLE IF NOT EXISTS character_mounts (
    character_id TEXT NOT NULL,
    mount_id TEXT NOT NULL,
    mount_name TEXT NOT NULL DEFAULT '',
    mount_type TEXT NOT NULL DEFAULT 'Horse',
    unlocked_at TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (character_id, mount_id)
);
CREATE TABLE IF NOT EXISTS character_mount_state (
    character_id TEXT PRIMARY KEY,
    active_mount_id TEXT NOT NULL DEFAULT '',
    daily_feeds INTEGER NOT NULL DEFAULT 0,
    feed_day TEXT NOT NULL DEFAULT ''
);
)sql";

/** Phase 5E (schema version 31): the travel places (spirit shrines and inns) that a character discovered. */
constexpr const char* kMigration31DiscoveredPlaces = R"sql(
CREATE TABLE IF NOT EXISTS character_discovered_places (
    character_id TEXT NOT NULL,
    place_id TEXT NOT NULL,
    kind TEXT NOT NULL,
    discovered_at_ns INTEGER NOT NULL,
    PRIMARY KEY (character_id, place_id)
);
)sql";

/** Phase 8A (schema version 32): Trade Skill Aptitude progress and daily Gypsum drop windows. */
constexpr const char* kMigration32AptitudeAndGypsum = R"sql(
CREATE TABLE IF NOT EXISTS character_aptitude (
    character_id TEXT NOT NULL,
    skill_id TEXT NOT NULL,
    aptitude_level INTEGER NOT NULL DEFAULT 0,
    aptitude_notch INTEGER NOT NULL DEFAULT 0,
    aptitude_xp INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, skill_id)
);
CREATE TABLE IF NOT EXISTS character_gypsum_daily (
    character_id TEXT NOT NULL,
    gypsum_id TEXT NOT NULL,
    count INTEGER NOT NULL DEFAULT 0,
    window_start_ms INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, gypsum_id)
);
)sql";

/** Phase 9B (schema version 33): Daily Soul Trial per-character per-UTC-day reward claim lockouts. */
constexpr const char* kMigration33DailySoulTrials = R"sql(
CREATE TABLE IF NOT EXISTS character_daily_trial_claims (
    character_id TEXT NOT NULL,
    trial_mode_id TEXT NOT NULL,
    utc_day INTEGER NOT NULL,
    claimed_at_ms INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, trial_mode_id, utc_day)
);
)sql";

/** Phase 10A (schema version 34): the equipped title and the camp bind (respawn point) of a character. */
constexpr const char* kMigration34TitlesAndCampBinds = R"sql(
CREATE TABLE IF NOT EXISTS character_titles (
    character_id TEXT PRIMARY KEY,
    title_id TEXT NOT NULL,
    equipped_at_ms INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS character_camp_binds (
    character_id TEXT PRIMARY KEY,
    camp_key TEXT NOT NULL,
    x REAL NOT NULL,
    y REAL NOT NULL,
    z REAL NOT NULL,
    bound_at_ms INTEGER NOT NULL DEFAULT 0
);
)sql";

/** Phase 20B-3: the latest client settings payload of each character and message type (2515 PlayerSettings, 4272 Traversal). */
constexpr const char* kMigration35ClientSettings = R"sql(
CREATE TABLE IF NOT EXISTS character_client_settings (
    character_id TEXT NOT NULL,
    message_type INTEGER NOT NULL,
    payload BLOB NOT NULL,
    updated_at_ms INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, message_type)
);
)sql";

constexpr const char* kMigration36FriendsAndBlocks = R"sql(
CREATE TABLE IF NOT EXISTS character_friends (
    character_id TEXT NOT NULL,
    friend_character_id TEXT NOT NULL,
    created_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, friend_character_id)
);
CREATE TABLE IF NOT EXISTS character_friend_invites (
    sender_character_id TEXT NOT NULL,
    recipient_character_id TEXT NOT NULL,
    created_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (sender_character_id, recipient_character_id)
);
CREATE TABLE IF NOT EXISTS character_blocks (
    character_id TEXT NOT NULL,
    blocked_character_id TEXT NOT NULL,
    created_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, blocked_character_id)
);
)sql";

/** Stage B: the columns of the rested experience pool of a character (idempotent: a column that is there is not added again). */
constexpr std::array<std::pair<const char*, const char*>, 3> kMigration29RestedColumns{{
    {"rested_xp", "ALTER TABLE character_progress ADD COLUMN rested_xp INTEGER NOT NULL DEFAULT 0;"},
    {"last_logout_at", "ALTER TABLE character_progress ADD COLUMN last_logout_at INTEGER NOT NULL DEFAULT 0;"},
    {"last_logout_in_sanctuary", "ALTER TABLE character_progress ADD COLUMN last_logout_in_sanctuary INTEGER NOT NULL DEFAULT 0;"},
}};

constexpr const char* kMigration1 = R"sql(
CREATE TABLE IF NOT EXISTS backend_metadata(
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS characters(
    character_id TEXT PRIMARY KEY,
    persona_id TEXT NOT NULL,
    world_id TEXT NOT NULL,
    name TEXT NOT NULL,
    created_date TEXT NOT NULL,
    modified_date TEXT NOT NULL,
    ftue_completed INTEGER NOT NULL DEFAULT 0,
    creation_params TEXT NOT NULL DEFAULT '',
    deleted_date TEXT
);
CREATE UNIQUE INDEX IF NOT EXISTS characters_active_name
    ON characters(name COLLATE NOCASE) WHERE deleted_date IS NULL;
)sql";

/** Version 2: the last position of a character in the world. Null until the first save. */
constexpr const char* kMigration2 = R"sql(
ALTER TABLE characters ADD COLUMN position_x REAL;
ALTER TABLE characters ADD COLUMN position_y REAL;
ALTER TABLE characters ADD COLUMN position_z REAL;
)sql";

/**
 * Version 3: player accounts. The Steam id of a login selects the account, and the persona id
 * of the account is the owner key of a character (characters.persona_id). A database from
 * before this version has one persona with a constant id and no Steam id: it becomes an
 * account that the first login takes. The statement does not name that id: it takes the
 * persona of the characters that the database has (the oldest one).
 */
constexpr const char* kMigration3 = R"sql(
CREATE TABLE IF NOT EXISTS accounts(
    persona_id TEXT PRIMARY KEY,
    account_id TEXT NOT NULL UNIQUE,
    steam_id TEXT UNIQUE,
    persona_name TEXT NOT NULL DEFAULT '',
    created_date TEXT NOT NULL,
    last_login_date TEXT NOT NULL DEFAULT ''
);
INSERT OR IGNORE INTO accounts(persona_id, account_id, created_date)
    SELECT persona_id, 'account-0001', MIN(created_date)
    FROM characters GROUP BY persona_id ORDER BY MIN(created_date), persona_id LIMIT 1;
CREATE INDEX IF NOT EXISTS characters_persona ON characters(persona_id);
)sql";

/**
 * Version 4: the archetype that the user selected in the character creation of the client
 * (the backstory name of the creation data). Empty for a character that the backend seeded.
 */
constexpr const char* kMigration4 = R"sql(
ALTER TABLE characters ADD COLUMN archetype TEXT NOT NULL DEFAULT '';
)sql";

/**
 * Version 5: the items and the currencies of a character. One row is one item instance (one
 * stack in one slot of a container), with the character id as the owner key. A slot of a
 * container has one item at most. The container 1 is the bag, and the container 2 is the
 * paperdoll (the equipment, from stage 1.4 on: the same table, thus no new version).
 */
constexpr const char* kMigration5 = R"sql(
CREATE TABLE IF NOT EXISTS items(
    instance_id TEXT PRIMARY KEY,
    character_id TEXT NOT NULL,
    container INTEGER NOT NULL,
    slot INTEGER NOT NULL,
    item_id TEXT NOT NULL,
    quantity INTEGER NOT NULL,
    gear_score INTEGER NOT NULL DEFAULT 0,
    durability INTEGER NOT NULL DEFAULT 0,
    max_durability INTEGER NOT NULL DEFAULT 0,
    flags INTEGER NOT NULL DEFAULT 0,
    chrono INTEGER NOT NULL DEFAULT 0
);
CREATE UNIQUE INDEX IF NOT EXISTS items_place ON items(character_id, container, slot);
CREATE TABLE IF NOT EXISTS currencies(
    character_id TEXT NOT NULL,
    currency_id TEXT NOT NULL,
    amount INTEGER NOT NULL,
    PRIMARY KEY(character_id, currency_id)
);
)sql";

/**
 * Version 6: the progression of a character. One row of `character_progress` has the level,
 * the experience, and the points that the character spent on each attribute. The other tables
 * have the weapon masteries and the trade skills (`progressions`), the nodes of the weapon
 * trees (`ability_nodes`), and the ability bars (`ability_bars`). Each row has the character
 * id as its owner key. An id is the id on the wire (the CRC-32 of the lower-case id text of
 * the game table); the column `name` has that text for a reader of the database.
 */
constexpr const char* kMigration6 = R"sql(
CREATE TABLE IF NOT EXISTS character_progress(
    character_id TEXT PRIMARY KEY,
    level INTEGER NOT NULL DEFAULT 1,
    experience INTEGER NOT NULL DEFAULT 0,
    constitution INTEGER NOT NULL DEFAULT 0,
    focus INTEGER NOT NULL DEFAULT 0,
    strength INTEGER NOT NULL DEFAULT 0,
    dexterity INTEGER NOT NULL DEFAULT 0,
    intelligence INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS progressions(
    character_id TEXT NOT NULL,
    progression_id INTEGER NOT NULL,
    name TEXT NOT NULL DEFAULT '',
    rank INTEGER NOT NULL DEFAULT 0,
    points INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(character_id, progression_id)
);
CREATE TABLE IF NOT EXISTS ability_nodes(
    character_id TEXT NOT NULL,
    pool_id INTEGER NOT NULL,
    node_id INTEGER NOT NULL,
    name TEXT NOT NULL DEFAULT '',
    level INTEGER NOT NULL DEFAULT 1,
    PRIMARY KEY(character_id, pool_id, node_id)
);
CREATE TABLE IF NOT EXISTS ability_bars(
    character_id TEXT NOT NULL,
    table_id INTEGER NOT NULL,
    slot INTEGER NOT NULL,
    ability_id INTEGER NOT NULL,
    name TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, table_id, slot)
);
)sql";

/**
 * Version 7 (stage 1.3b): the perks of an item instance. One column for each of the five perk places of
 * the instance on the wire, with the PerkID text of the perk (not the index on the wire, which comes
 * from the perk data at each load); an empty text is no perk. A row of an older version has no perk.
 */
constexpr const char* kMigration7 = R"sql(
ALTER TABLE items ADD COLUMN perk1 TEXT NOT NULL DEFAULT '';
ALTER TABLE items ADD COLUMN perk2 TEXT NOT NULL DEFAULT '';
ALTER TABLE items ADD COLUMN perk3 TEXT NOT NULL DEFAULT '';
ALTER TABLE items ADD COLUMN perk4 TEXT NOT NULL DEFAULT '';
ALTER TABLE items ADD COLUMN perk5 TEXT NOT NULL DEFAULT '';
)sql";

/**
 * Version 8 (stage 1.1b): the ownership of the DLC. `entitlements` has the entitlements of an account (the persona id is
 * the owner key; the alias is the UniqueTagID of the entitlement table of the game), `achievements` the achievements of a
 * character (the AchievementID text; the bit on the wire comes from the game data at each load), and
 * `entitlement_rewards` the rewards of an entitlement that a character got (the key of a reward that comes one time:
 * the item of a DLC pack). The backend writes a row of the grant policy of world/ownership.h; it removes no row.
 */
constexpr const char* kMigration8 = R"sql(
CREATE TABLE IF NOT EXISTS entitlements(
    persona_id TEXT NOT NULL,
    alias TEXT NOT NULL,
    source TEXT NOT NULL DEFAULT '',
    granted_date TEXT NOT NULL,
    PRIMARY KEY(persona_id, alias)
);
CREATE TABLE IF NOT EXISTS achievements(
    character_id TEXT NOT NULL,
    achievement TEXT NOT NULL,
    granted_date TEXT NOT NULL,
    PRIMARY KEY(character_id, achievement)
);
CREATE TABLE IF NOT EXISTS entitlement_rewards(
    character_id TEXT NOT NULL,
    alias TEXT NOT NULL,
    granted_date TEXT NOT NULL,
    PRIMARY KEY(character_id, alias)
);
)sql";

/**
 * Version 9 (stage 3.5b.1): the loot claims of the chests. `loot_claims` has the claim of a character on a chest (the character id is
 * the owner key, the object key the placement UUID of the chest): its state (1 Rolled, 2 Looted), its generation, and its times in
 * Unix milliseconds. `loot_claim_items` has the items of a rolled claim that the character did not get yet (a full bag: the roll is
 * kept, docs/systems/chests.md).
 */
constexpr const char* kMigration9 = R"sql(
CREATE TABLE IF NOT EXISTS loot_claims(
    character_id TEXT NOT NULL,
    object_key TEXT NOT NULL,
    state INTEGER NOT NULL,
    generation INTEGER NOT NULL,
    rolled_at INTEGER NOT NULL,
    looted_at INTEGER NOT NULL DEFAULT 0,
    reset_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(character_id, object_key)
);
CREATE TABLE IF NOT EXISTS loot_claim_items(
    character_id TEXT NOT NULL,
    object_key TEXT NOT NULL,
    position INTEGER NOT NULL,
    item_id TEXT NOT NULL,
    quantity INTEGER NOT NULL,
    gear_score INTEGER,
    perk1 TEXT NOT NULL DEFAULT '',
    perk2 TEXT NOT NULL DEFAULT '',
    perk3 TEXT NOT NULL DEFAULT '',
    perk4 TEXT NOT NULL DEFAULT '',
    perk5 TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, object_key, position)
);
)sql";

/**
 * Version 10 (stage 3.5b.2): the loot bags. `loot_bags` has the part of a bag of each receiver (the character id is the owner key, the bag
 * key the durable id of the bag): its kind (1 AILoot, 5 Discarded), its source, its place, the rarity of the part, and its times in Unix
 * milliseconds. `loot_bag_items` has the item instances of the part (the instance id, the item, the quantity, the gear score, the
 * durability, the flags, the order counter, the perks), in the sequence of the list. A part with no item row: the receiver took each item.
 */
constexpr const char* kMigration10 = R"sql(
CREATE TABLE IF NOT EXISTS loot_bags(
    character_id TEXT NOT NULL,
    bag_key TEXT NOT NULL,
    kind INTEGER NOT NULL,
    source TEXT NOT NULL DEFAULT '',
    position_x REAL NOT NULL,
    position_y REAL NOT NULL,
    position_z REAL NOT NULL,
    rarity INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL,
    PRIMARY KEY(character_id, bag_key)
);
CREATE TABLE IF NOT EXISTS loot_bag_items(
    character_id TEXT NOT NULL,
    bag_key TEXT NOT NULL,
    position INTEGER NOT NULL,
    instance_id TEXT NOT NULL,
    item_id TEXT NOT NULL,
    quantity INTEGER NOT NULL,
    gear_score INTEGER NOT NULL DEFAULT 0,
    durability INTEGER NOT NULL DEFAULT 0,
    max_durability INTEGER NOT NULL DEFAULT 0,
    flags INTEGER NOT NULL DEFAULT 0,
    chrono INTEGER NOT NULL DEFAULT 0,
    perk1 TEXT NOT NULL DEFAULT '',
    perk2 TEXT NOT NULL DEFAULT '',
    perk3 TEXT NOT NULL DEFAULT '',
    perk4 TEXT NOT NULL DEFAULT '',
    perk5 TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, bag_key, position)
);
)sql";

/**
 * Version 11 (stage 2.2): the world time. `world_time` has the position of the day cycle of a world (the world key is the owner key:
 * the cycle is a value of the world, not of a character): nanoseconds from 00:00 of the cycle.
 */
constexpr const char* kMigration11 = R"sql(
CREATE TABLE IF NOT EXISTS world_time(
    world_key TEXT PRIMARY KEY,
    cycle_position_ns INTEGER NOT NULL
);
)sql";

/**
 * Version 12 (stage 2.2: code review of stage 3.5b.2). The loot bags: an index on `bag_key` of each bag table (finding LB-R8: the end of a
 * bag deletes its rows by the bag key; the primary keys start with the character id, and with no index each end scans the rows of each
 * other bag), and the column `emptied_at` of `loot_bags` (finding LB-R9: the absolute fast end of an empty bag in Unix milliseconds; 0:
 * none).
 */
constexpr const char* kMigration12LootBags = R"sql(
CREATE INDEX IF NOT EXISTS loot_bags_bag_key ON loot_bags(bag_key);
CREATE INDEX IF NOT EXISTS loot_bag_items_bag_key ON loot_bag_items(bag_key);
ALTER TABLE loot_bags ADD COLUMN emptied_at INTEGER NOT NULL DEFAULT 0;
)sql";

/**
 * Version 13 (stage 3.6a: gathering, docs/systems/gathering.md). The run clock of the world (`run_ns` of `world_time`: the time that the
 * backend ran, with the cycle position; a stop of the backend stops it, as the cycle), and the depleted gathering nodes of the world
 * (`gathering_nodes`: one row for each node that waits for its respawn; the respawn on the run clock: the downtime does not count).
 */
constexpr const char* kMigration13Gathering = R"sql(
ALTER TABLE world_time ADD COLUMN run_ns INTEGER NOT NULL DEFAULT 0;
CREATE TABLE IF NOT EXISTS gathering_nodes(
    node_key TEXT PRIMARY KEY,
    source TEXT NOT NULL,
    row_id TEXT NOT NULL,
    generation INTEGER NOT NULL,
    respawn_run_ns INTEGER NOT NULL,
    depleted_at INTEGER NOT NULL
);
)sql";

/**
 * Version 14 (stage 3.7b: refining and the reward progress, docs/systems/crafting.md). The cooldown of each recipe of a character
 * (`craft_cooldowns`: the crafts in the window and its end on the run clock of the world, as the respawn of a gathering node).
 */
constexpr const char* kMigration14CraftCooldowns = R"sql(
CREATE TABLE IF NOT EXISTS craft_cooldowns(
    character_id TEXT NOT NULL,
    recipe TEXT NOT NULL,
    used INTEGER NOT NULL,
    end_run_ns INTEGER NOT NULL,
    PRIMARY KEY(character_id, recipe)
);
)sql";

/**
 * Version 15 (stage 1.8a: the quests, docs/systems/quests.md; research quest-engine.md Q2). The quests of a character
 * (`character_quests`: the instance id as an 8-byte blob, big-endian: a full u64 with no sign; the objective, the time of the grant on the
 * wall clock in Unix nanoseconds, the territory, the parent, the source), their tasks (`character_quest_tasks`: the index, the task id and
 * CRC-32, the progress, the state, the start of a timer), the pins (`character_quest_pins`), the one-time grants
 * (`character_quest_grants`: the start objective of a territory or of a backstory template), and the undo of the achievement actions
 * (`character_quest_undo`). The achievement state of a character stays in `achievements` (stage 1.1b).
 */
constexpr const char* kMigration15Quests = R"sql(
CREATE TABLE IF NOT EXISTS character_quests(
    character_id TEXT NOT NULL,
    instance_id BLOB NOT NULL,
    objective TEXT NOT NULL,
    objective_crc INTEGER NOT NULL,
    accept_ns INTEGER NOT NULL,
    origin_territory INTEGER NOT NULL DEFAULT 0,
    parent_instance BLOB,
    source TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, instance_id)
);
CREATE TABLE IF NOT EXISTS character_quest_tasks(
    character_id TEXT NOT NULL,
    instance_id BLOB NOT NULL,
    task_index INTEGER NOT NULL,
    task TEXT NOT NULL,
    task_crc INTEGER NOT NULL,
    progress INTEGER NOT NULL,
    state INTEGER NOT NULL,
    start_ns INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(character_id, instance_id, task_index)
);
CREATE TABLE IF NOT EXISTS character_quest_pins(
    character_id TEXT NOT NULL,
    ordinal INTEGER NOT NULL,
    instance_id BLOB NOT NULL,
    PRIMARY KEY(character_id, ordinal)
);
CREATE TABLE IF NOT EXISTS character_quest_grants(
    character_id TEXT NOT NULL,
    source TEXT NOT NULL,
    grant_key TEXT NOT NULL,
    objective TEXT NOT NULL,
    state TEXT NOT NULL,
    instance_id BLOB,
    PRIMARY KEY(character_id, source, grant_key)
);
CREATE TABLE IF NOT EXISTS character_quest_undo(
    character_id TEXT NOT NULL,
    instance_id BLOB NOT NULL,
    task_index INTEGER NOT NULL,
    action TEXT NOT NULL,
    achievement TEXT NOT NULL,
    PRIMARY KEY(character_id, instance_id, task_index)
);
)sql";

/**
 * Version 16 (stage 1.8c: docs/systems/quests.md). The items that an AwardOnlyOnce task of an objective gave (`character_quest_awards`:
 * the objective id, the task index, the number of items; client 0x825EEF0, 0x825F8F0): a reset keeps the row, an abandon removes it.
 */
constexpr const char* kMigration16QuestAwards = R"sql(
CREATE TABLE IF NOT EXISTS character_quest_awards(
    character_id TEXT NOT NULL,
    objective TEXT NOT NULL,
    task_index INTEGER NOT NULL,
    amount INTEGER NOT NULL,
    PRIMARY KEY(character_id, objective, task_index)
);
)sql";

/**
 * Version 17 (stage 1.8d: docs/systems/quests.md). The repeat of a completed repeatable objective with a schedule
 * (`character_quest_repeats`): the objective id, the number of its completions, the time of the last completion, and the time of the
 * reset of its completion achievement (the start of the next cycle of its schedule; world clock, Unix nanoseconds).
 */
constexpr const char* kMigration17QuestRepeats = R"sql(
CREATE TABLE IF NOT EXISTS character_quest_repeats(
    character_id TEXT NOT NULL,
    objective TEXT NOT NULL,
    completions INTEGER NOT NULL,
    completed_ns INTEGER NOT NULL,
    reset_ns INTEGER NOT NULL,
    PRIMARY KEY(character_id, objective)
);
)sql";

/**
 * Version 18 (stage QG7): the faction of a character (docs/systems/factions.md): the faction, the wall time of the last change (Unix
 * nanoseconds; 0: none), and the number of the changes. A character with no row has no faction.
 */
constexpr const char* kMigration18Factions = R"sql(
CREATE TABLE IF NOT EXISTS character_factions(
    character_id TEXT PRIMARY KEY,
    faction INTEGER NOT NULL DEFAULT 0,
    changed_ns INTEGER NOT NULL DEFAULT 0,
    changes INTEGER NOT NULL DEFAULT 0
);
)sql";

/**
 * Version 19 (stage QG6a: the mission boards, docs/systems/mission-boards.md). The mission of a quest of a board (`character_quests`:
 * the missionId, isCommunityGoal, the durable key of the provider board), and the town entries of a character (`character_mission_offers`:
 * the territory, the stored seed, the unavailable missions and the projects of that seed as lists of hexadecimal CRC-32 values).
 */
constexpr const char* kMigration19Columns[][2] = {{"mission_crc", "ALTER TABLE character_quests ADD COLUMN mission_crc INTEGER NOT NULL DEFAULT 0"},
                                                  {"community_goal", "ALTER TABLE character_quests ADD COLUMN community_goal INTEGER NOT NULL DEFAULT 0"},
                                                  {"provider", "ALTER TABLE character_quests ADD COLUMN provider TEXT NOT NULL DEFAULT ''"}};
constexpr const char* kMigration19Missions = R"sql(
CREATE TABLE IF NOT EXISTS character_mission_offers(
    character_id TEXT NOT NULL,
    territory INTEGER NOT NULL,
    seed INTEGER NOT NULL,
    unavailable TEXT NOT NULL DEFAULT '',
    previous_projects TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, territory)
);
)sql";

/**
 * Version 20 (stage QG6b: the faction boards, docs/systems/mission-boards.md). The faction board entries of a character
 * (`character_faction_offers`: the territory, the offer window, the unavailable missions as a list of hexadecimal CRC-32 values) and the uses
 * of its daily bonuses (`character_daily_bonuses`: the CRC-32 of the reward modifier, the uses, the next reset in Unix nanoseconds).
 */
constexpr const char* kMigration20FactionBoards = R"sql(
CREATE TABLE IF NOT EXISTS character_faction_offers(
    character_id TEXT NOT NULL,
    territory INTEGER NOT NULL,
    offer_window INTEGER NOT NULL,
    unavailable TEXT NOT NULL DEFAULT '',
    PRIMARY KEY(character_id, territory)
);
CREATE TABLE IF NOT EXISTS character_daily_bonuses(
    character_id TEXT NOT NULL,
    modifier INTEGER NOT NULL,
    used INTEGER NOT NULL DEFAULT 0,
    reset_ns INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(character_id, modifier)
);
)sql";

/**
 * Version 21 (stage DG1: the instances, docs/systems/instances.md): the member row of a character in an instance. The position row of the
 * character keeps the return place while the row is there; the next start of the backend removes each row (a stop ends each instance).
 */
constexpr const char* kMigration21Instances = R"sql(
CREATE TABLE IF NOT EXISTS character_instances(
    character_id TEXT PRIMARY KEY,
    instance_id INTEGER NOT NULL,
    map TEXT NOT NULL,
    return_x REAL NOT NULL,
    return_y REAL NOT NULL,
    return_z REAL NOT NULL,
    entered_ns INTEGER NOT NULL DEFAULT 0
);
)sql";

/** Version 22 (Phase 3A: Faction Armory & NPC shops): per-character purchase cooldown expiry (Unix ns) by ConversionID CRC-32. */
constexpr const char* kMigration22ShopCooldowns = R"sql(
CREATE TABLE IF NOT EXISTS character_shop_cooldowns(
    character_id TEXT NOT NULL,
    conversion_crc INTEGER NOT NULL,
    expires_ns INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(character_id, conversion_crc)
);
)sql";

/** Version 23 (Phase 3C: Player Housing, Recall to House & Trophy Buffs): owned houses and placed furniture/trophies. */
constexpr const char* kMigration23Housing = R"sql(
CREATE TABLE IF NOT EXISTS character_houses(
    house_id INTEGER PRIMARY KEY AUTOINCREMENT,
    character_id TEXT NOT NULL,
    plot_id TEXT NOT NULL,
    territory_id INTEGER NOT NULL DEFAULT 0,
    territory_name TEXT NOT NULL DEFAULT '',
    tier INTEGER NOT NULL DEFAULT 1,
    pos_x REAL NOT NULL DEFAULT 0.0,
    pos_y REAL NOT NULL DEFAULT 0.0,
    pos_z REAL NOT NULL DEFAULT 0.0,
    purchased_at_ns INTEGER NOT NULL DEFAULT 0,
    upkeep_paid_until_ns INTEGER NOT NULL DEFAULT 0,
    recall_cooldown_until_ns INTEGER NOT NULL DEFAULT 0,
    UNIQUE(character_id, plot_id)
);
CREATE TABLE IF NOT EXISTS character_house_items(
    instance_id INTEGER PRIMARY KEY AUTOINCREMENT,
    character_id TEXT NOT NULL,
    house_id INTEGER NOT NULL,
    item_id TEXT NOT NULL,
    pos_x REAL NOT NULL DEFAULT 0.0,
    pos_y REAL NOT NULL DEFAULT 0.0,
    pos_z REAL NOT NULL DEFAULT 0.0,
    rot_x REAL NOT NULL DEFAULT 0.0,
    rot_y REAL NOT NULL DEFAULT 0.0,
    rot_z REAL NOT NULL DEFAULT 0.0,
    rot_w REAL NOT NULL DEFAULT 1.0,
    is_trophy INTEGER NOT NULL DEFAULT 0,
    trophy_group TEXT NOT NULL DEFAULT '',
    trophy_buff_id TEXT NOT NULL DEFAULT ''
);
)sql";

constexpr const char* kMigration24TradingPostAndStorage = R"sql(
CREATE TABLE IF NOT EXISTS character_storage_items (
    storage_item_id INTEGER PRIMARY KEY AUTOINCREMENT,
    character_id TEXT NOT NULL,
    settlement_id INTEGER NOT NULL,
    item_id TEXT NOT NULL,
    quantity INTEGER NOT NULL DEFAULT 1,
    gear_score INTEGER NOT NULL DEFAULT 0,
    perks TEXT NOT NULL DEFAULT '',
    slot INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_character_storage_items_char_settlement
    ON character_storage_items(character_id, settlement_id);

CREATE TABLE IF NOT EXISTS trading_post_orders (
    order_id INTEGER PRIMARY KEY AUTOINCREMENT,
    seller_character_id TEXT NOT NULL DEFAULT '',
    is_synthetic INTEGER NOT NULL DEFAULT 0,
    item_id TEXT NOT NULL,
    quantity INTEGER NOT NULL DEFAULT 1,
    unit_price_cents INTEGER NOT NULL DEFAULT 100,
    listing_fee_cents INTEGER NOT NULL DEFAULT 0,
    duration_days INTEGER NOT NULL DEFAULT 14,
    created_ns INTEGER NOT NULL DEFAULT 0,
    expires_ns INTEGER NOT NULL DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'open',
    settlement_id INTEGER NOT NULL DEFAULT 12
);
CREATE INDEX IF NOT EXISTS idx_trading_post_orders_status_item
    ON trading_post_orders(status, item_id);
)sql";

constexpr const char* kMigration25TerritoryAndTownProjects = R"sql(
CREATE TABLE IF NOT EXISTS settlement_stations (
    territory_id INTEGER NOT NULL,
    station_id TEXT NOT NULL,
    tier INTEGER NOT NULL DEFAULT 5,
    updated_at TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (territory_id, station_id)
);

CREATE TABLE IF NOT EXISTS settlement_lifestyle_buffs (
    territory_id INTEGER NOT NULL,
    buff_id TEXT NOT NULL,
    active INTEGER NOT NULL DEFAULT 0,
    activated_at INTEGER NOT NULL DEFAULT 0,
    expires_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (territory_id, buff_id)
);

CREATE TABLE IF NOT EXISTS town_project_missions (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    character_id TEXT NOT NULL DEFAULT '',
    territory_id INTEGER NOT NULL,
    template_id TEXT NOT NULL,
    title TEXT NOT NULL,
    category TEXT NOT NULL,
    objective_text TEXT NOT NULL,
    target_count INTEGER NOT NULL DEFAULT 1,
    current_count INTEGER NOT NULL DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'available',
    xp_reward INTEGER NOT NULL DEFAULT 0,
    standing_reward INTEGER NOT NULL DEFAULT 0,
    coin_reward INTEGER NOT NULL DEFAULT 0,
    started_at TEXT NOT NULL DEFAULT '',
    completed_at TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_town_project_missions_char_territory_status
    ON town_project_missions(character_id, territory_id, status);
)sql";

constexpr const char* kMigration26FishingPersonalBests = R"sql(
CREATE TABLE IF NOT EXISTS character_fishing_records (
    character_id TEXT NOT NULL,
    item_id TEXT NOT NULL,
    best_weight_grams INTEGER NOT NULL DEFAULT 0,
    catch_count INTEGER NOT NULL DEFAULT 0,
    last_caught_at INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (character_id, item_id)
);
CREATE INDEX IF NOT EXISTS idx_character_fishing_records_weight
    ON character_fishing_records(best_weight_grams DESC);
)sql";

/** The tables whose rows have a character id as the owner key: the rows go with the character. */
constexpr const char* kCharacterTables[] = {"items",        "currencies",          "character_progress", "progressions",
                                            "ability_nodes", "ability_bars",        "achievements",       "entitlement_rewards",
                                            "loot_claims",   "loot_claim_items",    "loot_bags",          "loot_bag_items",
                                            "craft_cooldowns", "character_quests",  "character_quest_tasks", "character_quest_pins",
                                            "character_quest_grants", "character_quest_undo", "character_quest_awards",
                                            "character_quest_repeats", "character_factions", "character_mission_offers",
                                            "character_faction_offers", "character_daily_bonuses", "character_instances", "character_shop_cooldowns", "character_houses", "character_house_items", "character_storage_items", "town_project_missions", "character_fishing_records", "character_transmog_unlocks", "character_mounts", "character_mount_state", "character_discovered_places", "character_aptitude", "character_gypsum_daily", "character_daily_trial_claims", "character_titles", "character_camp_binds"};

struct Statement {
    sqlite3_stmt* handle{nullptr};
    Statement(sqlite3* database, const char* sql) {
        sqlite3_prepare_v2(database, sql, -1, &handle, nullptr);
    }
    ~Statement() {
        sqlite3_finalize(handle);
    }
    void bind(int index, const std::string& value) const {
        sqlite3_bind_text(handle, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    }
};

std::string column_text(sqlite3_stmt* statement, int index) {
    const unsigned char* text = sqlite3_column_text(statement, index);
    return text != nullptr ? reinterpret_cast<const char*>(text) : std::string{};
}

Character read_character(sqlite3_stmt* statement) {
    Character character;
    character.characterId = column_text(statement, 0);
    character.personaId = column_text(statement, 1);
    character.worldId = column_text(statement, 2);
    character.name = column_text(statement, 3);
    character.createdDate = column_text(statement, 4);
    character.modifiedDate = column_text(statement, 5);
    character.ftueCompleted = sqlite3_column_int(statement, 6) != 0;
    character.creationParams = column_text(statement, 7);
    if (sqlite3_column_type(statement, 8) != SQLITE_NULL) {
        character.position = WorldPosition{static_cast<float>(sqlite3_column_double(statement, 8)),
                                           static_cast<float>(sqlite3_column_double(statement, 9)),
                                           static_cast<float>(sqlite3_column_double(statement, 10))};
    }
    character.archetype = column_text(statement, 11);
    return character;
}

/** The 8-byte big-endian blob of a quest instance id (a full u64: SQLite integers have a sign). */
std::array<std::uint8_t, 8> instance_blob(std::uint64_t value) {
    std::array<std::uint8_t, 8> bytes{};
    for (int index = 7; index >= 0; --index) {
        bytes[static_cast<std::size_t>(index)] = static_cast<std::uint8_t>(value & 0xFF);
        value >>= 8;
    }
    return bytes;
}

void bind_instance(sqlite3_stmt* statement, int index, std::uint64_t value) {
    const std::array<std::uint8_t, 8> bytes = instance_blob(value);
    sqlite3_bind_blob(statement, index, bytes.data(), static_cast<int>(bytes.size()), SQLITE_TRANSIENT);
}

/** @return The instance id of an 8-byte blob column, or 0 for another value. */
std::uint64_t column_instance(sqlite3_stmt* statement, int index) {
    if (sqlite3_column_type(statement, index) != SQLITE_BLOB || sqlite3_column_bytes(statement, index) != 8) {
        return 0;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, index));
    std::uint64_t value = 0;
    for (int part = 0; part < 8; ++part) {
        value = (value << 8) | bytes[part];
    }
    return value;
}

constexpr const char* kCharacterColumns =
    "character_id, persona_id, world_id, name, created_date, modified_date, ftue_completed, creation_params, "
    "position_x, position_y, position_z, archetype";

Account read_account(sqlite3_stmt* statement) {
    Account account;
    account.personaId = column_text(statement, 0);
    account.accountId = column_text(statement, 1);
    account.steamId = column_text(statement, 2);
    account.personaName = column_text(statement, 3);
    account.createdDate = column_text(statement, 4);
    account.lastLoginDate = column_text(statement, 5);
    return account;
}

constexpr const char* kAccountColumns =
    "persona_id, account_id, steam_id, persona_name, created_date, last_login_date";

} // namespace

Store::~Store() {
    if (m_database != nullptr) {
        sqlite3_close(m_database);
    }
}

bool Store::execute(const char* sql) {
    char* message = nullptr;
    if (sqlite3_exec(m_database, sql, nullptr, nullptr, &message) != SQLITE_OK) {
        log::write("store: SQL failed: %s", message != nullptr ? message : "unknown");
        sqlite3_free(message);
        return false;
    }
    return true;
}

bool Store::begin_write() {
    // In a batch the write is a savepoint of its transaction (Store::Batch).
    return execute(m_batch > 0 ? "SAVEPOINT store_write" : "BEGIN IMMEDIATE");
}

bool Store::end_write(bool ok) {
    if (m_batch > 0) {
        if (ok && execute("RELEASE store_write")) {
            return true;
        }
        (void)execute("ROLLBACK TO store_write");
        (void)execute("RELEASE store_write");
        return false;
    }
    if (ok && execute("COMMIT")) {
        return true;
    }
    (void)execute("ROLLBACK");
    return false;
}

Store::Batch::Batch(Store& store) : m_store(store) {
    m_store.m_mutex.lock();
    m_open = m_store.m_database != nullptr && m_store.execute("BEGIN IMMEDIATE");
    if (m_open) {
        ++m_store.m_batch;
    }
}

Store::Batch::~Batch() {
    if (m_open && !m_done) {
        --m_store.m_batch;
        (void)m_store.execute("ROLLBACK");
    }
    m_store.m_mutex.unlock();
}

bool Store::Batch::commit() {
    if (!m_open || m_done) {
        return false;
    }
    m_done = true;
    --m_store.m_batch;
    if (m_store.execute("COMMIT")) {
        return true;
    }
    (void)m_store.execute("ROLLBACK");
    return false;
}

bool Store::open(const std::string& path) {
    std::lock_guard lock(m_mutex);
    if (sqlite3_open(path.c_str(), &m_database) != SQLITE_OK) {
        log::write("store: cannot open %s", path.c_str());
        return false;
    }
    sqlite3_busy_timeout(m_database, 5000);
    return execute("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;") && migrate();
}

bool Store::migrate() {
    int version = 0;
    {
        Statement statement(m_database, "PRAGMA user_version");
        if (sqlite3_step(statement.handle) == SQLITE_ROW) {
            version = sqlite3_column_int(statement.handle, 0);
        }
    }
    if (version > kSchemaVersion) {
        log::write("store: database schema %d is newer than this backend (%d)", version, kSchemaVersion);
        return false;
    }
    if (version < 1) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration1) || !execute("PRAGMA user_version=1")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 2) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration2) || !execute("PRAGMA user_version=2")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 3) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration3) || !execute("PRAGMA user_version=3")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 4) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration4) || !execute("PRAGMA user_version=4")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 5) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration5) || !execute("PRAGMA user_version=5")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 6) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration6) || !execute("PRAGMA user_version=6")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 7) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration7) || !execute("PRAGMA user_version=7")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 8) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration8) || !execute("PRAGMA user_version=8")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 9) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration9) || !execute("PRAGMA user_version=9")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 10) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration10) || !execute("PRAGMA user_version=10")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 11) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration11) || !execute("PRAGMA user_version=11")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 12) {
        // Stage 2.2, the corrections of the code review of stage 3.5b.2 (findings LB-R8, LB-R9): the bag indexes and the fast end of a bag.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration12LootBags) || !execute("PRAGMA user_version=12")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 13) {
        // Stage 3.6a: the run clock of the world and the depleted gathering nodes.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration13Gathering) || !execute("PRAGMA user_version=13") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 14) {
        // Stage 3.7b: the recipe cooldowns of the characters.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration14CraftCooldowns) || !execute("PRAGMA user_version=14") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 15) {
        // Stage 1.8a: the quests of the characters.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration15Quests) || !execute("PRAGMA user_version=15") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 16) {
        // Stage 1.8c: the award rows of the quests.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration16QuestAwards) || !execute("PRAGMA user_version=16") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 17) {
        // Stage 1.8d: the repeats of the quests.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration17QuestRepeats) || !execute("PRAGMA user_version=17") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 18) {
        // Stage QG7: the factions of the characters.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration18Factions) || !execute("PRAGMA user_version=18") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 19) {
        // Stage QG6a: the missions of the boards. A column that the table has already (a database that a test made older) is not added again.
        bool ok = execute("BEGIN IMMEDIATE");
        for (const auto& [column, sql] : kMigration19Columns) {
            if (!ok) {
                break;
            }
            Statement statement(m_database, "SELECT COUNT(*) FROM pragma_table_info('character_quests') WHERE name=?1");
            statement.bind(1, column);
            const bool present = sqlite3_step(statement.handle) == SQLITE_ROW && sqlite3_column_int(statement.handle, 0) == 1;
            ok = present || execute(sql);
        }
        if (!ok || !execute(kMigration19Missions) || !execute("PRAGMA user_version=19") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 20) {
        // Stage QG6b: the faction boards and the daily bonuses.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration20FactionBoards) || !execute("PRAGMA user_version=20") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 21) {
        // Stage DG1: the member rows of the instances.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration21Instances) || !execute("PRAGMA user_version=21") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 22) {
        // Phase 3A: per-character shop purchase cooldowns.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration22ShopCooldowns) || !execute("PRAGMA user_version=22") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 23) {
        // Phase 3C: player houses and placed furniture/trophy items.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration23Housing) || !execute("PRAGMA user_version=23") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 24) {
        // Phase 4A: global cross-town storage shed items and solo trading post orders.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration24TradingPostAndStorage) || !execute("PRAGMA user_version=24") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 25) {
        // Phase 4C: Territory Planning stations, 3-day Lifestyle Buffs & Town Project Board missions.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration25TerritoryAndTownProjects) || !execute("PRAGMA user_version=25") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 26) {
        // Phase 4D: SQLite-persisted per-character fishing personal-best catch weights/records.
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration26FishingPersonalBests) || !execute("PRAGMA user_version=26") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 27) {
        // Code review High #3: preserve gear_score and perks on Trading Post orders (idempotent column checks).
        bool hasGearScore = false;
        bool hasPerks = false;
        {
            Statement info(m_database, "PRAGMA table_info(trading_post_orders)");
            while (sqlite3_step(info.handle) == SQLITE_ROW) {
                if (const unsigned char* col = sqlite3_column_text(info.handle, 1)) {
                    const std::string name = reinterpret_cast<const char*>(col);
                    if (name == "gear_score") hasGearScore = true;
                    if (name == "perks") hasPerks = true;
                }
            }
        }
        bool ok = execute("BEGIN IMMEDIATE");
        if (ok && !hasGearScore) {
            ok = execute("ALTER TABLE trading_post_orders ADD COLUMN gear_score INTEGER NOT NULL DEFAULT 0;");
        }
        if (ok && !hasPerks) {
            ok = execute("ALTER TABLE trading_post_orders ADD COLUMN perks TEXT NOT NULL DEFAULT '';");
        }
        if (!ok || !execute("PRAGMA user_version=27") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 28) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration28GuestAccounts) || !execute("PRAGMA user_version=28")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 29) {
        // Stage B (Aeternum parity): the rested experience pool with the logout metadata, and the collected transmog appearances.
        bool ok = execute("BEGIN IMMEDIATE");
        for (const auto& [column, sql] : kMigration29RestedColumns) {
            if (!ok) {
                break;
            }
            Statement statement(m_database, "SELECT COUNT(*) FROM pragma_table_info('character_progress') WHERE name=?1");
            statement.bind(1, column);
            const bool present = sqlite3_step(statement.handle) == SQLITE_ROW && sqlite3_column_int(statement.handle, 0) == 1;
            ok = present || execute(sql);
        }
        if (!ok || !execute(kMigration29TransmogUnlocks) || !execute("PRAGMA user_version=29") || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 30) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration30Mounts) || !execute("PRAGMA user_version=30")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 31) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration31DiscoveredPlaces) || !execute("PRAGMA user_version=31")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 32) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration32AptitudeAndGypsum) || !execute("PRAGMA user_version=32")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 33) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration33DailySoulTrials) || !execute("PRAGMA user_version=33")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 34) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration34TitlesAndCampBinds) || !execute("PRAGMA user_version=34")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 35) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration35ClientSettings) || !execute("PRAGMA user_version=35")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < 36) {
        if (!execute("BEGIN IMMEDIATE") || !execute(kMigration36FriendsAndBlocks) || !execute("PRAGMA user_version=36")
            || !execute("COMMIT")) {
            (void)execute("ROLLBACK");
            return false;
        }
    }
    if (version < kSchemaVersion) {
        log::write("store: database schema changed from version %d to version %d", version, kSchemaVersion);
    }
    return true;
}

std::optional<Account> Store::login_account(const std::string& steamId,
                                            const std::string& personaName,
                                            bool adoptOldAccount,
                                            AccountOrigin& origin) {
    std::lock_guard lock(m_mutex);
    if (!execute("BEGIN IMMEDIATE")) {
        return std::nullopt;
    }
    origin = AccountOrigin::found;
    bool ok = true;
    bool exists = false;
    {
        Statement statement(m_database, "SELECT 1 FROM accounts WHERE steam_id=?1");
        statement.bind(1, steamId);
        exists = sqlite3_step(statement.handle) == SQLITE_ROW;
    }
    if (!exists && adoptOldAccount) {
        Statement statement(m_database,
                            "UPDATE accounts SET steam_id=?1 WHERE persona_id="
                            "(SELECT persona_id FROM accounts WHERE steam_id IS NULL ORDER BY created_date LIMIT 1)");
        statement.bind(1, steamId);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
        if (ok && sqlite3_changes(m_database) == 1) {
            origin = AccountOrigin::adopted;
            exists = true;
        }
    }
    if (ok && !exists) {
        // The ids of a new account are random: the Steam id is then not in a service path.
        Statement statement(m_database,
                            "INSERT INTO accounts(persona_id, account_id, steam_id, created_date) "
                            "VALUES(?1,?2,?3,?4)");
        statement.bind(1, new_uuid());
        statement.bind(2, new_uuid());
        statement.bind(3, steamId);
        statement.bind(4, now_iso8601());
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
        origin = AccountOrigin::created;
    }
    if (ok) {
        Statement statement(m_database,
                            "UPDATE accounts SET persona_name=CASE WHEN ?2='' THEN persona_name ELSE ?2 END, "
                            "last_login_date=?3 WHERE steam_id=?1");
        statement.bind(1, steamId);
        statement.bind(2, personaName);
        statement.bind(3, now_iso8601());
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    std::optional<Account> account;
    if (ok) {
        const std::string sql = std::string("SELECT ") + kAccountColumns + " FROM accounts WHERE steam_id=?1";
        Statement statement(m_database, sql.c_str());
        statement.bind(1, steamId);
        if (sqlite3_step(statement.handle) == SQLITE_ROW) {
            account = read_account(statement.handle);
        }
    }
    if (!account || !execute("COMMIT")) {
        (void)execute("ROLLBACK");
        return std::nullopt;
    }
    return account;
}

std::optional<Account> Store::find_account(const std::string& personaId) {
    std::lock_guard lock(m_mutex);
    const std::string sql = std::string("SELECT ") + kAccountColumns + " FROM accounts WHERE persona_id=?1";
    Statement statement(m_database, sql.c_str());
    statement.bind(1, personaId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        return read_account(statement.handle);
    }
    return std::nullopt;
}

std::optional<Account> Store::find_account_of_steam_id(const std::string& steamId) {
    if (steamId.empty()) {
        return std::nullopt;
    }
    std::lock_guard lock(m_mutex);
    const std::string sql = std::string("SELECT ") + kAccountColumns + " FROM accounts WHERE steam_id=?1";
    Statement statement(m_database, sql.c_str());
    statement.bind(1, steamId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        return read_account(statement.handle);
    }
    return std::nullopt;
}

std::vector<Character> Store::list_characters(const std::string& personaId) {
    std::lock_guard lock(m_mutex);
    std::vector<Character> characters;
    const std::string sql = std::string("SELECT ") + kCharacterColumns
                            + " FROM characters WHERE persona_id=?1 AND deleted_date IS NULL ORDER BY created_date";
    Statement statement(m_database, sql.c_str());
    statement.bind(1, personaId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        characters.push_back(read_character(statement.handle));
    }
    return characters;
}

std::optional<Character> Store::find_character(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    const std::string sql = std::string("SELECT ") + kCharacterColumns
                            + " FROM characters WHERE character_id=?1 AND deleted_date IS NULL";
    Statement statement(m_database, sql.c_str());
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        return read_character(statement.handle);
    }
    return std::nullopt;
}

bool Store::name_in_use(const std::string& name) {
    // The compare form is made in the backend: SQLite changes the case of ASCII letters only.
    const std::string form = name_compare_form(name);
    Statement statement(m_database, "SELECT name FROM characters WHERE deleted_date IS NULL");
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        if (name_compare_form(column_text(statement.handle, 0)) == form) {
            return true;
        }
    }
    return false;
}

bool Store::character_name_exists(const std::string& name) {
    std::lock_guard lock(m_mutex);
    return name_in_use(name);
}

InsertResult Store::insert_character(const Character& character, const std::vector<ItemRow>& items, const NewCharacterRows& extra) {
    std::lock_guard lock(m_mutex);
    if (!execute("BEGIN IMMEDIATE")) {
        return InsertResult::failed;
    }
    InsertResult result = name_in_use(character.name) ? InsertResult::nameInUse : InsertResult::inserted;
    if (result == InsertResult::inserted) {
        Statement statement(m_database,
                            "INSERT INTO characters(character_id, persona_id, world_id, name, created_date, "
                            "modified_date, ftue_completed, creation_params, archetype) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)");
        statement.bind(1, character.characterId);
        statement.bind(2, character.personaId);
        statement.bind(3, character.worldId);
        statement.bind(4, character.name);
        statement.bind(5, character.createdDate);
        statement.bind(6, character.modifiedDate);
        sqlite3_bind_int(statement.handle, 7, character.ftueCompleted ? 1 : 0);
        statement.bind(8, character.creationParams);
        statement.bind(9, character.archetype);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            // The index characters_active_name refuses a name that is in use.
            if (sqlite3_extended_errcode(m_database) == SQLITE_CONSTRAINT_UNIQUE) {
                result = InsertResult::nameInUse;
            } else {
                result = InsertResult::failed;
                log::write("store: no insert of a character: %s", sqlite3_errmsg(m_database));
            }
        }
    }
    // The items that the character starts with: a character with a part of them does not stay.
    for (const ItemRow& row : items) {
        if (result != InsertResult::inserted) {
            break;
        }
        if (!insert_item(character.characterId, row)) {
            result = InsertResult::failed;
        }
    }
    // Stage 1.8a: the start position (the beach of the start quest), the archetype achievement, and the pending start grant.
    if (result == InsertResult::inserted && character.position) {
        Statement statement(m_database, "UPDATE characters SET position_x=?1, position_y=?2, position_z=?3 WHERE character_id=?4");
        sqlite3_bind_double(statement.handle, 1, character.position->x);
        sqlite3_bind_double(statement.handle, 2, character.position->y);
        sqlite3_bind_double(statement.handle, 3, character.position->z);
        statement.bind(4, character.characterId);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = InsertResult::failed;
        }
    }
    const std::string date = now_iso8601();
    for (const std::string& achievement : extra.achievements) {
        if (result != InsertResult::inserted) {
            break;
        }
        Statement statement(m_database, "INSERT OR IGNORE INTO achievements(character_id, achievement, granted_date) VALUES(?1,?2,?3)");
        statement.bind(1, character.characterId);
        statement.bind(2, achievement);
        statement.bind(3, date);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = InsertResult::failed;
        }
    }
    for (const QuestGrantRow& grant : extra.grants) {
        if (result != InsertResult::inserted) {
            break;
        }
        if (!insert_quest_grant(character.characterId, grant)) {
            result = InsertResult::failed;
        }
    }
    // Stage A: the beach arrival baseline (level and experience) of a new character.
    if (result == InsertResult::inserted && extra.progress) {
        Statement statement(m_database,
                            "INSERT INTO character_progress(character_id, level, experience, constitution, focus, "
                            "strength, dexterity, intelligence) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)");
        statement.bind(1, character.characterId);
        sqlite3_bind_int64(statement.handle, 2, extra.progress->level);
        sqlite3_bind_int64(statement.handle, 3, extra.progress->experience);
        for (std::size_t type = 0; type < extra.progress->spent.size(); ++type) {
            sqlite3_bind_int64(statement.handle, static_cast<int>(type) + 4, extra.progress->spent[type]);
        }
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = InsertResult::failed;
        }
    }
    // Stage A: the starting trade skills of the archetype and the starter weapon masteries.
    for (const SkillRows::Rank& rank : extra.ranks) {
        if (result != InsertResult::inserted) {
            break;
        }
        Statement statement(m_database,
                            "INSERT OR REPLACE INTO progressions(character_id, progression_id, name, rank, points) "
                            "VALUES(?1,?2,?3,?4,?5)");
        statement.bind(1, character.characterId);
        sqlite3_bind_int64(statement.handle, 2, rank.id);
        statement.bind(3, rank.name);
        sqlite3_bind_int64(statement.handle, 4, rank.rank);
        sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(rank.points));
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = InsertResult::failed;
        }
    }
    // Stage A: the starting coin of the beach arrival baseline.
    if (result == InsertResult::inserted && extra.coin > 0) {
        Statement statement(m_database, "INSERT INTO currencies(character_id, currency_id, amount) VALUES(?1,?2,?3)");
        statement.bind(1, character.characterId);
        statement.bind(2, kCurrencyCoin);
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(extra.coin));
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = InsertResult::failed;
        }
    }
    if (result == InsertResult::inserted && !execute("COMMIT")) {
        result = InsertResult::failed;
    }
    if (result != InsertResult::inserted) {
        (void)execute("ROLLBACK");
    }
    return result;
}

DeleteResult Store::delete_character(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (!execute("BEGIN IMMEDIATE")) {
        return DeleteResult::failed;
    }
    DeleteResult result = DeleteResult::deleted;
    {
        Statement statement(m_database, "DELETE FROM characters WHERE character_id=?1 AND deleted_date IS NULL");
        statement.bind(1, characterId);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = DeleteResult::failed;
        } else if (sqlite3_changes(m_database) != 1) {
            result = DeleteResult::notFound;
        }
    }
    // The rows that have the character as their owner key go with it.
    for (const char* table : kCharacterTables) {
        if (result != DeleteResult::deleted) {
            break;
        }
        const std::string sql = std::string("DELETE FROM ") + table + " WHERE character_id=?1";
        Statement statement(m_database, sql.c_str());
        statement.bind(1, characterId);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = DeleteResult::failed;
        }
    }
    if (result == DeleteResult::deleted) {
        Statement statement(m_database, "DELETE FROM trading_post_orders WHERE seller_character_id=?1");
        statement.bind(1, characterId);
        if (sqlite3_step(statement.handle) != SQLITE_DONE) {
            result = DeleteResult::failed;
        }
    }
    if (result == DeleteResult::failed) {
        log::write("store: no delete of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    if (result == DeleteResult::deleted && !execute("COMMIT")) {
        result = DeleteResult::failed;
    }
    if (result != DeleteResult::deleted) {
        (void)execute("ROLLBACK");
    }
    return result;
}

bool Store::set_ftue_completed(const std::string& characterId, bool completed) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "UPDATE characters SET ftue_completed=?2, modified_date=?3 WHERE character_id=?1 "
                        "AND deleted_date IS NULL");
    statement.bind(1, characterId);
    sqlite3_bind_int(statement.handle, 2, completed ? 1 : 0);
    statement.bind(3, now_iso8601());
    return sqlite3_step(statement.handle) == SQLITE_DONE && sqlite3_changes(m_database) == 1;
}

bool Store::set_character_position(const std::string& characterId, const WorldPosition& position) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "UPDATE characters SET position_x=?2, position_y=?3, position_z=?4 WHERE character_id=?1 "
                        "AND deleted_date IS NULL");
    statement.bind(1, characterId);
    sqlite3_bind_double(statement.handle, 2, position.x);
    sqlite3_bind_double(statement.handle, 3, position.y);
    sqlite3_bind_double(statement.handle, 4, position.z);
    return sqlite3_step(statement.handle) == SQLITE_DONE && sqlite3_changes(m_database) == 1;
}

namespace {

/** The columns of an item row, in the order of read_item_rows. */
constexpr const char* kItemColumns = "SELECT instance_id, container, slot, item_id, quantity, gear_score, durability, "
                                     "max_durability, flags, chrono, perk1, perk2, perk3, perk4, perk5 FROM items ";

std::vector<ItemRow> read_item_rows(const Statement& statement) {
    std::vector<ItemRow> rows;
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        ItemRow row;
        row.instanceId = column_text(statement.handle, 0);
        row.container = sqlite3_column_int(statement.handle, 1);
        row.slot = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 2));
        row.itemId = column_text(statement.handle, 3);
        row.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 4));
        row.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 5));
        row.durability = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 6));
        row.maxDurability = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 7));
        row.flags = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 8));
        row.chrono = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 9));
        for (std::size_t place = 0; place < row.perks.size(); ++place) {
            row.perks[place] = column_text(statement.handle, static_cast<int>(10 + place));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace

std::vector<ItemRow> Store::list_items(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    ++m_itemQueries;
    Statement statement(m_database, (std::string(kItemColumns) + "WHERE character_id=?1 ORDER BY container, slot").c_str());
    statement.bind(1, characterId);
    return read_item_rows(statement);
}

std::vector<ItemRow> Store::list_slots(const std::string& characterId, int container, std::uint32_t firstSlot, std::uint32_t lastSlot) {
    std::lock_guard lock(m_mutex);
    ++m_itemQueries;
    Statement statement(m_database,
                        (std::string(kItemColumns) + "WHERE character_id=?1 AND container=?2 AND slot BETWEEN ?3 AND ?4 ORDER BY slot").c_str());
    statement.bind(1, characterId);
    sqlite3_bind_int(statement.handle, 2, container);
    sqlite3_bind_int64(statement.handle, 3, firstSlot);
    sqlite3_bind_int64(statement.handle, 4, lastSlot);
    return read_item_rows(statement);
}

bool Store::write_items(const std::string& characterId,
                        const std::vector<std::string>& removed,
                        const std::vector<ItemRow>& rows,
                        std::optional<std::uint64_t> coin) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    // All rows that change go out first: a slot of a container has one row at most, and two
    // items that change places must not be in one slot at the same time.
    const auto remove = [&](const std::string& instanceId) {
        Statement statement(m_database, "DELETE FROM items WHERE instance_id=?1 AND character_id=?2");
        statement.bind(1, instanceId);
        statement.bind(2, characterId);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    };
    for (const std::string& instanceId : removed) {
        remove(instanceId);
    }
    for (const ItemRow& row : rows) {
        remove(row.instanceId);
    }
    for (const ItemRow& row : rows) {
        ok = ok && insert_item(characterId, row);
    }
    if (ok && coin) {
        Statement statement(m_database,
                            "INSERT INTO currencies(character_id, currency_id, amount) VALUES(?1,?2,?3) "
                            "ON CONFLICT(character_id, currency_id) DO UPDATE SET amount=excluded.amount");
        statement.bind(1, characterId);
        statement.bind(2, kCurrencyCoin);
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(*coin));
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!end_write(ok)) {
        return false;
    }
    return true;
}

bool Store::insert_item(const std::string& characterId, const ItemRow& row) {
    Statement statement(m_database,
                        "INSERT INTO items(instance_id, character_id, container, slot, item_id, quantity, "
                        "gear_score, durability, max_durability, flags, chrono, perk1, perk2, perk3, perk4, perk5) "
                        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16)");
    statement.bind(1, row.instanceId);
    statement.bind(2, characterId);
    sqlite3_bind_int(statement.handle, 3, row.container);
    sqlite3_bind_int64(statement.handle, 4, row.slot);
    statement.bind(5, row.itemId);
    sqlite3_bind_int64(statement.handle, 6, row.quantity);
    sqlite3_bind_int64(statement.handle, 7, row.gearScore);
    sqlite3_bind_int64(statement.handle, 8, row.durability);
    sqlite3_bind_int64(statement.handle, 9, row.maxDurability);
    sqlite3_bind_int64(statement.handle, 10, row.flags);
    sqlite3_bind_int64(statement.handle, 11, row.chrono);
    for (std::size_t place = 0; place < row.perks.size(); ++place) {
        statement.bind(static_cast<int>(12 + place), row.perks[place]);
    }
    if (sqlite3_step(statement.handle) != SQLITE_DONE) {
        // An instance id of a different character, or a slot that has an item.
        log::write("store: no write of an item of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
        return false;
    }
    return true;
}

std::uint64_t Store::currency(const std::string& characterId, const std::string& currencyId) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT amount FROM currencies WHERE character_id=?1 AND currency_id=?2");
    statement.bind(1, characterId);
    statement.bind(2, currencyId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const sqlite3_int64 amount = sqlite3_column_int64(statement.handle, 0);
        return amount < 0 ? 0 : static_cast<std::uint64_t>(amount);
    }
    return 0;
}

bool Store::set_currency(const std::string& characterId, const std::string& currencyId, std::uint64_t amount) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "INSERT INTO currencies(character_id, currency_id, amount) VALUES(?1,?2,?3) "
                        "ON CONFLICT(character_id, currency_id) DO UPDATE SET amount=excluded.amount");
    statement.bind(1, characterId);
    statement.bind(2, currencyId);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(amount));
    return sqlite3_step(statement.handle) == SQLITE_DONE;
}

ProgressRow Store::progress(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    ProgressRow row;
    Statement statement(m_database,
                        "SELECT level, experience, constitution, focus, strength, dexterity, intelligence "
                        "FROM character_progress WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const auto number = [&](int column) {
            const sqlite3_int64 value = sqlite3_column_int64(statement.handle, column);
            return value < 0 ? 0U : static_cast<std::uint32_t>(std::min<sqlite3_int64>(value, 0xFFFFFFFFLL));
        };
        row.level = std::max(number(0), 1U);
        row.experience = number(1);
        for (std::size_t type = 0; type < row.spent.size(); ++type) {
            row.spent[type] = number(static_cast<int>(type) + 2);
        }
    }
    return row;
}

bool Store::set_progress(const std::string& characterId, const ProgressRow& row, std::optional<std::uint64_t> coin) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement statement(m_database,
                            "INSERT INTO character_progress(character_id, level, experience, constitution, focus, "
                            "strength, dexterity, intelligence) VALUES(?1,?2,?3,?4,?5,?6,?7,?8) "
                            "ON CONFLICT(character_id) DO UPDATE SET level=excluded.level, "
                            "experience=excluded.experience, constitution=excluded.constitution, focus=excluded.focus, "
                            "strength=excluded.strength, dexterity=excluded.dexterity, "
                            "intelligence=excluded.intelligence");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, row.level);
        sqlite3_bind_int64(statement.handle, 3, row.experience);
        for (std::size_t type = 0; type < row.spent.size(); ++type) {
            sqlite3_bind_int64(statement.handle, static_cast<int>(type) + 4, row.spent[type]);
        }
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (ok && coin) {
        Statement statement(m_database,
                            "INSERT INTO currencies(character_id, currency_id, amount) VALUES(?1,?2,?3) "
                            "ON CONFLICT(character_id, currency_id) DO UPDATE SET amount=excluded.amount");
        statement.bind(1, characterId);
        statement.bind(2, kCurrencyCoin);
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(*coin));
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the progress of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    if (!end_write(ok)) {
        return false;
    }
    return true;
}

SkillRows Store::list_skills(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    SkillRows rows;
    const auto number = [](sqlite3_stmt* statement, int column) {
        return static_cast<std::uint32_t>(sqlite3_column_int64(statement, column));
    };
    {
        Statement statement(m_database,
                            "SELECT progression_id, name, rank, points FROM progressions WHERE character_id=?1 "
                            "ORDER BY progression_id");
        statement.bind(1, characterId);
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            SkillRows::Rank rank;
            rank.id = number(statement.handle, 0);
            rank.name = column_text(statement.handle, 1);
            rank.rank = number(statement.handle, 2);
            const sqlite3_int64 points = sqlite3_column_int64(statement.handle, 3);
            rank.points = points < 0 ? 0 : static_cast<std::uint64_t>(points);
            rows.ranks.push_back(std::move(rank));
        }
    }
    {
        Statement statement(m_database,
                            "SELECT pool_id, node_id, name, level FROM ability_nodes WHERE character_id=?1 "
                            "ORDER BY pool_id, node_id");
        statement.bind(1, characterId);
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            SkillRows::Node node;
            node.pool = number(statement.handle, 0);
            node.node = number(statement.handle, 1);
            node.name = column_text(statement.handle, 2);
            node.level = number(statement.handle, 3);
            rows.nodes.push_back(std::move(node));
        }
    }
    {
        Statement statement(m_database,
                            "SELECT table_id, slot, ability_id, name FROM ability_bars WHERE character_id=?1 "
                            "ORDER BY table_id, slot");
        statement.bind(1, characterId);
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            SkillRows::Bar bar;
            bar.table = number(statement.handle, 0);
            bar.slot = number(statement.handle, 1);
            bar.ability = number(statement.handle, 2);
            bar.name = column_text(statement.handle, 3);
            rows.bars.push_back(std::move(bar));
        }
    }
    return rows;
}

std::vector<std::string> Store::list_texts(const char* sql, const std::string& owner) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> texts;
    Statement statement(m_database, sql);
    statement.bind(1, owner);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        texts.push_back(column_text(statement.handle, 0));
    }
    return texts;
}

bool Store::insert_texts(const char* sql, const std::string& owner, const std::vector<std::string>& texts,
                         const std::string& source, std::vector<std::string>* added) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    std::vector<std::string> inserted;
    const std::string date = now_iso8601();
    for (const std::string& text : texts) {
        Statement statement(m_database, sql);
        statement.bind(1, owner);
        statement.bind(2, text);
        statement.bind(3, date);
        if (sqlite3_bind_parameter_count(statement.handle) >= 4) {
            statement.bind(4, source);
        }
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
        if (ok && sqlite3_changes(m_database) == 1) {
            inserted.push_back(text);
        }
    }
    if (!ok) {
        log::write("store: no grant for %s: %s", owner.c_str(), sqlite3_errmsg(m_database));
    }
    if (!end_write(ok)) {
        return false;
    }
    if (added != nullptr) {
        *added = std::move(inserted);
    }
    return true;
}

std::vector<std::string> Store::list_entitlements(const std::string& personaId) {
    return list_texts("SELECT alias FROM entitlements WHERE persona_id=?1 ORDER BY granted_date, alias", personaId);
}

bool Store::grant_entitlements(const std::string& personaId,
                               const std::vector<std::string>& aliases,
                               const std::string& source,
                               std::vector<std::string>* added) {
    return insert_texts("INSERT OR IGNORE INTO entitlements(persona_id, alias, granted_date, source) VALUES(?1,?2,?3,?4)",
                        personaId, aliases, source, added);
}

std::vector<std::string> Store::list_achievements(const std::string& characterId) {
    return list_texts("SELECT achievement FROM achievements WHERE character_id=?1 ORDER BY granted_date, achievement", characterId);
}

bool Store::grant_achievements(const std::string& characterId, const std::vector<std::string>& ids, std::vector<std::string>* added) {
    // One row for each id in any spelling (finding QR8A-R4): a row of a different case is the same achievement.
    return insert_texts("INSERT INTO achievements(character_id, achievement, granted_date) SELECT ?1,?2,?3 WHERE NOT EXISTS (SELECT 1 FROM "
                        "achievements WHERE character_id=?1 AND achievement=?2 COLLATE NOCASE)",
                        characterId, ids, "", added);
}

std::vector<std::string> Store::list_entitlement_rewards(const std::string& characterId) {
    return list_texts("SELECT alias FROM entitlement_rewards WHERE character_id=?1 ORDER BY granted_date, alias", characterId);
}

bool Store::record_entitlement_reward(const std::string& characterId, const std::string& alias) {
    std::vector<std::string> added;
    return insert_texts("INSERT OR IGNORE INTO entitlement_rewards(character_id, alias, granted_date) VALUES(?1,?2,?3)",
                        characterId, {alias}, "", &added)
           && added.size() == 1;
}

std::vector<LootClaimRow> Store::list_loot_claims(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<LootClaimRow> claims;
    {
        Statement statement(m_database,
                            "SELECT object_key, state, generation, rolled_at, looted_at, reset_at FROM loot_claims WHERE character_id=?1 "
                            "ORDER BY object_key");
        statement.bind(1, characterId);
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            LootClaimRow claim;
            claim.objectKey = column_text(statement.handle, 0);
            claim.state = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 1));
            claim.generation = static_cast<std::uint64_t>(sqlite3_column_int64(statement.handle, 2));
            claim.rolledAt = sqlite3_column_int64(statement.handle, 3);
            claim.lootedAt = sqlite3_column_int64(statement.handle, 4);
            claim.resetAt = sqlite3_column_int64(statement.handle, 5);
            claims.push_back(std::move(claim));
        }
    }
    Statement statement(m_database,
                        "SELECT object_key, item_id, quantity, gear_score, perk1, perk2, perk3, perk4, perk5 FROM loot_claim_items "
                        "WHERE character_id=?1 ORDER BY object_key, position");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const std::string key = column_text(statement.handle, 0);
        const auto claim = std::find_if(claims.begin(), claims.end(), [&](const LootClaimRow& row) { return row.objectKey == key; });
        if (claim == claims.end()) {
            continue; // An item row with no claim row: not a part of a claim.
        }
        ClaimItemRow item;
        item.itemId = column_text(statement.handle, 1);
        item.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 2));
        if (sqlite3_column_type(statement.handle, 3) != SQLITE_NULL) {
            item.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 3));
        }
        for (int place = 0; place < 5; ++place) {
            item.perks[static_cast<std::size_t>(place)] = column_text(statement.handle, 4 + place);
        }
        claim->items.push_back(std::move(item));
    }
    return claims;
}

bool Store::write_loot_claim(const std::string& characterId, const LootClaimRow& claim) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement statement(m_database,
                            "INSERT OR REPLACE INTO loot_claims(character_id, object_key, state, generation, rolled_at, looted_at, reset_at) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7)");
        statement.bind(1, characterId);
        statement.bind(2, claim.objectKey);
        sqlite3_bind_int64(statement.handle, 3, claim.state);
        sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(claim.generation));
        sqlite3_bind_int64(statement.handle, 5, claim.rolledAt);
        sqlite3_bind_int64(statement.handle, 6, claim.lootedAt);
        sqlite3_bind_int64(statement.handle, 7, claim.resetAt);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    {
        Statement statement(m_database, "DELETE FROM loot_claim_items WHERE character_id=?1 AND object_key=?2");
        statement.bind(1, characterId);
        statement.bind(2, claim.objectKey);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (std::size_t index = 0; index < claim.items.size() && ok; ++index) {
        const ClaimItemRow& item = claim.items[index];
        Statement statement(m_database,
                            "INSERT INTO loot_claim_items(character_id, object_key, position, item_id, quantity, gear_score, perk1, perk2, "
                            "perk3, perk4, perk5) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
        statement.bind(1, characterId);
        statement.bind(2, claim.objectKey);
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(index));
        statement.bind(4, item.itemId);
        sqlite3_bind_int64(statement.handle, 5, item.quantity);
        if (item.gearScore) {
            sqlite3_bind_int64(statement.handle, 6, *item.gearScore);
        } else {
            sqlite3_bind_null(statement.handle, 6);
        }
        for (int place = 0; place < 5; ++place) {
            statement.bind(7 + place, item.perks[static_cast<std::size_t>(place)]);
        }
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the loot claim of character %s on %s: %s", characterId.c_str(), claim.objectKey.c_str(),
                   sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_loot_claims(const std::string& characterId, const std::vector<std::string>& objectKeys) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    for (const std::string& key : objectKeys) {
        for (const char* sql : {"DELETE FROM loot_claims WHERE character_id=?1 AND object_key=?2",
                                "DELETE FROM loot_claim_items WHERE character_id=?1 AND object_key=?2"}) {
            Statement statement(m_database, sql);
            statement.bind(1, characterId);
            statement.bind(2, key);
            ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
        }
    }
    if (!ok) {
        log::write("store: no removal of the loot claims of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<std::pair<std::string, LootBagRow>> Store::list_loot_bags() {
    std::lock_guard lock(m_mutex);
    std::vector<std::pair<std::string, LootBagRow>> bags;
    {
        Statement statement(m_database,
                            "SELECT character_id, bag_key, kind, source, position_x, position_y, position_z, rarity, created_at, expires_at, "
                            "emptied_at FROM loot_bags ORDER BY bag_key, character_id");
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            LootBagRow bag;
            const std::string character = column_text(statement.handle, 0);
            bag.bagKey = column_text(statement.handle, 1);
            bag.kind = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 2));
            bag.source = column_text(statement.handle, 3);
            bag.position = WorldPosition{static_cast<float>(sqlite3_column_double(statement.handle, 4)),
                                         static_cast<float>(sqlite3_column_double(statement.handle, 5)),
                                         static_cast<float>(sqlite3_column_double(statement.handle, 6))};
            bag.rarity = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 7));
            bag.createdAt = sqlite3_column_int64(statement.handle, 8);
            bag.expiresAt = sqlite3_column_int64(statement.handle, 9);
            bag.emptiedAt = sqlite3_column_int64(statement.handle, 10);
            bags.emplace_back(character, std::move(bag));
        }
    }
    Statement statement(m_database,
                        "SELECT character_id, bag_key, position, instance_id, item_id, quantity, gear_score, durability, max_durability, "
                        "flags, chrono, perk1, perk2, perk3, perk4, perk5 FROM loot_bag_items ORDER BY bag_key, character_id, position");
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const std::string character = column_text(statement.handle, 0);
        const std::string key = column_text(statement.handle, 1);
        const auto bag = std::find_if(bags.begin(), bags.end(), [&](const auto& part) {
            return part.first == character && part.second.bagKey == key;
        });
        if (bag == bags.end()) {
            continue; // An item row with no bag row: not a part of a bag.
        }
        ItemRow item;
        item.slot = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 2));
        item.instanceId = column_text(statement.handle, 3);
        item.itemId = column_text(statement.handle, 4);
        item.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 5));
        item.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 6));
        item.durability = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 7));
        item.maxDurability = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 8));
        item.flags = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 9));
        item.chrono = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 10));
        for (int place = 0; place < 5; ++place) {
            item.perks[static_cast<std::size_t>(place)] = column_text(statement.handle, 11 + place);
        }
        bag->second.items.push_back(std::move(item));
    }
    return bags;
}

bool Store::write_loot_bag(const std::string& characterId, const LootBagRow& bag) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement statement(m_database,
                            "INSERT OR REPLACE INTO loot_bags(character_id, bag_key, kind, source, position_x, position_y, position_z, rarity, "
                            "created_at, expires_at, emptied_at) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
        statement.bind(1, characterId);
        statement.bind(2, bag.bagKey);
        sqlite3_bind_int64(statement.handle, 3, bag.kind);
        statement.bind(4, bag.source);
        sqlite3_bind_double(statement.handle, 5, bag.position.x);
        sqlite3_bind_double(statement.handle, 6, bag.position.y);
        sqlite3_bind_double(statement.handle, 7, bag.position.z);
        sqlite3_bind_int64(statement.handle, 8, bag.rarity);
        sqlite3_bind_int64(statement.handle, 9, bag.createdAt);
        sqlite3_bind_int64(statement.handle, 10, bag.expiresAt);
        sqlite3_bind_int64(statement.handle, 11, bag.emptiedAt);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    {
        Statement statement(m_database, "DELETE FROM loot_bag_items WHERE character_id=?1 AND bag_key=?2");
        statement.bind(1, characterId);
        statement.bind(2, bag.bagKey);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (std::size_t index = 0; index < bag.items.size() && ok; ++index) {
        const ItemRow& item = bag.items[index];
        Statement statement(m_database,
                            "INSERT INTO loot_bag_items(character_id, bag_key, position, instance_id, item_id, quantity, gear_score, durability, "
                            "max_durability, flags, chrono, perk1, perk2, perk3, perk4, perk5) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16)");
        statement.bind(1, characterId);
        statement.bind(2, bag.bagKey);
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(index));
        statement.bind(4, item.instanceId);
        statement.bind(5, item.itemId);
        sqlite3_bind_int64(statement.handle, 6, item.quantity);
        sqlite3_bind_int64(statement.handle, 7, item.gearScore);
        sqlite3_bind_int64(statement.handle, 8, item.durability);
        sqlite3_bind_int64(statement.handle, 9, item.maxDurability);
        sqlite3_bind_int64(statement.handle, 10, item.flags);
        sqlite3_bind_int64(statement.handle, 11, item.chrono);
        for (int place = 0; place < 5; ++place) {
            statement.bind(12 + place, item.perks[static_cast<std::size_t>(place)]);
        }
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the loot bag %s of character %s: %s", bag.bagKey.c_str(), characterId.c_str(),
                   sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_loot_bag(const std::string& bagKey) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    for (const char* sql : {"DELETE FROM loot_bags WHERE bag_key=?1", "DELETE FROM loot_bag_items WHERE bag_key=?1"}) {
        Statement statement(m_database, sql);
        statement.bind(1, bagKey);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no removal of the loot bag %s: %s", bagKey.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::optional<std::uint64_t> Store::world_time(const std::string& worldKey) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT cycle_position_ns FROM world_time WHERE world_key=?1");
    statement.bind(1, worldKey);
    const int step = sqlite3_step(statement.handle);
    if (step == SQLITE_ROW) {
        const sqlite3_int64 position = sqlite3_column_int64(statement.handle, 0);
        if (position < 0) {
            log::write("store: the world time of %s is negative: no position", worldKey.c_str());
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(position);
    }
    if (step != SQLITE_DONE) {
        log::write("store: the world time of %s did not read: %s", worldKey.c_str(), sqlite3_errmsg(m_database));
    }
    return std::nullopt;
}

std::optional<std::uint64_t> Store::world_run_time(const std::string& worldKey) {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT run_ns FROM world_time WHERE world_key=?1");
    statement.bind(1, worldKey);
    const int step = sqlite3_step(statement.handle);
    if (step == SQLITE_ROW) {
        const sqlite3_int64 run = sqlite3_column_int64(statement.handle, 0);
        return run < 0 ? std::nullopt : std::optional<std::uint64_t>(static_cast<std::uint64_t>(run));
    }
    if (step != SQLITE_DONE) {
        log::write("store: the run clock of %s did not read: %s", worldKey.c_str(), sqlite3_errmsg(m_database));
    }
    return std::nullopt;
}

bool Store::set_world_time(const std::string& worldKey, std::uint64_t position, std::optional<std::uint64_t> run) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, run ? "INSERT INTO world_time(world_key, cycle_position_ns, run_ns) VALUES(?1, ?2, ?3) "
                                          "ON CONFLICT(world_key) DO UPDATE SET cycle_position_ns=excluded.cycle_position_ns, "
                                          "run_ns=excluded.run_ns"
                                        : "INSERT INTO world_time(world_key, cycle_position_ns) VALUES(?1, ?2) "
                                          "ON CONFLICT(world_key) DO UPDATE SET cycle_position_ns=excluded.cycle_position_ns");
    statement.bind(1, worldKey);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(position));
    if (run) {
        sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(*run));
    }
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the world time of %s: %s", worldKey.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<QuestRow> Store::list_quests(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<QuestRow> quests;
    {
        Statement statement(m_database,
                            "SELECT instance_id, objective, objective_crc, accept_ns, origin_territory, parent_instance, source, mission_crc, "
                            "community_goal, provider FROM character_quests WHERE character_id=?1 ORDER BY instance_id");
        statement.bind(1, characterId);
        while (sqlite3_step(statement.handle) == SQLITE_ROW) {
            QuestRow quest;
            quest.instance = column_instance(statement.handle, 0);
            quest.objective = column_text(statement.handle, 1);
            quest.objectiveCrc = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 2));
            quest.acceptNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 3)));
            quest.originTerritory = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 4), 0, 65535));
            quest.parent = column_instance(statement.handle, 5);
            quest.source = column_text(statement.handle, 6);
            quest.mission = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 7));
            quest.communityGoal = sqlite3_column_int64(statement.handle, 8) != 0;
            quest.provider = column_text(statement.handle, 9);
            if (quest.instance != 0) {
                quests.push_back(std::move(quest));
            }
        }
    }
    Statement statement(m_database,
                        "SELECT instance_id, task_index, task, task_crc, progress, state, start_ns FROM character_quest_tasks WHERE "
                        "character_id=?1 ORDER BY instance_id, task_index");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const std::uint64_t instance = column_instance(statement.handle, 0);
        const auto quest = std::find_if(quests.begin(), quests.end(), [&](const QuestRow& row) { return row.instance == instance; });
        if (quest == quests.end()) {
            continue; // A task row with no quest row: not a part of a quest.
        }
        QuestTaskRow task;
        task.index = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0, 255));
        task.task = column_text(statement.handle, 2);
        task.crc = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 3));
        task.progress = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 4), 0, 0x7FFFFFFF));
        task.state = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 5), 0, 255));
        task.startNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 6)));
        quest->tasks.push_back(std::move(task));
    }
    return quests;
}

bool Store::write_quest(const std::string& characterId, const QuestRow& quest) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement statement(m_database,
                            "INSERT INTO character_quests(character_id, instance_id, objective, objective_crc, accept_ns, origin_territory, "
                            "parent_instance, source, mission_crc, community_goal, provider) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11) ON "
                            "CONFLICT(character_id, instance_id) DO UPDATE SET objective=excluded.objective, objective_crc=excluded.objective_crc, "
                            "accept_ns=excluded.accept_ns, origin_territory=excluded.origin_territory, parent_instance=excluded.parent_instance, "
                            "source=excluded.source, mission_crc=excluded.mission_crc, community_goal=excluded.community_goal, "
                            "provider=excluded.provider");
        statement.bind(1, characterId);
        bind_instance(statement.handle, 2, quest.instance);
        statement.bind(3, quest.objective);
        sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(quest.objectiveCrc));
        sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(quest.acceptNs));
        sqlite3_bind_int64(statement.handle, 6, static_cast<sqlite3_int64>(quest.originTerritory));
        if (quest.parent != 0) {
            bind_instance(statement.handle, 7, quest.parent);
        } else {
            sqlite3_bind_null(statement.handle, 7);
        }
        statement.bind(8, quest.source);
        sqlite3_bind_int64(statement.handle, 9, static_cast<sqlite3_int64>(quest.mission));
        sqlite3_bind_int64(statement.handle, 10, quest.communityGoal ? 1 : 0);
        statement.bind(11, quest.provider);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (ok) {
        Statement statement(m_database, "DELETE FROM character_quest_tasks WHERE character_id=?1 AND instance_id=?2");
        statement.bind(1, characterId);
        bind_instance(statement.handle, 2, quest.instance);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (const QuestTaskRow& task : quest.tasks) {
        if (!ok) {
            break;
        }
        Statement statement(m_database,
                            "INSERT INTO character_quest_tasks(character_id, instance_id, task_index, task, task_crc, progress, state, "
                            "start_ns) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)");
        statement.bind(1, characterId);
        bind_instance(statement.handle, 2, quest.instance);
        sqlite3_bind_int64(statement.handle, 3, task.index);
        statement.bind(4, task.task);
        sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(task.crc));
        sqlite3_bind_int64(statement.handle, 6, static_cast<sqlite3_int64>(task.progress));
        sqlite3_bind_int64(statement.handle, 7, static_cast<sqlite3_int64>(task.state));
        sqlite3_bind_int64(statement.handle, 8, static_cast<sqlite3_int64>(task.startNs));
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the quest %s of character %s: %s", quest.objective.c_str(), characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<std::uint64_t> Store::list_quest_pins(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<std::uint64_t> pins;
    Statement statement(m_database, "SELECT instance_id FROM character_quest_pins WHERE character_id=?1 ORDER BY ordinal");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const std::uint64_t instance = column_instance(statement.handle, 0);
        if (instance != 0) {
            pins.push_back(instance);
        }
    }
    return pins;
}

bool Store::write_quest_pins(const std::string& characterId, const std::vector<std::uint64_t>& pins) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement statement(m_database, "DELETE FROM character_quest_pins WHERE character_id=?1");
        statement.bind(1, characterId);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (std::size_t ordinal = 0; ok && ordinal < pins.size(); ++ordinal) {
        Statement statement(m_database, "INSERT INTO character_quest_pins(character_id, ordinal, instance_id) VALUES(?1,?2,?3)");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(ordinal));
        bind_instance(statement.handle, 3, pins[ordinal]);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the pins of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<QuestGrantRow> Store::list_quest_grants(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<QuestGrantRow> grants;
    Statement statement(m_database,
                        "SELECT source, grant_key, objective, state, instance_id FROM character_quest_grants WHERE character_id=?1 ORDER BY "
                        "source, grant_key");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        QuestGrantRow grant;
        grant.source = column_text(statement.handle, 0);
        grant.key = column_text(statement.handle, 1);
        grant.objective = column_text(statement.handle, 2);
        grant.state = column_text(statement.handle, 3);
        grant.instance = column_instance(statement.handle, 4);
        grants.push_back(std::move(grant));
    }
    return grants;
}

bool Store::insert_quest_grant(const std::string& characterId, const QuestGrantRow& grant) {
    Statement statement(m_database,
                        "INSERT INTO character_quest_grants(character_id, source, grant_key, objective, state, instance_id) VALUES(?1,?2,?3,?4,?5,?6) "
                        "ON CONFLICT(character_id, source, grant_key) DO UPDATE SET objective=excluded.objective, state=excluded.state, "
                        "instance_id=excluded.instance_id");
    statement.bind(1, characterId);
    statement.bind(2, grant.source);
    statement.bind(3, grant.key);
    statement.bind(4, grant.objective);
    statement.bind(5, grant.state);
    if (grant.instance != 0) {
        bind_instance(statement.handle, 6, grant.instance);
    } else {
        sqlite3_bind_null(statement.handle, 6);
    }
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the grant %s %s of character %s: %s", grant.source.c_str(), grant.key.c_str(), characterId.c_str(),
                   sqlite3_errmsg(m_database));
    }
    return ok;
}

bool Store::write_quest_grant(const std::string& characterId, const QuestGrantRow& grant) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    return end_write(insert_quest_grant(characterId, grant));
}

std::vector<QuestUndoRow> Store::list_quest_undo(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<QuestUndoRow> rows;
    Statement statement(m_database,
                        "SELECT instance_id, task_index, action, achievement FROM character_quest_undo WHERE character_id=?1 ORDER BY "
                        "instance_id, task_index");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        QuestUndoRow row;
        row.instance = column_instance(statement.handle, 0);
        row.index = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0, 255));
        row.action = column_text(statement.handle, 2);
        row.achievement = column_text(statement.handle, 3);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_quest_undo(const std::string& characterId, const QuestUndoRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_quest_undo(character_id, instance_id, task_index, action, achievement) VALUES(?1,?2,?3,?4,?5) "
                        "ON CONFLICT(character_id, instance_id, task_index) DO UPDATE SET action=excluded.action, achievement=excluded.achievement");
    statement.bind(1, characterId);
    bind_instance(statement.handle, 2, row.instance);
    sqlite3_bind_int64(statement.handle, 3, row.index);
    statement.bind(4, row.action);
    statement.bind(5, row.achievement);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of an undo row of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_quest(const std::string& characterId, std::uint64_t instance) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    for (const char* sql : {"DELETE FROM character_quests WHERE character_id=?1 AND instance_id=?2",
                            "DELETE FROM character_quest_tasks WHERE character_id=?1 AND instance_id=?2",
                            "DELETE FROM character_quest_undo WHERE character_id=?1 AND instance_id=?2"}) {
        Statement statement(m_database, sql);
        statement.bind(1, characterId);
        bind_instance(statement.handle, 2, instance);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no delete of a quest of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<QuestAwardRow> Store::list_quest_awards(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<QuestAwardRow> rows;
    Statement statement(m_database,
                        "SELECT objective, task_index, amount FROM character_quest_awards WHERE character_id=?1 ORDER BY objective, task_index");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        QuestAwardRow row;
        row.objective = column_text(statement.handle, 0);
        row.index = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0, 255));
        row.amount = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 2), 0, 0x7FFFFFFF));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_quest_award(const std::string& characterId, const QuestAwardRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_quest_awards(character_id, objective, task_index, amount) VALUES(?1,?2,?3,?4) "
                        "ON CONFLICT(character_id, objective, task_index) DO UPDATE SET amount=excluded.amount");
    statement.bind(1, characterId);
    statement.bind(2, row.objective);
    sqlite3_bind_int64(statement.handle, 3, row.index);
    sqlite3_bind_int64(statement.handle, 4, row.amount);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of an award row of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_quest_awards(const std::string& characterId, const std::string& objective) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM character_quest_awards WHERE character_id=?1 AND objective=?2");
    statement.bind(1, characterId);
    statement.bind(2, objective);
    return end_write(sqlite3_step(statement.handle) == SQLITE_DONE);
}

std::vector<QuestRepeatRow> Store::list_quest_repeats(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<QuestRepeatRow> rows;
    Statement statement(m_database, "SELECT objective, completions, completed_ns, reset_ns FROM character_quest_repeats WHERE character_id=?1 "
                                    "ORDER BY objective");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        QuestRepeatRow row;
        row.objective = column_text(statement.handle, 0);
        row.completions = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0, 0x7FFFFFFF));
        row.completedNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(sqlite3_column_int64(statement.handle, 2), 0));
        row.resetNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(sqlite3_column_int64(statement.handle, 3), 0));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_quest_repeat(const std::string& characterId, const QuestRepeatRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_quest_repeats(character_id, objective, completions, completed_ns, reset_ns) VALUES(?1,?2,?3,?4,?5) "
                        "ON CONFLICT(character_id, objective) DO UPDATE SET completions=excluded.completions, "
                        "completed_ns=excluded.completed_ns, reset_ns=excluded.reset_ns");
    statement.bind(1, characterId);
    statement.bind(2, row.objective);
    sqlite3_bind_int64(statement.handle, 3, row.completions);
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.completedNs));
    sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(row.resetNs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of a repeat row of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_quest_repeat(const std::string& characterId, const std::string& objective) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM character_quest_repeats WHERE character_id=?1 AND objective=?2");
    statement.bind(1, characterId);
    statement.bind(2, objective);
    return end_write(sqlite3_step(statement.handle) == SQLITE_DONE);
}

std::uint64_t Store::largest_quest_instance() {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT max(instance_id) FROM character_quests");
    return sqlite3_step(statement.handle) == SQLITE_ROW ? column_instance(statement.handle, 0) : 0;
}

bool Store::remove_achievements(const std::string& characterId, const std::vector<std::string>& ids, std::vector<std::string>* removed) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    std::vector<std::string> gone;
    for (const std::string& id : ids) {
        // The lookup of an achievement ignores the case of the letters (the quest data, Ownership::achievement_bit): the delete too, so
        // that each spelling of the id goes (code review of stage 1.8a, finding QR8A-R4: a lock of `SwapActive_09A_Kurok_On` must remove
        // a row `SwapActive_09a_Kurok_On`, or the bit comes back at the next entry).
        Statement statement(m_database, "DELETE FROM achievements WHERE character_id=?1 AND achievement=?2 COLLATE NOCASE");
        statement.bind(1, characterId);
        statement.bind(2, id);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
        if (ok && sqlite3_changes(m_database) >= 1) {
            gone.push_back(id);
        }
    }
    if (!ok) {
        log::write("store: no remove of achievements of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    if (!end_write(ok)) {
        return false;
    }
    if (removed != nullptr) {
        *removed = std::move(gone);
    }
    return true;
}

std::vector<CraftCooldownRow> Store::list_craft_cooldowns(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<CraftCooldownRow> rows;
    Statement statement(m_database, "SELECT recipe, used, end_run_ns FROM craft_cooldowns WHERE character_id=?1 ORDER BY recipe");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        CraftCooldownRow row;
        row.recipe = column_text(statement.handle, 0);
        row.used = static_cast<std::uint32_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0, 0xFFFFFFFF));
        row.endRunNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 2)));
        rows.push_back(std::move(row));
    }
    return rows;
}

namespace {

/** @return The text of a list of CRC-32 values (stage QG6a): eight lower-case hexadecimal digits each, separated by commas. */
std::string crc_list_text(const std::vector<std::uint32_t>& values) {
    std::string text;
    char digits[9];
    for (const std::uint32_t value : values) {
        std::snprintf(digits, sizeof digits, "%08x", value);
        text += (text.empty() ? "" : ",") + std::string(digits);
    }
    return text;
}

/** @return The CRC-32 values of a list text; a part that is not eight hexadecimal digits is left out (a database that a person changed). */
std::vector<std::uint32_t> crc_list_of(const std::string& text) {
    std::vector<std::uint32_t> values;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find(',', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string part = text.substr(start, end - start);
        if (part.size() == 8 && part.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos) {
            values.push_back(static_cast<std::uint32_t>(std::stoul(part, nullptr, 16)));
        }
        start = end + 1;
    }
    return values;
}

} // namespace

std::vector<MissionOfferRow> Store::list_mission_offers(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<MissionOfferRow> rows;
    Statement statement(m_database, "SELECT territory, seed, unavailable, previous_projects FROM character_mission_offers WHERE character_id=?1 "
                                    "ORDER BY territory");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const sqlite3_int64 territory = sqlite3_column_int64(statement.handle, 0);
        if (territory <= 0 || territory > 0xFFFF) {
            continue;
        }
        MissionOfferRow row;
        row.territory = static_cast<std::uint16_t>(territory);
        row.seed = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 1));
        row.unavailable = crc_list_of(column_text(statement.handle, 2));
        row.previousProjects = crc_list_of(column_text(statement.handle, 3));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_mission_offer(const std::string& characterId, const MissionOfferRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_mission_offers(character_id, territory, seed, unavailable, previous_projects) "
                                    "VALUES(?1, ?2, ?3, ?4, ?5) ON CONFLICT(character_id, territory) DO UPDATE SET seed=excluded.seed, "
                                    "unavailable=excluded.unavailable, previous_projects=excluded.previous_projects");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.territory));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.seed));
    statement.bind(4, crc_list_text(row.unavailable));
    statement.bind(5, crc_list_text(row.previousProjects));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the mission offers of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<FactionOfferRow> Store::list_faction_offers(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<FactionOfferRow> rows;
    Statement statement(m_database, "SELECT territory, offer_window, unavailable FROM character_faction_offers WHERE character_id=?1 ORDER BY territory");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const sqlite3_int64 territory = sqlite3_column_int64(statement.handle, 0);
        if (territory <= 0 || territory > 0xFFFF) {
            continue;
        }
        FactionOfferRow row;
        row.territory = static_cast<std::uint16_t>(territory);
        row.window = static_cast<std::uint64_t>(sqlite3_column_int64(statement.handle, 1));
        row.unavailable = crc_list_of(column_text(statement.handle, 2));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_faction_offer(const std::string& characterId, const FactionOfferRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_faction_offers(character_id, territory, offer_window, unavailable) VALUES(?1, ?2, ?3, ?4) "
                                    "ON CONFLICT(character_id, territory) DO UPDATE SET offer_window=excluded.offer_window, "
                                    "unavailable=excluded.unavailable");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.territory));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.window));
    statement.bind(4, crc_list_text(row.unavailable));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the faction board entry of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<DailyBonusRow> Store::list_daily_bonuses(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<DailyBonusRow> rows;
    Statement statement(m_database, "SELECT modifier, used, reset_ns FROM character_daily_bonuses WHERE character_id=?1 ORDER BY modifier");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        DailyBonusRow row;
        row.modifier = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 0));
        row.used = static_cast<std::uint32_t>(std::max<sqlite3_int64>(sqlite3_column_int64(statement.handle, 1), 0));
        row.resetNs = static_cast<std::uint64_t>(sqlite3_column_int64(statement.handle, 2));
        rows.push_back(row);
    }
    return rows;
}

bool Store::write_daily_bonus(const std::string& characterId, const DailyBonusRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_daily_bonuses(character_id, modifier, used, reset_ns) VALUES(?1, ?2, ?3, ?4) "
                                    "ON CONFLICT(character_id, modifier) DO UPDATE SET used=excluded.used, reset_ns=excluded.reset_ns");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.modifier));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.used));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.resetNs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the daily bonus of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<InstanceMemberRow> Store::list_instance_members() {
    std::lock_guard lock(m_mutex);
    std::vector<InstanceMemberRow> rows;
    Statement statement(m_database, "SELECT character_id, instance_id, map, return_x, return_y, return_z, entered_ns FROM character_instances "
                                    "ORDER BY character_id");
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        InstanceMemberRow row;
        row.characterId = column_text(statement.handle, 0);
        row.instanceId = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 1)));
        row.map = column_text(statement.handle, 2);
        row.returnPlace = WorldPosition{static_cast<float>(sqlite3_column_double(statement.handle, 3)),
                                        static_cast<float>(sqlite3_column_double(statement.handle, 4)),
                                        static_cast<float>(sqlite3_column_double(statement.handle, 5))};
        row.enteredNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 6)));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_instance_member(const InstanceMemberRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_instances(character_id, instance_id, map, return_x, return_y, return_z, entered_ns) "
                                    "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7) ON CONFLICT(character_id) DO UPDATE SET instance_id=excluded.instance_id, "
                                    "map=excluded.map, return_x=excluded.return_x, return_y=excluded.return_y, return_z=excluded.return_z, "
                                    "entered_ns=excluded.entered_ns");
    statement.bind(1, row.characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.instanceId));
    statement.bind(3, row.map);
    sqlite3_bind_double(statement.handle, 4, row.returnPlace.x);
    sqlite3_bind_double(statement.handle, 5, row.returnPlace.y);
    sqlite3_bind_double(statement.handle, 6, row.returnPlace.z);
    sqlite3_bind_int64(statement.handle, 7, static_cast<sqlite3_int64>(row.enteredNs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the instance row of character %s: %s", row.characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_instance_member(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM character_instances WHERE character_id=?1");
    statement.bind(1, characterId);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no removal of the instance row of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

CharacterFactionRow Store::faction(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    CharacterFactionRow row;
    Statement statement(m_database, "SELECT faction, changed_ns, changes FROM character_factions WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        // A value outside the enum of the client is no faction (a database that a person changed).
        const sqlite3_int64 faction = sqlite3_column_int64(statement.handle, 0);
        row.faction = faction >= 0 && faction <= 3 ? static_cast<std::uint8_t>(faction) : 0;
        row.changedNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 1)));
        row.changes = static_cast<std::uint16_t>(std::clamp<sqlite3_int64>(sqlite3_column_int64(statement.handle, 2), 0, 0xFFFF));
    }
    return row;
}

bool Store::write_faction(const std::string& characterId, const CharacterFactionRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_factions(character_id, faction, changed_ns, changes) VALUES(?1, ?2, ?3, ?4) "
                                    "ON CONFLICT(character_id) DO UPDATE SET faction=excluded.faction, changed_ns=excluded.changed_ns, "
                                    "changes=excluded.changes");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.faction));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.changedNs));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.changes));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the faction of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::write_craft_cooldown(const std::string& characterId, const CraftCooldownRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO craft_cooldowns(character_id, recipe, used, end_run_ns) VALUES(?1, ?2, ?3, ?4) "
                                    "ON CONFLICT(character_id, recipe) DO UPDATE SET used=excluded.used, end_run_ns=excluded.end_run_ns");
    statement.bind(1, characterId);
    statement.bind(2, row.recipe);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.used));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.endRunNs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the cooldown of %s of character %s: %s", row.recipe.c_str(), characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<GatheringNodeRow> Store::list_gathering_nodes() {
    std::lock_guard lock(m_mutex);
    std::vector<GatheringNodeRow> rows;
    Statement statement(m_database, "SELECT node_key, source, row_id, generation, respawn_run_ns, depleted_at FROM gathering_nodes "
                                    "ORDER BY node_key");
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        GatheringNodeRow row;
        row.key = column_text(statement.handle, 0);
        row.source = column_text(statement.handle, 1);
        row.row = column_text(statement.handle, 2);
        row.generation = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 3)));
        row.respawnRunNs = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 4)));
        row.depletedAt = sqlite3_column_int64(statement.handle, 5);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::write_gathering_node(const GatheringNodeRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO gathering_nodes(node_key, source, row_id, generation, respawn_run_ns, depleted_at) "
                                    "VALUES(?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(node_key) DO UPDATE SET source=excluded.source, "
                                    "row_id=excluded.row_id, generation=excluded.generation, respawn_run_ns=excluded.respawn_run_ns, "
                                    "depleted_at=excluded.depleted_at");
    statement.bind(1, row.key);
    statement.bind(2, row.source);
    statement.bind(3, row.row);
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.generation));
    sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(row.respawnRunNs));
    sqlite3_bind_int64(statement.handle, 6, static_cast<sqlite3_int64>(row.depletedAt));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the gathering node %s: %s", row.key.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::delete_gathering_node(const std::string& key) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM gathering_nodes WHERE node_key=?1");
    statement.bind(1, key);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no removal of the gathering node %s: %s", key.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::write_skills(const std::string& characterId, const SkillRows& rows) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    for (const char* table : {"progressions", "ability_nodes", "ability_bars"}) {
        const std::string sql = std::string("DELETE FROM ") + table + " WHERE character_id=?1";
        Statement statement(m_database, sql.c_str());
        statement.bind(1, characterId);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (const SkillRows::Rank& rank : rows.ranks) {
        Statement statement(m_database,
                            "INSERT INTO progressions(character_id, progression_id, name, rank, points) "
                            "VALUES(?1,?2,?3,?4,?5)");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, rank.id);
        statement.bind(3, rank.name);
        sqlite3_bind_int64(statement.handle, 4, rank.rank);
        sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(rank.points));
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (const SkillRows::Node& node : rows.nodes) {
        Statement statement(m_database,
                            "INSERT INTO ability_nodes(character_id, pool_id, node_id, name, level) "
                            "VALUES(?1,?2,?3,?4,?5)");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, node.pool);
        sqlite3_bind_int64(statement.handle, 3, node.node);
        statement.bind(4, node.name);
        sqlite3_bind_int64(statement.handle, 5, node.level);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    for (const SkillRows::Bar& bar : rows.bars) {
        Statement statement(m_database,
                            "INSERT INTO ability_bars(character_id, table_id, slot, ability_id, name) "
                            "VALUES(?1,?2,?3,?4,?5)");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, bar.table);
        sqlite3_bind_int64(statement.handle, 3, bar.slot);
        sqlite3_bind_int64(statement.handle, 4, bar.ability);
        statement.bind(5, bar.name);
        ok = ok && sqlite3_step(statement.handle) == SQLITE_DONE;
    }
    if (!ok) {
        log::write("store: no write of the skills of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    if (!end_write(ok)) {
        return false;
    }
    return true;
}

std::string new_uuid() {
    static std::mutex mutex;
    static std::mt19937_64 generator{std::random_device{}()};
    std::uint64_t high;
    std::uint64_t low;
    {
        std::lock_guard lock(mutex);
        high = generator();
        low = generator();
    }
    high = (high & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    low = (low & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char text[40];
    std::snprintf(text,
                  sizeof(text),
                  "%08x-%04x-%04x-%04x-%012llx",
                  static_cast<unsigned>(high >> 32),
                  static_cast<unsigned>((high >> 16) & 0xFFFF),
                  static_cast<unsigned>(high & 0xFFFF),
                  static_cast<unsigned>(low >> 48),
                  static_cast<unsigned long long>(low & 0xFFFFFFFFFFFFULL));
    return text;
}

std::string now_iso8601() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto millis =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &seconds);
#else
    gmtime_r(&seconds, &utc);
#endif
    char date[32];
    std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &utc);
    char text[48];
    std::snprintf(text, sizeof(text), "%s.%03dZ", date, static_cast<int>(millis));
    return text;
}

std::vector<ShopCooldownRow> Store::list_shop_cooldowns(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<ShopCooldownRow> rows;
    Statement statement(m_database,
                        "SELECT conversion_crc, expires_ns FROM character_shop_cooldowns WHERE character_id=?1 ORDER BY conversion_crc");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        ShopCooldownRow row;
        row.conversionCrc = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 0));
        row.expiresNs = static_cast<std::uint64_t>(sqlite3_column_int64(statement.handle, 1));
        rows.push_back(row);
    }
    return rows;
}

bool Store::write_shop_cooldown(const std::string& characterId, const ShopCooldownRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_shop_cooldowns(character_id, conversion_crc, expires_ns) VALUES(?1, ?2, ?3) "
                                    "ON CONFLICT(character_id, conversion_crc) DO UPDATE SET expires_ns=excluded.expires_ns");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.conversionCrc));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.expiresNs));
    return end_write(sqlite3_step(statement.handle) == SQLITE_DONE);
}


std::vector<HouseRow> Store::list_houses(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<HouseRow> rows;
    Statement st(m_database,
                 "SELECT house_id, plot_id, territory_id, territory_name, tier, pos_x, pos_y, pos_z, "
                 "purchased_at_ns, upkeep_paid_until_ns, recall_cooldown_until_ns "
                 "FROM character_houses WHERE character_id=?1 ORDER BY house_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        HouseRow row;
        row.houseId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        if (const unsigned char* t = sqlite3_column_text(st.handle, 1)) {
            row.plotId = reinterpret_cast<const char*>(t);
        }
        row.territoryId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 2));
        if (const unsigned char* t = sqlite3_column_text(st.handle, 3)) {
            row.territoryName = reinterpret_cast<const char*>(t);
        }
        row.tier = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 4));
        row.position.x = static_cast<float>(sqlite3_column_double(st.handle, 5));
        row.position.y = static_cast<float>(sqlite3_column_double(st.handle, 6));
        row.position.z = static_cast<float>(sqlite3_column_double(st.handle, 7));
        row.purchasedAtNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 8));
        row.upkeepPaidUntilNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 9));
        row.recallCooldownUntilNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 10));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::insert_house(const std::string& characterId, const HouseRow& row, std::uint64_t* outHouseId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO character_houses(character_id, plot_id, territory_id, territory_name, tier, "
                 "pos_x, pos_y, pos_z, purchased_at_ns, upkeep_paid_until_ns, recall_cooldown_until_ns) "
                 "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)");
    st.bind(1, characterId);
    st.bind(2, row.plotId);
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.territoryId));
    st.bind(4, row.territoryName);
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.tier));
    sqlite3_bind_double(st.handle, 6, row.position.x);
    sqlite3_bind_double(st.handle, 7, row.position.y);
    sqlite3_bind_double(st.handle, 8, row.position.z);
    sqlite3_bind_int64(st.handle, 9, static_cast<sqlite3_int64>(row.purchasedAtNs));
    sqlite3_bind_int64(st.handle, 10, static_cast<sqlite3_int64>(row.upkeepPaidUntilNs));
    sqlite3_bind_int64(st.handle, 11, static_cast<sqlite3_int64>(row.recallCooldownUntilNs));
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE;
    if (ok && outHouseId != nullptr) {
        *outHouseId = static_cast<std::uint64_t>(sqlite3_last_insert_rowid(m_database));
    }
    return end_write(ok);
}

bool Store::update_house(const std::string& characterId, const HouseRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "UPDATE character_houses SET territory_id=?1, territory_name=?2, tier=?3, "
                 "pos_x=?4, pos_y=?5, pos_z=?6, upkeep_paid_until_ns=?7, recall_cooldown_until_ns=?8 "
                 "WHERE character_id=?9 AND house_id=?10");
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(row.territoryId));
    st.bind(2, row.territoryName);
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.tier));
    sqlite3_bind_double(st.handle, 4, row.position.x);
    sqlite3_bind_double(st.handle, 5, row.position.y);
    sqlite3_bind_double(st.handle, 6, row.position.z);
    sqlite3_bind_int64(st.handle, 7, static_cast<sqlite3_int64>(row.upkeepPaidUntilNs));
    sqlite3_bind_int64(st.handle, 8, static_cast<sqlite3_int64>(row.recallCooldownUntilNs));
    st.bind(9, characterId);
    sqlite3_bind_int64(st.handle, 10, static_cast<sqlite3_int64>(row.houseId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_house(const std::string& characterId, std::uint64_t houseId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement delItems(m_database, "DELETE FROM character_house_items WHERE character_id=?1 AND house_id=?2");
        delItems.bind(1, characterId);
        sqlite3_bind_int64(delItems.handle, 2, static_cast<sqlite3_int64>(houseId));
        ok = sqlite3_step(delItems.handle) == SQLITE_DONE;
    }
    if (ok) {
        Statement delHouse(m_database, "DELETE FROM character_houses WHERE character_id=?1 AND house_id=?2");
        delHouse.bind(1, characterId);
        sqlite3_bind_int64(delHouse.handle, 2, static_cast<sqlite3_int64>(houseId));
        ok = sqlite3_step(delHouse.handle) == SQLITE_DONE;
    }
    return end_write(ok);
}

std::vector<HouseItemRow> Store::list_house_items(const std::string& characterId, std::uint64_t houseId) {
    std::lock_guard lock(m_mutex);
    std::vector<HouseItemRow> rows;
    Statement st(m_database,
                 "SELECT instance_id, house_id, item_id, pos_x, pos_y, pos_z, rot_x, rot_y, rot_z, rot_w, "
                 "is_trophy, trophy_group, trophy_buff_id "
                 "FROM character_house_items WHERE character_id=?1 AND house_id=?2 ORDER BY instance_id");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(houseId));
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        HouseItemRow row;
        row.instanceId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        row.houseId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 1));
        if (const unsigned char* t = sqlite3_column_text(st.handle, 2)) {
            row.itemId = reinterpret_cast<const char*>(t);
        }
        row.posX = static_cast<float>(sqlite3_column_double(st.handle, 3));
        row.posY = static_cast<float>(sqlite3_column_double(st.handle, 4));
        row.posZ = static_cast<float>(sqlite3_column_double(st.handle, 5));
        row.rotX = static_cast<float>(sqlite3_column_double(st.handle, 6));
        row.rotY = static_cast<float>(sqlite3_column_double(st.handle, 7));
        row.rotZ = static_cast<float>(sqlite3_column_double(st.handle, 8));
        row.rotW = static_cast<float>(sqlite3_column_double(st.handle, 9));
        row.isTrophy = sqlite3_column_int(st.handle, 10) != 0;
        if (const unsigned char* t = sqlite3_column_text(st.handle, 11)) {
            row.trophyGroup = reinterpret_cast<const char*>(t);
        }
        if (const unsigned char* t = sqlite3_column_text(st.handle, 12)) {
            row.trophyBuffId = reinterpret_cast<const char*>(t);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<HouseItemRow> Store::list_all_house_items(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<HouseItemRow> rows;
    Statement st(m_database,
                 "SELECT instance_id, house_id, item_id, pos_x, pos_y, pos_z, rot_x, rot_y, rot_z, rot_w, "
                 "is_trophy, trophy_group, trophy_buff_id "
                 "FROM character_house_items WHERE character_id=?1 ORDER BY instance_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        HouseItemRow row;
        row.instanceId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        row.houseId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 1));
        if (const unsigned char* t = sqlite3_column_text(st.handle, 2)) {
            row.itemId = reinterpret_cast<const char*>(t);
        }
        row.posX = static_cast<float>(sqlite3_column_double(st.handle, 3));
        row.posY = static_cast<float>(sqlite3_column_double(st.handle, 4));
        row.posZ = static_cast<float>(sqlite3_column_double(st.handle, 5));
        row.rotX = static_cast<float>(sqlite3_column_double(st.handle, 6));
        row.rotY = static_cast<float>(sqlite3_column_double(st.handle, 7));
        row.rotZ = static_cast<float>(sqlite3_column_double(st.handle, 8));
        row.rotW = static_cast<float>(sqlite3_column_double(st.handle, 9));
        row.isTrophy = sqlite3_column_int(st.handle, 10) != 0;
        if (const unsigned char* t = sqlite3_column_text(st.handle, 11)) {
            row.trophyGroup = reinterpret_cast<const char*>(t);
        }
        if (const unsigned char* t = sqlite3_column_text(st.handle, 12)) {
            row.trophyBuffId = reinterpret_cast<const char*>(t);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::insert_house_item(const std::string& characterId, const HouseItemRow& row, std::uint64_t* outInstanceId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO character_house_items(character_id, house_id, item_id, pos_x, pos_y, pos_z, "
                 "rot_x, rot_y, rot_z, rot_w, is_trophy, trophy_group, trophy_buff_id) "
                 "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13)");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(row.houseId));
    st.bind(3, row.itemId);
    sqlite3_bind_double(st.handle, 4, row.posX);
    sqlite3_bind_double(st.handle, 5, row.posY);
    sqlite3_bind_double(st.handle, 6, row.posZ);
    sqlite3_bind_double(st.handle, 7, row.rotX);
    sqlite3_bind_double(st.handle, 8, row.rotY);
    sqlite3_bind_double(st.handle, 9, row.rotZ);
    sqlite3_bind_double(st.handle, 10, row.rotW);
    sqlite3_bind_int(st.handle, 11, row.isTrophy ? 1 : 0);
    st.bind(12, row.trophyGroup);
    st.bind(13, row.trophyBuffId);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE;
    if (ok && outInstanceId != nullptr) {
        *outInstanceId = static_cast<std::uint64_t>(sqlite3_last_insert_rowid(m_database));
    }
    return end_write(ok);
}

bool Store::update_house_item_transform(const std::string& characterId, std::uint64_t instanceId,
                                        float posX, float posY, float posZ,
                                        float rotX, float rotY, float rotZ, float rotW) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "UPDATE character_house_items SET pos_x=?1, pos_y=?2, pos_z=?3, rot_x=?4, rot_y=?5, rot_z=?6, rot_w=?7 "
                 "WHERE character_id=?8 AND instance_id=?9");
    sqlite3_bind_double(st.handle, 1, posX);
    sqlite3_bind_double(st.handle, 2, posY);
    sqlite3_bind_double(st.handle, 3, posZ);
    sqlite3_bind_double(st.handle, 4, rotX);
    sqlite3_bind_double(st.handle, 5, rotY);
    sqlite3_bind_double(st.handle, 6, rotZ);
    sqlite3_bind_double(st.handle, 7, rotW);
    st.bind(8, characterId);
    sqlite3_bind_int64(st.handle, 9, static_cast<sqlite3_int64>(instanceId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_house_item(const std::string& characterId, std::uint64_t instanceId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_house_items WHERE character_id=?1 AND instance_id=?2");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(instanceId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_all_house_items(const std::string& characterId, std::uint64_t houseId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_house_items WHERE character_id=?1 AND house_id=?2");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(houseId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}


std::vector<StorageItemRow> Store::list_storage_items(const std::string& characterId,
                                                      std::optional<std::uint32_t> settlementId) {
    std::lock_guard lock(m_mutex);
    std::vector<StorageItemRow> rows;
    const char* sql = settlementId
                          ? "SELECT storage_item_id, settlement_id, item_id, quantity, gear_score, perks, slot "
                            "FROM character_storage_items WHERE character_id=?1 AND settlement_id=?2 "
                            "ORDER BY slot ASC, storage_item_id ASC"
                          : "SELECT storage_item_id, settlement_id, item_id, quantity, gear_score, perks, slot "
                            "FROM character_storage_items WHERE character_id=?1 "
                            "ORDER BY settlement_id ASC, slot ASC, storage_item_id ASC";
    Statement st(m_database, sql);
    st.bind(1, characterId);
    if (settlementId) {
        sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(*settlementId));
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        StorageItemRow row;
        row.storageItemId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        row.settlementId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 1));
        if (const unsigned char* s = sqlite3_column_text(st.handle, 2)) {
            row.itemId = reinterpret_cast<const char*>(s);
        }
        row.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 3));
        row.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 4));
        if (const unsigned char* s = sqlite3_column_text(st.handle, 5)) {
            row.perks = reinterpret_cast<const char*>(s);
        }
        row.slot = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 6));
        rows.push_back(std::move(row));
    }
    return rows;
}

std::optional<StorageItemRow> Store::find_storage_item(const std::string& characterId, std::uint64_t storageItemId) {
    std::lock_guard lock(m_mutex);
    Statement st(m_database,
                 "SELECT storage_item_id, settlement_id, item_id, quantity, gear_score, perks, slot "
                 "FROM character_storage_items WHERE character_id=?1 AND storage_item_id=?2");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(storageItemId));
    if (sqlite3_step(st.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    StorageItemRow row;
    row.storageItemId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
    row.settlementId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 1));
    if (const unsigned char* s = sqlite3_column_text(st.handle, 2)) {
        row.itemId = reinterpret_cast<const char*>(s);
    }
    row.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 3));
    row.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 4));
    if (const unsigned char* s = sqlite3_column_text(st.handle, 5)) {
        row.perks = reinterpret_cast<const char*>(s);
    }
    row.slot = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 6));
    return row;
}

bool Store::insert_storage_item(const std::string& characterId, const StorageItemRow& row, std::uint64_t* outId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO character_storage_items(character_id, settlement_id, item_id, quantity, gear_score, perks, slot) "
                 "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(row.settlementId));
    st.bind(3, row.itemId);
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.quantity));
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.gearScore));
    st.bind(6, row.perks);
    sqlite3_bind_int64(st.handle, 7, static_cast<sqlite3_int64>(row.slot));
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE;
    if (ok && outId != nullptr) {
        *outId = static_cast<std::uint64_t>(sqlite3_last_insert_rowid(m_database));
    }
    return end_write(ok);
}

bool Store::update_storage_item(const std::string& characterId, const StorageItemRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "UPDATE character_storage_items SET settlement_id=?1, item_id=?2, quantity=?3, gear_score=?4, perks=?5, slot=?6 "
                 "WHERE character_id=?7 AND storage_item_id=?8");
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(row.settlementId));
    st.bind(2, row.itemId);
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.quantity));
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.gearScore));
    st.bind(5, row.perks);
    sqlite3_bind_int64(st.handle, 6, static_cast<sqlite3_int64>(row.slot));
    st.bind(7, characterId);
    sqlite3_bind_int64(st.handle, 8, static_cast<sqlite3_int64>(row.storageItemId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_storage_item(const std::string& characterId, std::uint64_t storageItemId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_storage_items WHERE character_id=?1 AND storage_item_id=?2");
    st.bind(1, characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(storageItemId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::vector<TradingPostOrderRow> Store::list_trading_orders(std::optional<std::string_view> status,
                                                            std::optional<std::string_view> sellerCharacterId,
                                                            std::optional<std::string_view> itemId) {
    std::lock_guard lock(m_mutex);
    std::string sql =
        "SELECT order_id, seller_character_id, is_synthetic, item_id, quantity, unit_price_cents, "
        "listing_fee_cents, duration_days, created_ns, expires_ns, status, settlement_id, gear_score, perks "
        "FROM trading_post_orders WHERE 1=1";
    if (status) {
        sql += " AND status=?1";
    }
    if (sellerCharacterId) {
        sql += " AND seller_character_id=?2";
    }
    if (itemId) {
        sql += " AND item_id=?3";
    }
    sql += " ORDER BY unit_price_cents ASC, order_id ASC";
    Statement st(m_database, sql.c_str());
    if (status) {
        st.bind(1, std::string(*status));
    }
    if (sellerCharacterId) {
        st.bind(2, std::string(*sellerCharacterId));
    }
    if (itemId) {
        st.bind(3, std::string(*itemId));
    }
    std::vector<TradingPostOrderRow> rows;
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        TradingPostOrderRow row;
        row.orderId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        if (const unsigned char* s = sqlite3_column_text(st.handle, 1)) {
            row.sellerCharacterId = reinterpret_cast<const char*>(s);
        }
        row.isSynthetic = sqlite3_column_int(st.handle, 2) != 0;
        if (const unsigned char* s = sqlite3_column_text(st.handle, 3)) {
            row.itemId = reinterpret_cast<const char*>(s);
        }
        row.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 4));
        row.unitPriceCents = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 5));
        row.listingFeeCents = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 6));
        row.durationDays = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 7));
        row.createdNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 8));
        row.expiresNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 9));
        if (const unsigned char* s = sqlite3_column_text(st.handle, 10)) {
            row.status = reinterpret_cast<const char*>(s);
        }
        row.settlementId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 11));
        row.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 12));
        if (const unsigned char* s = sqlite3_column_text(st.handle, 13)) {
            row.perks = reinterpret_cast<const char*>(s);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::optional<TradingPostOrderRow> Store::find_trading_order(std::uint64_t orderId) {
    std::lock_guard lock(m_mutex);
    Statement st(m_database,
                 "SELECT order_id, seller_character_id, is_synthetic, item_id, quantity, unit_price_cents, "
                 "listing_fee_cents, duration_days, created_ns, expires_ns, status, settlement_id, gear_score, perks "
                 "FROM trading_post_orders WHERE order_id=?1");
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(orderId));
    if (sqlite3_step(st.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    TradingPostOrderRow row;
    row.orderId = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
    if (const unsigned char* s = sqlite3_column_text(st.handle, 1)) {
        row.sellerCharacterId = reinterpret_cast<const char*>(s);
    }
    row.isSynthetic = sqlite3_column_int(st.handle, 2) != 0;
    if (const unsigned char* s = sqlite3_column_text(st.handle, 3)) {
        row.itemId = reinterpret_cast<const char*>(s);
    }
    row.quantity = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 4));
    row.unitPriceCents = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 5));
    row.listingFeeCents = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 6));
    row.durationDays = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 7));
    row.createdNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 8));
    row.expiresNs = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 9));
    if (const unsigned char* s = sqlite3_column_text(st.handle, 10)) {
        row.status = reinterpret_cast<const char*>(s);
    }
    row.settlementId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 11));
    row.gearScore = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 12));
    if (const unsigned char* s = sqlite3_column_text(st.handle, 13)) {
        row.perks = reinterpret_cast<const char*>(s);
    }
    return row;
}

bool Store::insert_trading_order(const TradingPostOrderRow& row, std::uint64_t* outOrderId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO trading_post_orders(seller_character_id, is_synthetic, item_id, quantity, "
                 "unit_price_cents, listing_fee_cents, duration_days, created_ns, expires_ns, status, settlement_id, gear_score, perks) "
                 "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13)");
    st.bind(1, row.sellerCharacterId);
    sqlite3_bind_int(st.handle, 2, row.isSynthetic ? 1 : 0);
    st.bind(3, row.itemId);
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.quantity));
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.unitPriceCents));
    sqlite3_bind_int64(st.handle, 6, static_cast<sqlite3_int64>(row.listingFeeCents));
    sqlite3_bind_int64(st.handle, 7, static_cast<sqlite3_int64>(row.durationDays));
    sqlite3_bind_int64(st.handle, 8, static_cast<sqlite3_int64>(row.createdNs));
    sqlite3_bind_int64(st.handle, 9, static_cast<sqlite3_int64>(row.expiresNs));
    st.bind(10, row.status);
    sqlite3_bind_int64(st.handle, 11, static_cast<sqlite3_int64>(row.settlementId));
    sqlite3_bind_int64(st.handle, 12, static_cast<sqlite3_int64>(row.gearScore));
    st.bind(13, row.perks);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE;
    if (ok && outOrderId != nullptr) {
        *outOrderId = static_cast<std::uint64_t>(sqlite3_last_insert_rowid(m_database));
    }
    return end_write(ok);
}

bool Store::update_trading_order(const TradingPostOrderRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "UPDATE trading_post_orders SET quantity=?1, unit_price_cents=?2, listing_fee_cents=?3, "
                 "duration_days=?4, expires_ns=?5, status=?6, settlement_id=?7, gear_score=?8, perks=?9 WHERE order_id=?10");
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(row.quantity));
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(row.unitPriceCents));
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.listingFeeCents));
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.durationDays));
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.expiresNs));
    st.bind(6, row.status);
    sqlite3_bind_int64(st.handle, 7, static_cast<sqlite3_int64>(row.settlementId));
    sqlite3_bind_int64(st.handle, 8, static_cast<sqlite3_int64>(row.gearScore));
    st.bind(9, row.perks);
    sqlite3_bind_int64(st.handle, 10, static_cast<sqlite3_int64>(row.orderId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_trading_order(std::uint64_t orderId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM trading_post_orders WHERE order_id=?1");
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(orderId));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}


int Store::schema_version() const {
    return kSchemaVersion;
}

std::vector<std::string> Store::friends(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> out;
    if (m_database == nullptr || characterId.empty()) {
        return out;
    }
    Statement st(m_database, "SELECT friend_character_id FROM character_friends WHERE character_id=?1 ORDER BY friend_character_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
        if (txt != nullptr) {
            out.emplace_back(txt);
        }
    }
    return out;
}

std::vector<std::string> Store::incoming_friend_invites(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> out;
    if (m_database == nullptr || characterId.empty()) {
        return out;
    }
    Statement st(m_database,
                 "SELECT sender_character_id FROM character_friend_invites WHERE recipient_character_id=?1 ORDER BY sender_character_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
        if (txt != nullptr) {
            out.emplace_back(txt);
        }
    }
    return out;
}

std::vector<std::string> Store::outgoing_friend_invites(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> out;
    if (m_database == nullptr || characterId.empty()) {
        return out;
    }
    Statement st(m_database,
                 "SELECT recipient_character_id FROM character_friend_invites WHERE sender_character_id=?1 ORDER BY recipient_character_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
        if (txt != nullptr) {
            out.emplace_back(txt);
        }
    }
    return out;
}

std::vector<std::string> Store::blocked_characters(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> out;
    if (m_database == nullptr || characterId.empty()) {
        return out;
    }
    Statement st(m_database, "SELECT blocked_character_id FROM character_blocks WHERE character_id=?1 ORDER BY blocked_character_id");
    st.bind(1, characterId);
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
        if (txt != nullptr) {
            out.emplace_back(txt);
        }
    }
    return out;
}

bool Store::is_blocked(const std::string& characterId, const std::string& otherCharacterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty() || otherCharacterId.empty()) {
        return false;
    }
    Statement st(m_database, "SELECT 1 FROM character_blocks WHERE character_id=?1 AND blocked_character_id=?2 LIMIT 1");
    st.bind(1, characterId);
    st.bind(2, otherCharacterId);
    return sqlite3_step(st.handle) == SQLITE_ROW;
}

bool Store::are_blocked_either_way(const std::string& characterA, const std::string& characterB) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterA.empty() || characterB.empty()) {
        return false;
    }
    Statement st(m_database,
                 "SELECT 1 FROM character_blocks "
                 "WHERE (character_id=?1 AND blocked_character_id=?2) OR (character_id=?2 AND blocked_character_id=?1) LIMIT 1");
    st.bind(1, characterA);
    st.bind(2, characterB);
    return sqlite3_step(st.handle) == SQLITE_ROW;
}

bool Store::add_friend_invite(const std::string& senderId, const std::string& recipientId, std::int64_t atMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || senderId.empty() || recipientId.empty() || senderId == recipientId) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT OR IGNORE INTO character_friend_invites (sender_character_id, recipient_character_id, created_at) "
                 "VALUES (?1, ?2, ?3)");
    st.bind(1, senderId);
    st.bind(2, recipientId);
    sqlite3_bind_int64(st.handle, 3, atMs);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::remove_friend_invite(const std::string& senderId, const std::string& recipientId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || senderId.empty() || recipientId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "DELETE FROM character_friend_invites WHERE sender_character_id=?1 AND recipient_character_id=?2");
    st.bind(1, senderId);
    st.bind(2, recipientId);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::clear_friend_invites(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "DELETE FROM character_friend_invites WHERE sender_character_id=?1 OR recipient_character_id=?1");
    st.bind(1, characterId);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::add_friendship(const std::string& characterA, const std::string& characterB, std::int64_t atMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterA.empty() || characterB.empty() || characterA == characterB) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement st(m_database,
                     "INSERT OR IGNORE INTO character_friends (character_id, friend_character_id, created_at) VALUES (?1, ?2, ?3)");
        st.bind(1, characterA);
        st.bind(2, characterB);
        sqlite3_bind_int64(st.handle, 3, atMs);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    {
        Statement st(m_database,
                     "INSERT OR IGNORE INTO character_friends (character_id, friend_character_id, created_at) VALUES (?1, ?2, ?3)");
        st.bind(1, characterB);
        st.bind(2, characterA);
        sqlite3_bind_int64(st.handle, 3, atMs);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    {
        Statement st(m_database,
                     "DELETE FROM character_friend_invites "
                     "WHERE (sender_character_id=?1 AND recipient_character_id=?2) OR (sender_character_id=?2 AND recipient_character_id=?1)");
        st.bind(1, characterA);
        st.bind(2, characterB);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    return end_write(ok);
}

bool Store::remove_friendship(const std::string& characterA, const std::string& characterB) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterA.empty() || characterB.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "DELETE FROM character_friends "
                 "WHERE (character_id=?1 AND friend_character_id=?2) OR (character_id=?2 AND friend_character_id=?1)");
    st.bind(1, characterA);
    st.bind(2, characterB);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::clear_friends(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_friends WHERE character_id=?1 OR friend_character_id=?1");
    st.bind(1, characterId);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::add_block(const std::string& characterId, const std::string& blockedId, std::int64_t atMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty() || blockedId.empty() || characterId == blockedId) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement st(m_database,
                     "INSERT OR IGNORE INTO character_blocks (character_id, blocked_character_id, created_at) VALUES (?1, ?2, ?3)");
        st.bind(1, characterId);
        st.bind(2, blockedId);
        sqlite3_bind_int64(st.handle, 3, atMs);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    {
        Statement st(m_database,
                     "DELETE FROM character_friends "
                     "WHERE (character_id=?1 AND friend_character_id=?2) OR (character_id=?2 AND friend_character_id=?1)");
        st.bind(1, characterId);
        st.bind(2, blockedId);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    {
        Statement st(m_database,
                     "DELETE FROM character_friend_invites "
                     "WHERE (sender_character_id=?1 AND recipient_character_id=?2) OR (sender_character_id=?2 AND recipient_character_id=?1)");
        st.bind(1, characterId);
        st.bind(2, blockedId);
        ok = ok && sqlite3_step(st.handle) == SQLITE_DONE;
    }
    return end_write(ok);
}

bool Store::remove_block(const std::string& characterId, const std::string& blockedId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty() || blockedId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_blocks WHERE character_id=?1 AND blocked_character_id=?2");
    st.bind(1, characterId);
    st.bind(2, blockedId);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::clear_blocks(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM character_blocks WHERE character_id=?1");
    st.bind(1, characterId);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::optional<std::string> Store::find_character_id_by_name(const std::string& name) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || name.empty()) {
        return std::nullopt;
    }
    Statement st(m_database, "SELECT character_id FROM characters WHERE lower(name)=lower(?1) LIMIT 1");
    st.bind(1, name);
    if (sqlite3_step(st.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
    if (txt == nullptr) {
        return std::nullopt;
    }
    return std::string(txt);
}

std::optional<std::string> Store::character_name_by_id(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || characterId.empty()) {
        return std::nullopt;
    }
    Statement st(m_database, "SELECT name FROM characters WHERE character_id=?1 LIMIT 1");
    st.bind(1, characterId);
    if (sqlite3_step(st.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
    if (txt == nullptr) {
        return std::nullopt;
    }
    return std::string(txt);
}

bool Store::backup_to(const std::string& destPath, std::string& error) {
    error.clear();
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_database == nullptr) {
        error = "database is not open";
        return false;
    }
    if (destPath.empty()) {
        error = "empty backup destination path";
        return false;
    }

    sqlite3* dest = nullptr;
    const int openRc = sqlite3_open_v2(destPath.c_str(), &dest, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (openRc != SQLITE_OK || dest == nullptr) {
        error = dest != nullptr ? sqlite3_errmsg(dest) : "sqlite3_open_v2 failed";
        if (dest != nullptr) {
            sqlite3_close(dest);
        }
        std::remove(destPath.c_str());
        return false;
    }

    sqlite3_backup* backup = sqlite3_backup_init(dest, "main", m_database, "main");
    if (backup == nullptr) {
        error = sqlite3_errmsg(dest);
        sqlite3_close(dest);
        std::remove(destPath.c_str());
        return false;
    }

    const int stepRc = sqlite3_backup_step(backup, -1);
    const int finishRc = sqlite3_backup_finish(backup);
    if (stepRc != SQLITE_DONE || finishRc != SQLITE_OK) {
        error = sqlite3_errmsg(dest);
        sqlite3_close(dest);
        std::remove(destPath.c_str());
        return false;
    }

    // Verify snapshot integrity with PRAGMA integrity_check.
    sqlite3_stmt* stmt = nullptr;
    bool integrityOk = false;
    if (sqlite3_prepare_v2(dest, "PRAGMA integrity_check;", -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* txt = sqlite3_column_text(stmt, 0);
            if (txt != nullptr && std::string(reinterpret_cast<const char*>(txt)) == "ok") {
                integrityOk = true;
            } else if (txt != nullptr) {
                error = std::string("integrity_check failed: ") + reinterpret_cast<const char*>(txt);
            }
        }
        sqlite3_finalize(stmt);
    } else {
        error = sqlite3_errmsg(dest);
    }

    sqlite3_close(dest);
    if (!integrityOk) {
        if (error.empty()) {
            error = "integrity_check did not return ok";
        }
        std::remove(destPath.c_str());
        return false;
    }
    return true;
}

std::vector<SettlementStationRow> Store::list_settlement_stations(std::optional<std::uint32_t> territoryId) {
    std::lock_guard lock(m_mutex);
    std::vector<SettlementStationRow> rows;
    const char* sql = territoryId.has_value()
        ? "SELECT territory_id, station_id, tier, updated_at FROM settlement_stations WHERE territory_id=?1 ORDER BY station_id"
        : "SELECT territory_id, station_id, tier, updated_at FROM settlement_stations ORDER BY territory_id, station_id";
    Statement st(m_database, sql);
    if (!st.handle) {
        return rows;
    }
    if (territoryId.has_value()) {
        sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(*territoryId));
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        SettlementStationRow row;
        row.territoryId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 0));
        row.stationId = column_text(st.handle, 1);
        row.tier = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 2));
        row.updatedAt = column_text(st.handle, 3);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::upsert_settlement_station(const SettlementStationRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO settlement_stations(territory_id, station_id, tier, updated_at) "
                 "VALUES(?1,?2,?3,?4) "
                 "ON CONFLICT(territory_id, station_id) DO UPDATE SET tier=excluded.tier, updated_at=excluded.updated_at");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(row.territoryId));
    st.bind(2, row.stationId);
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.tier));
    st.bind(4, row.updatedAt);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::vector<SettlementLifestyleBuffRow> Store::list_settlement_lifestyle_buffs(
    std::optional<std::uint32_t> territoryId) {
    std::lock_guard lock(m_mutex);
    std::vector<SettlementLifestyleBuffRow> rows;
    const char* sql = territoryId.has_value()
        ? "SELECT territory_id, buff_id, active, activated_at, expires_at FROM settlement_lifestyle_buffs WHERE territory_id=?1 ORDER BY buff_id"
        : "SELECT territory_id, buff_id, active, activated_at, expires_at FROM settlement_lifestyle_buffs ORDER BY territory_id, buff_id";
    Statement st(m_database, sql);
    if (!st.handle) {
        return rows;
    }
    if (territoryId.has_value()) {
        sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(*territoryId));
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        SettlementLifestyleBuffRow row;
        row.territoryId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 0));
        row.buffId = column_text(st.handle, 1);
        row.active = sqlite3_column_int64(st.handle, 2) != 0;
        row.activatedAt = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 3));
        row.expiresAt = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 4));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::upsert_settlement_lifestyle_buff(const SettlementLifestyleBuffRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO settlement_lifestyle_buffs(territory_id, buff_id, active, activated_at, expires_at) "
                 "VALUES(?1,?2,?3,?4,?5) "
                 "ON CONFLICT(territory_id, buff_id) DO UPDATE SET "
                 "active=excluded.active, activated_at=excluded.activated_at, expires_at=excluded.expires_at");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(row.territoryId));
    st.bind(2, row.buffId);
    sqlite3_bind_int64(st.handle, 3, row.active ? 1 : 0);
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.activatedAt));
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.expiresAt));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::vector<TownProjectMissionRow> Store::list_town_project_missions(
    std::optional<std::string_view> characterId,
    std::optional<std::uint32_t> territoryId) {
    std::lock_guard lock(m_mutex);
    std::vector<TownProjectMissionRow> rows;
    std::string sql =
        "SELECT id, character_id, territory_id, template_id, title, category, objective_text, "
        "target_count, current_count, status, xp_reward, standing_reward, coin_reward, started_at, completed_at "
        "FROM town_project_missions WHERE 1=1";
    if (characterId.has_value() && !characterId->empty()) {
        sql += " AND (character_id=?1 OR character_id='')";
    }
    if (territoryId.has_value() && *territoryId != 0) {
        sql += (characterId.has_value() && !characterId->empty()) ? " AND territory_id=?2" : " AND territory_id=?1";
    }
    sql += " ORDER BY id ASC";
    Statement st(m_database, sql.c_str());
    if (!st.handle) {
        return rows;
    }
    int bindIdx = 1;
    std::string charStr;
    if (characterId.has_value() && !characterId->empty()) {
        charStr = std::string(*characterId);
        st.bind(bindIdx++, charStr);
    }
    if (territoryId.has_value() && *territoryId != 0) {
        sqlite3_bind_int64(st.handle, bindIdx++, static_cast<sqlite3_int64>(*territoryId));
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        TownProjectMissionRow row;
        row.id = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
        row.characterId = column_text(st.handle, 1);
        row.territoryId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 2));
        row.templateId = column_text(st.handle, 3);
        row.title = column_text(st.handle, 4);
        row.category = column_text(st.handle, 5);
        row.objectiveText = column_text(st.handle, 6);
        row.targetCount = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 7));
        row.currentCount = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 8));
        row.status = column_text(st.handle, 9);
        row.xpReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 10));
        row.standingReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 11));
        row.coinReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 12));
        row.startedAt = column_text(st.handle, 13);
        row.completedAt = column_text(st.handle, 14);
        rows.push_back(std::move(row));
    }
    return rows;
}

std::optional<TownProjectMissionRow> Store::find_town_project_mission(std::uint64_t missionId) {
    std::lock_guard lock(m_mutex);
    Statement st(m_database,
                 "SELECT id, character_id, territory_id, template_id, title, category, objective_text, "
                 "target_count, current_count, status, xp_reward, standing_reward, coin_reward, started_at, completed_at "
                 "FROM town_project_missions WHERE id=?1");
    if (!st.handle) {
        return std::nullopt;
    }
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(missionId));
    if (sqlite3_step(st.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    TownProjectMissionRow row;
    row.id = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
    row.characterId = column_text(st.handle, 1);
    row.territoryId = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 2));
    row.templateId = column_text(st.handle, 3);
    row.title = column_text(st.handle, 4);
    row.category = column_text(st.handle, 5);
    row.objectiveText = column_text(st.handle, 6);
    row.targetCount = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 7));
    row.currentCount = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 8));
    row.status = column_text(st.handle, 9);
    row.xpReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 10));
    row.standingReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 11));
    row.coinReward = static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 12));
    row.startedAt = column_text(st.handle, 13);
    row.completedAt = column_text(st.handle, 14);
    return row;
}

bool Store::insert_town_project_mission(const TownProjectMissionRow& row, std::uint64_t* outId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO town_project_missions("
                 "character_id, territory_id, template_id, title, category, objective_text, "
                 "target_count, current_count, status, xp_reward, standing_reward, coin_reward, started_at, completed_at) "
                 "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14)");
    if (!st.handle) {
        return end_write(false);
    }
    st.bind(1, row.characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(row.territoryId));
    st.bind(3, row.templateId);
    st.bind(4, row.title);
    st.bind(5, row.category);
    st.bind(6, row.objectiveText);
    sqlite3_bind_int64(st.handle, 7, static_cast<sqlite3_int64>(row.targetCount));
    sqlite3_bind_int64(st.handle, 8, static_cast<sqlite3_int64>(row.currentCount));
    st.bind(9, row.status);
    sqlite3_bind_int64(st.handle, 10, static_cast<sqlite3_int64>(row.xpReward));
    sqlite3_bind_int64(st.handle, 11, static_cast<sqlite3_int64>(row.standingReward));
    sqlite3_bind_int64(st.handle, 12, static_cast<sqlite3_int64>(row.coinReward));
    st.bind(13, row.startedAt);
    st.bind(14, row.completedAt);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE;
    if (ok && outId != nullptr) {
        *outId = static_cast<std::uint64_t>(sqlite3_last_insert_rowid(m_database));
    }
    return end_write(ok);
}

bool Store::update_town_project_mission(const TownProjectMissionRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "UPDATE town_project_missions SET character_id=?1, current_count=?2, status=?3, "
                 "started_at=?4, completed_at=?5 WHERE id=?6");
    if (!st.handle) {
        return end_write(false);
    }
    st.bind(1, row.characterId);
    sqlite3_bind_int64(st.handle, 2, static_cast<sqlite3_int64>(row.currentCount));
    st.bind(3, row.status);
    st.bind(4, row.startedAt);
    st.bind(5, row.completedAt);
    sqlite3_bind_int64(st.handle, 6, static_cast<sqlite3_int64>(row.id));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

bool Store::delete_available_town_project_missions(std::uint32_t territoryId,
                                                   std::optional<std::string_view> characterId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    const char* sql = characterId.has_value()
        ? "DELETE FROM town_project_missions WHERE territory_id=?1 AND status='available' AND character_id=?2"
        : "DELETE FROM town_project_missions WHERE territory_id=?1 AND status='available'";
    Statement st(m_database, sql);
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, static_cast<sqlite3_int64>(territoryId));
    std::string charStr;
    if (characterId.has_value()) {
        charStr = std::string(*characterId);
        st.bind(2, charStr);
    }
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::vector<FishingRecordRow> Store::list_fishing_records(std::optional<std::string_view> characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<FishingRecordRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    const char* sql = characterId.has_value()
        ? "SELECT character_id, item_id, best_weight_grams, catch_count, last_caught_at "
          "FROM character_fishing_records WHERE character_id=?1 ORDER BY best_weight_grams DESC, item_id ASC"
        : "SELECT character_id, item_id, best_weight_grams, catch_count, last_caught_at "
          "FROM character_fishing_records ORDER BY best_weight_grams DESC, character_id ASC, item_id ASC";
    Statement st(m_database, sql);
    if (!st.handle) {
        return rows;
    }
    std::string charStr;
    if (characterId.has_value()) {
        charStr = std::string(*characterId);
        st.bind(1, charStr);
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        FishingRecordRow r;
        const auto* c0 = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 0));
        const auto* c1 = reinterpret_cast<const char*>(sqlite3_column_text(st.handle, 1));
        r.characterId = c0 != nullptr ? c0 : "";
        r.itemId = c1 != nullptr ? c1 : "";
        r.bestWeightGrams = static_cast<std::int64_t>(sqlite3_column_int64(st.handle, 2));
        r.catchCount = static_cast<std::uint32_t>(sqlite3_column_int64(st.handle, 3));
        r.lastCaughtAt = static_cast<std::int64_t>(sqlite3_column_int64(st.handle, 4));
        rows.push_back(std::move(r));
    }
    return rows;
}

bool Store::upsert_fishing_record(const FishingRecordRow& row) {
    std::lock_guard lock(m_mutex);
    if (row.characterId.empty() || row.itemId.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO character_fishing_records(character_id, item_id, best_weight_grams, catch_count, last_caught_at) "
                 "VALUES(?1, ?2, ?3, ?4, ?5) "
                 "ON CONFLICT(character_id, item_id) DO UPDATE SET "
                 "best_weight_grams = MAX(character_fishing_records.best_weight_grams, excluded.best_weight_grams), "
                 "catch_count = excluded.catch_count, "
                 "last_caught_at = excluded.last_caught_at");
    if (!st.handle) {
        return end_write(false);
    }
    st.bind(1, row.characterId);
    st.bind(2, row.itemId);
    sqlite3_bind_int64(st.handle, 3, static_cast<sqlite3_int64>(row.bestWeightGrams));
    sqlite3_bind_int64(st.handle, 4, static_cast<sqlite3_int64>(row.catchCount));
    sqlite3_bind_int64(st.handle, 5, static_cast<sqlite3_int64>(row.lastCaughtAt));
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

std::uint64_t Store::count_fishing_records(std::optional<std::string_view> characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr) {
        return 0;
    }
    const char* sql = characterId.has_value()
        ? "SELECT COUNT(*) FROM character_fishing_records WHERE character_id=?1"
        : "SELECT COUNT(*) FROM character_fishing_records";
    Statement st(m_database, sql);
    if (!st.handle) {
        return 0;
    }
    std::string charStr;
    if (characterId.has_value()) {
        charStr = std::string(*characterId);
        st.bind(1, charStr);
    }
    if (sqlite3_step(st.handle) == SQLITE_ROW) {
        return static_cast<std::uint64_t>(sqlite3_column_int64(st.handle, 0));
    }
    return 0;
}

std::optional<std::string> Store::get_metadata(const std::string& key) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || key.empty()) {
        return std::nullopt;
    }
    Statement st(m_database, "SELECT value FROM backend_metadata WHERE key=?1");
    if (!st.handle) {
        return std::nullopt;
    }
    st.bind(1, key);
    if (sqlite3_step(st.handle) == SQLITE_ROW) {
        return column_text(st.handle, 0);
    }
    return std::nullopt;
}

bool Store::set_metadata(const std::string& key, const std::string& value) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || key.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database,
                 "INSERT INTO backend_metadata(key, value) VALUES(?1, ?2) "
                 "ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    if (!st.handle) {
        return end_write(false);
    }
    st.bind(1, key);
    st.bind(2, value);
    return end_write(sqlite3_step(st.handle) == SQLITE_DONE);
}

namespace {
GuestAccountRow read_guest_row(sqlite3_stmt* st) {
    GuestAccountRow row;
    row.accountId = sqlite3_column_int64(st, 0);
    row.username = column_text(st, 1);
    row.passwordHash = column_text(st, 2);
    row.steamId = column_text(st, 3);
    row.displayName = column_text(st, 4);
    row.enabled = sqlite3_column_int(st, 5) != 0;
    row.createdNs = sqlite3_column_int64(st, 6);
    row.lastLoginNs = sqlite3_column_int64(st, 7);
    return row;
}
} // namespace

std::vector<GuestAccountRow> Store::list_guest_accounts() {
    std::lock_guard lock(m_mutex);
    std::vector<GuestAccountRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    Statement st(m_database,
                 "SELECT account_id, username, password_hash, steam_id, display_name, enabled, created_ns, last_login_ns "
                 "FROM guest_accounts ORDER BY account_id ASC");
    if (!st.handle) {
        return rows;
    }
    while (sqlite3_step(st.handle) == SQLITE_ROW) {
        rows.push_back(read_guest_row(st.handle));
    }
    return rows;
}

std::optional<GuestAccountRow> Store::find_guest_by_id(std::int64_t accountId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || accountId <= 0) {
        return std::nullopt;
    }
    Statement st(m_database,
                 "SELECT account_id, username, password_hash, steam_id, display_name, enabled, created_ns, last_login_ns "
                 "FROM guest_accounts WHERE account_id=?1");
    if (!st.handle) {
        return std::nullopt;
    }
    sqlite3_bind_int64(st.handle, 1, accountId);
    if (sqlite3_step(st.handle) == SQLITE_ROW) {
        return read_guest_row(st.handle);
    }
    return std::nullopt;
}

std::optional<GuestAccountRow> Store::find_guest_by_username(const std::string& username) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || username.empty()) {
        return std::nullopt;
    }
    Statement st(m_database,
                 "SELECT account_id, username, password_hash, steam_id, display_name, enabled, created_ns, last_login_ns "
                 "FROM guest_accounts WHERE username=?1 COLLATE NOCASE");
    if (!st.handle) {
        return std::nullopt;
    }
    st.bind(1, username);
    if (sqlite3_step(st.handle) == SQLITE_ROW) {
        return read_guest_row(st.handle);
    }
    return std::nullopt;
}

std::optional<GuestAccountRow> Store::find_guest_by_steam_id(const std::string& steamId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || steamId.empty()) {
        return std::nullopt;
    }
    Statement st(m_database,
                 "SELECT account_id, username, password_hash, steam_id, display_name, enabled, created_ns, last_login_ns "
                 "FROM guest_accounts WHERE steam_id=?1");
    if (!st.handle) {
        return std::nullopt;
    }
    st.bind(1, steamId);
    if (sqlite3_step(st.handle) == SQLITE_ROW) {
        return read_guest_row(st.handle);
    }
    return std::nullopt;
}

std::optional<GuestAccountRow> Store::create_guest_account(const std::string& username,
                                                           const std::string& passwordHash,
                                                           const std::string& steamId,
                                                           const std::string& displayName,
                                                           std::int64_t createdNs,
                                                           bool& duplicateUsername) {
    duplicateUsername = false;
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || username.empty() || passwordHash.empty() || steamId.empty()) {
        return std::nullopt;
    }
    if (find_guest_by_username(username).has_value()) {
        duplicateUsername = true;
        return std::nullopt;
    }
    if (!begin_write()) {
        return std::nullopt;
    }
    Statement st(m_database,
                 "INSERT INTO guest_accounts(username, password_hash, steam_id, display_name, enabled, created_ns, last_login_ns) "
                 "VALUES(?1, ?2, ?3, ?4, 1, ?5, 0)");
    if (!st.handle) {
        (void)end_write(false);
        return std::nullopt;
    }
    st.bind(1, username);
    st.bind(2, passwordHash);
    st.bind(3, steamId);
    st.bind(4, displayName);
    sqlite3_bind_int64(st.handle, 5, createdNs);
    const int rc = sqlite3_step(st.handle);
    if (rc != SQLITE_DONE) {
        if (rc == SQLITE_CONSTRAINT || rc == SQLITE_CONSTRAINT_UNIQUE) {
            duplicateUsername = true;
        }
        (void)end_write(false);
        return std::nullopt;
    }
    const std::int64_t id = sqlite3_last_insert_rowid(m_database);
    if (!end_write(true)) {
        return std::nullopt;
    }
    return find_guest_by_id(id);
}

bool Store::update_guest_password(std::int64_t accountId, const std::string& passwordHash) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || accountId <= 0 || passwordHash.empty()) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "UPDATE guest_accounts SET password_hash=?2 WHERE account_id=?1");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, accountId);
    st.bind(2, passwordHash);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE && sqlite3_changes(m_database) > 0;
    return end_write(ok);
}

bool Store::update_guest_enabled(std::int64_t accountId, bool enabled) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || accountId <= 0) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "UPDATE guest_accounts SET enabled=?2 WHERE account_id=?1");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, accountId);
    sqlite3_bind_int(st.handle, 2, enabled ? 1 : 0);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE && sqlite3_changes(m_database) > 0;
    return end_write(ok);
}

bool Store::update_guest_last_login(std::int64_t accountId, std::int64_t lastLoginNs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || accountId <= 0) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "UPDATE guest_accounts SET last_login_ns=?2 WHERE account_id=?1");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, accountId);
    sqlite3_bind_int64(st.handle, 2, lastLoginNs);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE && sqlite3_changes(m_database) > 0;
    return end_write(ok);
}

bool Store::delete_guest_account(std::int64_t accountId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || accountId <= 0) {
        return false;
    }
    if (!begin_write()) {
        return false;
    }
    Statement st(m_database, "DELETE FROM guest_accounts WHERE account_id=?1");
    if (!st.handle) {
        return end_write(false);
    }
    sqlite3_bind_int64(st.handle, 1, accountId);
    const bool ok = sqlite3_step(st.handle) == SQLITE_DONE && sqlite3_changes(m_database) > 0;
    return end_write(ok);
}


RestedRow Store::rested(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    RestedRow row;
    if (m_database == nullptr) {
        return row;
    }
    Statement statement(m_database,
                        "SELECT rested_xp, last_logout_at, last_logout_in_sanctuary FROM character_progress WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        row.restedXp = static_cast<std::uint64_t>(std::max<sqlite3_int64>(sqlite3_column_int64(statement.handle, 0), 0));
        row.lastLogoutAt = static_cast<std::int64_t>(sqlite3_column_int64(statement.handle, 1));
        row.lastLogoutInSanctuary = sqlite3_column_int64(statement.handle, 2) != 0;
    }
    return row;
}

bool Store::set_rested_xp(const std::string& characterId, std::uint64_t restedXp) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_progress(character_id, rested_xp) VALUES(?1,?2) "
                        "ON CONFLICT(character_id) DO UPDATE SET rested_xp=excluded.rested_xp");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(std::min<std::uint64_t>(restedXp, 0xFFFFFFFFULL)));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the rested experience of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

bool Store::set_logout_state(const std::string& characterId, std::int64_t lastLogoutAt, bool inSanctuary) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_progress(character_id, last_logout_at, last_logout_in_sanctuary) VALUES(?1,?2,?3) "
                        "ON CONFLICT(character_id) DO UPDATE SET last_logout_at=excluded.last_logout_at, "
                        "last_logout_in_sanctuary=excluded.last_logout_in_sanctuary");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(lastLogoutAt));
    sqlite3_bind_int(statement.handle, 3, inSanctuary ? 1 : 0);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    if (!ok) {
        log::write("store: no write of the logout state of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    return end_write(ok);
}

std::vector<TransmogUnlockRow> Store::list_transmog_unlocks(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<TransmogUnlockRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    Statement statement(m_database,
                        "SELECT character_id, appearance_crc, item_id, unlocked_at FROM character_transmog_unlocks "
                        "WHERE character_id=?1 ORDER BY unlocked_at, appearance_crc");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        TransmogUnlockRow row;
        const auto text = [&](int column) {
            const unsigned char* value = sqlite3_column_text(statement.handle, column);
            return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        row.characterId = text(0);
        row.appearanceCrc = static_cast<std::uint32_t>(sqlite3_column_int64(statement.handle, 1));
        row.itemId = text(2);
        row.unlockedAt = text(3);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::add_transmog_unlocks(const std::string& characterId, const std::vector<TransmogUnlockRow>& rows, std::size_t* added) {
    if (added != nullptr) {
        *added = 0;
    }
    if (rows.empty()) {
        return true;
    }
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    std::size_t count = 0;
    const std::string now = now_iso8601();
    for (const TransmogUnlockRow& row : rows) {
        if (!ok || row.appearanceCrc == 0) {
            continue;
        }
        Statement statement(m_database,
                            "INSERT OR IGNORE INTO character_transmog_unlocks(character_id, appearance_crc, item_id, unlocked_at) "
                            "VALUES(?1,?2,?3,?4)");
        statement.bind(1, characterId);
        sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(row.appearanceCrc));
        statement.bind(3, row.itemId);
        statement.bind(4, row.unlockedAt.empty() ? now : row.unlockedAt);
        ok = sqlite3_step(statement.handle) == SQLITE_DONE;
        if (ok && sqlite3_changes(m_database) > 0) {
            ++count;
        }
    }
    if (!ok) {
        log::write("store: no write of the transmog unlocks of character %s: %s", characterId.c_str(), sqlite3_errmsg(m_database));
    }
    const bool done = end_write(ok);
    if (done && added != nullptr) {
        *added = count;
    }
    return done;
}

bool Store::clear_transmog_unlocks(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM character_transmog_unlocks WHERE character_id=?1");
    statement.bind(1, characterId);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

std::vector<MountUnlockRow> Store::list_character_mounts(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<MountUnlockRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    Statement statement(m_database,
                        "SELECT character_id, mount_id, mount_name, mount_type, unlocked_at FROM character_mounts "
                        "WHERE character_id=?1 ORDER BY unlocked_at, mount_id");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        MountUnlockRow row;
        const auto text = [&](int column) {
            const unsigned char* value = sqlite3_column_text(statement.handle, column);
            return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        row.characterId = text(0);
        row.mountId = text(1);
        row.mountName = text(2);
        row.mountType = text(3);
        row.unlockedAt = text(4);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::unlock_character_mount(const MountUnlockRow& row, bool* inserted) {
    if (inserted != nullptr) {
        *inserted = false;
    }
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    const std::string when = row.unlockedAt.empty() ? now_iso8601() : row.unlockedAt;
    Statement statement(m_database,
                        "INSERT OR IGNORE INTO character_mounts(character_id, mount_id, mount_name, mount_type, unlocked_at) "
                        "VALUES(?1,?2,?3,?4,?5)");
    statement.bind(1, row.characterId);
    statement.bind(2, row.mountId);
    statement.bind(3, row.mountName);
    statement.bind(4, row.mountType);
    statement.bind(5, when);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    const bool changed = ok && sqlite3_changes(m_database) > 0;
    const bool done = end_write(ok);
    if (done && inserted != nullptr) {
        *inserted = changed;
    }
    return done;
}

MountStateRow Store::mount_state(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    MountStateRow row;
    row.characterId = characterId;
    if (m_database == nullptr) {
        return row;
    }
    Statement statement(m_database,
                        "SELECT active_mount_id, daily_feeds, feed_day FROM character_mount_state WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        const auto text = [&](int column) {
            const unsigned char* value = sqlite3_column_text(statement.handle, column);
            return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        row.activeMountId = text(0);
        row.dailyFeeds = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 1)));
        row.feedDay = text(2);
    }
    return row;
}

bool Store::save_mount_state(const MountStateRow& row) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_mount_state(character_id, active_mount_id, daily_feeds, feed_day) "
                        "VALUES(?1,?2,?3,?4) "
                        "ON CONFLICT(character_id) DO UPDATE SET "
                        "active_mount_id=excluded.active_mount_id, "
                        "daily_feeds=excluded.daily_feeds, "
                        "feed_day=excluded.feed_day");
    statement.bind(1, row.characterId);
    statement.bind(2, row.activeMountId);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.dailyFeeds));
    statement.bind(4, row.feedDay);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

bool Store::clear_character_mounts(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (!begin_write()) {
        return false;
    }
    bool ok = true;
    {
        Statement s1(m_database, "DELETE FROM character_mounts WHERE character_id=?1");
        s1.bind(1, characterId);
        ok = sqlite3_step(s1.handle) == SQLITE_DONE;
    }
    if (ok) {
        Statement s2(m_database, "DELETE FROM character_mount_state WHERE character_id=?1");
        s2.bind(1, characterId);
        ok = sqlite3_step(s2.handle) == SQLITE_DONE;
    }
    return end_write(ok);
}


std::string Store::equipped_title(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr) {
        return {};
    }
    Statement statement(m_database, "SELECT title_id FROM character_titles WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) != SQLITE_ROW) {
        return {};
    }
    const unsigned char* value = sqlite3_column_text(statement.handle, 0);
    return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
}

bool Store::set_equipped_title(const std::string& characterId, const std::string& titleId, std::int64_t atMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    if (titleId.empty()) {
        Statement statement(m_database, "DELETE FROM character_titles WHERE character_id=?1");
        statement.bind(1, characterId);
        const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
        return end_write(ok);
    }
    Statement statement(m_database, "INSERT INTO character_titles(character_id, title_id, equipped_at_ms) VALUES(?1,?2,?3) "
                                    "ON CONFLICT(character_id) DO UPDATE SET title_id=excluded.title_id, equipped_at_ms=excluded.equipped_at_ms");
    statement.bind(1, characterId);
    statement.bind(2, titleId);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(atMs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

std::optional<Store::CampBindRow> Store::camp_bind(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr) {
        return std::nullopt;
    }
    Statement statement(m_database, "SELECT camp_key, x, y, z, bound_at_ms FROM character_camp_binds WHERE character_id=?1");
    statement.bind(1, characterId);
    if (sqlite3_step(statement.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    CampBindRow row;
    const unsigned char* value = sqlite3_column_text(statement.handle, 0);
    row.campKey = value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
    row.x = sqlite3_column_double(statement.handle, 1);
    row.y = sqlite3_column_double(statement.handle, 2);
    row.z = sqlite3_column_double(statement.handle, 3);
    row.boundAtMs = static_cast<std::int64_t>(sqlite3_column_int64(statement.handle, 4));
    return row;
}

bool Store::set_camp_bind(const std::string& characterId, const CampBindRow& row) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_camp_binds(character_id, camp_key, x, y, z, bound_at_ms) VALUES(?1,?2,?3,?4,?5,?6) "
                                    "ON CONFLICT(character_id) DO UPDATE SET camp_key=excluded.camp_key, x=excluded.x, y=excluded.y, "
                                    "z=excluded.z, bound_at_ms=excluded.bound_at_ms");
    statement.bind(1, characterId);
    statement.bind(2, row.campKey);
    sqlite3_bind_double(statement.handle, 3, row.x);
    sqlite3_bind_double(statement.handle, 4, row.y);
    sqlite3_bind_double(statement.handle, 5, row.z);
    sqlite3_bind_int64(statement.handle, 6, static_cast<sqlite3_int64>(row.boundAtMs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

std::vector<DiscoveredPlaceRow> Store::list_discovered_places(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<DiscoveredPlaceRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    Statement statement(m_database,
                        "SELECT character_id, place_id, kind, discovered_at_ns FROM character_discovered_places "
                        "WHERE character_id=?1 ORDER BY discovered_at_ns, place_id");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        DiscoveredPlaceRow row;
        const auto text = [&](int column) {
            const unsigned char* value = sqlite3_column_text(statement.handle, column);
            return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        row.characterId = text(0);
        row.placeId = text(1);
        row.kind = text(2);
        row.discoveredAtNs = static_cast<std::int64_t>(sqlite3_column_int64(statement.handle, 3));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Store::mark_place_discovered(const std::string& characterId, const std::string& placeId, const std::string& kind,
                                  std::int64_t atNs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT OR IGNORE INTO character_discovered_places(character_id, place_id, kind, discovered_at_ns) "
                        "VALUES(?1,?2,?3,?4)");
    statement.bind(1, characterId);
    statement.bind(2, placeId);
    statement.bind(3, kind);
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(atNs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

bool Store::remove_discovered_place(const std::string& characterId, const std::string& placeId) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database, "DELETE FROM character_discovered_places WHERE character_id=?1 AND place_id=?2");
    statement.bind(1, characterId);
    statement.bind(2, placeId);
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

std::vector<AptitudeRow> Store::list_aptitude(const std::string& characterId) {
    std::lock_guard lock(m_mutex);
    std::vector<AptitudeRow> rows;
    if (m_database == nullptr) {
        return rows;
    }
    Statement statement(m_database,
                        "SELECT character_id, skill_id, aptitude_level, aptitude_notch, aptitude_xp "
                        "FROM character_aptitude WHERE character_id=?1 ORDER BY skill_id ASC");
    statement.bind(1, characterId);
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        AptitudeRow row;
        const auto text = [&](int column) -> std::string {
            const unsigned char* value = sqlite3_column_text(statement.handle, column);
            return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        row.characterId = text(0);
        row.skillId = text(1);
        row.aptitudeLevel = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 2)));
        row.aptitudeNotch = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 3)));
        row.aptitudeXp = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 4)));
        rows.push_back(std::move(row));
    }
    return rows;
}

AptitudeRow Store::aptitude_row(const std::string& characterId, const std::string& skillId) {
    std::lock_guard lock(m_mutex);
    AptitudeRow row;
    row.characterId = characterId;
    row.skillId = skillId;
    if (m_database == nullptr) {
        return row;
    }
    Statement statement(m_database,
                        "SELECT aptitude_level, aptitude_notch, aptitude_xp "
                        "FROM character_aptitude WHERE character_id=?1 AND skill_id=?2");
    statement.bind(1, characterId);
    statement.bind(2, skillId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        row.aptitudeLevel = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 0)));
        row.aptitudeNotch = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 1)));
        row.aptitudeXp = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 2)));
    }
    return row;
}

bool Store::save_aptitude(const AptitudeRow& row) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_aptitude(character_id, skill_id, aptitude_level, aptitude_notch, aptitude_xp) "
                        "VALUES(?1,?2,?3,?4,?5) "
                        "ON CONFLICT(character_id, skill_id) DO UPDATE SET "
                        "aptitude_level=excluded.aptitude_level, aptitude_notch=excluded.aptitude_notch, aptitude_xp=excluded.aptitude_xp");
    statement.bind(1, row.characterId);
    statement.bind(2, row.skillId);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.aptitudeLevel));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.aptitudeNotch));
    sqlite3_bind_int64(statement.handle, 5, static_cast<sqlite3_int64>(row.aptitudeXp));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

GypsumDailyRow Store::gypsum_daily(const std::string& characterId, const std::string& gypsumId) {
    std::lock_guard lock(m_mutex);
    GypsumDailyRow row;
    row.characterId = characterId;
    row.gypsumId = gypsumId;
    if (m_database == nullptr) {
        return row;
    }
    Statement statement(m_database,
                        "SELECT count, window_start_ms FROM character_gypsum_daily WHERE character_id=?1 AND gypsum_id=?2");
    statement.bind(1, characterId);
    statement.bind(2, gypsumId);
    if (sqlite3_step(statement.handle) == SQLITE_ROW) {
        row.count = static_cast<std::uint32_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(statement.handle, 0)));
        row.windowStartMs = static_cast<std::int64_t>(sqlite3_column_int64(statement.handle, 1));
    }
    return row;
}

bool Store::save_gypsum_daily(const GypsumDailyRow& row) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_gypsum_daily(character_id, gypsum_id, count, window_start_ms) "
                        "VALUES(?1,?2,?3,?4) "
                        "ON CONFLICT(character_id, gypsum_id) DO UPDATE SET "
                        "count=excluded.count, window_start_ms=excluded.window_start_ms");
    statement.bind(1, row.characterId);
    statement.bind(2, row.gypsumId);
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(row.count));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(row.windowStartMs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}


bool Store::has_daily_trial_claim(std::string_view characterId, std::string_view trialModeId, std::int64_t utcDay) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr) {
        return false;
    }
    Statement statement(m_database,
                        "SELECT 1 FROM character_daily_trial_claims "
                        "WHERE character_id=?1 AND trial_mode_id=?2 AND utc_day=?3 LIMIT 1");
    statement.bind(1, std::string(characterId));
    statement.bind(2, std::string(trialModeId));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(utcDay));
    return sqlite3_step(statement.handle) == SQLITE_ROW;
}

bool Store::write_daily_trial_claim(std::string_view characterId, std::string_view trialModeId, std::int64_t utcDay,
                                    std::int64_t claimedAtMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database,
                        "INSERT INTO character_daily_trial_claims(character_id, trial_mode_id, utc_day, claimed_at_ms) "
                        "VALUES(?1,?2,?3,?4) "
                        "ON CONFLICT(character_id, trial_mode_id, utc_day) DO NOTHING");
    statement.bind(1, std::string(characterId));
    statement.bind(2, std::string(trialModeId));
    sqlite3_bind_int64(statement.handle, 3, static_cast<sqlite3_int64>(utcDay));
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(claimedAtMs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
}

std::vector<std::string> Store::list_daily_trial_claims(std::string_view characterId, std::int64_t utcDay) {
    std::lock_guard lock(m_mutex);
    std::vector<std::string> modes;
    if (m_database == nullptr) {
        return modes;
    }
    Statement statement(m_database,
                        "SELECT trial_mode_id FROM character_daily_trial_claims "
                        "WHERE character_id=?1 AND utc_day=?2 ORDER BY trial_mode_id ASC");
    statement.bind(1, std::string(characterId));
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(utcDay));
    while (sqlite3_step(statement.handle) == SQLITE_ROW) {
        modes.push_back(column_text(statement.handle, 0));
    }
    return modes;
}

std::optional<std::vector<std::uint8_t>> Store::client_settings(const std::string& characterId, std::uint32_t messageType) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr) {
        return std::nullopt;
    }
    Statement statement(m_database, "SELECT payload FROM character_client_settings WHERE character_id=?1 AND message_type=?2");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(messageType));
    if (sqlite3_step(statement.handle) != SQLITE_ROW) {
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement.handle, 0));
    const int size = sqlite3_column_bytes(statement.handle, 0);
    if (bytes == nullptr || size <= 0) {
        return std::vector<std::uint8_t>{};
    }
    return std::vector<std::uint8_t>(bytes, bytes + size);
}

bool Store::set_client_settings(const std::string& characterId, std::uint32_t messageType, std::span<const std::uint8_t> payload,
                                std::int64_t updatedAtMs) {
    std::lock_guard lock(m_mutex);
    if (m_database == nullptr || !begin_write()) {
        return false;
    }
    Statement statement(m_database, "INSERT INTO character_client_settings(character_id, message_type, payload, updated_at_ms) "
                                    "VALUES(?1,?2,?3,?4) ON CONFLICT(character_id, message_type) DO UPDATE SET "
                                    "payload=excluded.payload, updated_at_ms=excluded.updated_at_ms");
    statement.bind(1, characterId);
    sqlite3_bind_int64(statement.handle, 2, static_cast<sqlite3_int64>(messageType));
    sqlite3_bind_blob(statement.handle, 3, payload.data(), static_cast<int>(payload.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(statement.handle, 4, static_cast<sqlite3_int64>(updatedAtMs));
    const bool ok = sqlite3_step(statement.handle) == SQLITE_DONE;
    return end_write(ok);
    return ok;
}

} // namespace soulwarden::backend::state
