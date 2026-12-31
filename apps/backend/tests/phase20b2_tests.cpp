// Phase 20B-2: PvP crate tiers (Outpost Rush, Capture the Flag, War) and the teleporters (InteractTeleporter, action 82).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/fishing_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/housing_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/mission_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/teleporter_destinations.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/instances.h"
#include "world/interactions.h"
#include "world/ownership.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

struct Clock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct Sink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

std::filesystem::path p20b2_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

struct Live {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::AppearanceTables appearance;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::CreatureData creatures;
    gamedata::LootTables loot;
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    gamedata::InteractionData interactions;
    gamedata::GameModes modes;
    gamedata::LevelFolder levels;
    gamedata::FishingData fishing;
    gamedata::HousingData housing;
    gamedata::MissionData missions;
    Clock clock;
    Sink sinks[4];
    std::unique_ptr<world::World> world;
    bool ok{false};

    explicit Live(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((p20b2_gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
        const std::filesystem::path dir = p20b2_gamedata_dir();
        const bool loaded = store.open(dbPath.string()) && catalog.load((dir / "item-catalog.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && missions.load((dir / "mission-data.json").string());
        check(loaded, std::string(name) + ": the live game data loads");
        if (!loaded) {
            return;
        }
        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.progressionTables = &progression;
        opts.creatureData = &creatures;
        opts.lootTables = &loot;
        opts.questData = &quests;
        opts.poiData = &pois;
        opts.interactionData = &interactions;
        opts.gameModes = &modes;
        opts.levelSource = &levels;
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.missionData = &missions;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        ok = true;
    }
    ~Live() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    world::Entity* spawn(const std::string& cid, std::uint64_t sid, state::WorldPosition pos) {
        const std::string steam = "7656119800020" + std::to_string(sid);
        const Player player = add_player(store, steam, "P20B2" + std::to_string(sid), cid, "P20B2" + std::to_string(sid), pos);
        const world::EnterResult entered =
            world->enter(static_cast<world::SessionId>(sid), sinks[sid % 4], cid, player.account.personaId);
        world::Entity* e = world->find_character(cid);
        check(entered.entity != nullptr && e != nullptr, "P20B2: enter world " + cid);
        if (e != nullptr) {
            e->progression.level = 65;
        }
        return e;
    }
};

std::uint32_t count_prefix(const world::Entity& e, const std::string& prefix) {
    std::uint32_t n = 0;
    for (const auto& slot : e.bag.slots) {
        if (slot.item && slot.item->itemId.rfind(prefix, 0) == 0) {
            n += slot.item->quantity;
        }
    }
    return n;
}

std::string bag_text(const world::Entity& e) {
    std::string s;
    for (const auto& slot : e.bag.slots) {
        if (slot.item) {
            s += (s.empty() ? "" : ", ") + slot.item->itemId + " x" + std::to_string(slot.item->quantity);
        }
    }
    return s;
}

const std::string kA = "p20b2-a";
const std::string kB = "p20b2-b";

struct Match {
    Live live;
    world::Entity* a{nullptr};
    world::Entity* b{nullptr};
    explicit Match(const char* db) : live(db) {}
    bool start(const char* mode, const world::PvpMatchOptions& opts) {
        if (!live.ok) {
            return false;
        }
        a = live.spawn(kA, 201, {9300.0F, 3300.0F, 50.0F});
        b = live.spawn(kB, 202, {9305.0F, 3300.0F, 50.0F});
        if (a == nullptr || b == nullptr) {
            return false;
        }
        (void)live.world->instances().queue_pvp_mode(kA, mode, opts);
        const world::PvpQueueResult launched = live.world->instances().queue_pvp_mode(kB, mode, opts);
        check(launched.launched, std::string("P20B2: ") + mode + " launches");
        return launched.launched;
    }
    void tick(int seconds) {
        live.clock.advance(std::chrono::seconds(seconds));
        live.world->instances().tick();
    }
    bool ended() const { return a->space == world::kMainSpace && b->space == world::kMainSpace; }
    void run_until_end(int maxSteps) {
        for (int i = 0; i < maxSteps && !ended(); ++i) {
            tick(1);
        }
    }
};

// ---------------------------------------------------------------- crates

void p20b2_opr_loss_and_narrow_win(const Options&) {
    // Target 1000, short timer: A holds Sun for a few points, B has 0: a narrow win on time.
    Match m("soulwarden-p20b2-opr1.sqlite");
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.targetScore = 1000;
    opts.timeLimitSeconds = 20;
    if (!m.start("OutpostRush", opts)) {
        return;
    }
    const world::Instance* opr = m.live.world->instances().instance_of(kA);
    check(opr != nullptr && !opr->pvpMatch.objectives.empty(), "P20B2C1: the OPR match has objectives");
    if (opr == nullptr) {
        return;
    }
    const std::uint8_t teamA = opr->members.at(kA).pvpTeam;
    m.a->position = opr->pvpMatch.objectives[0].position;
    m.run_until_end(40);
    check(m.ended(), "P20B2C1: the OPR match ends on its timer");
    world::Entity* winner = teamA == 1 ? m.a : m.b;
    world::Entity* loser = teamA == 1 ? m.b : m.a;
    note("P20B2C1 winner bag: " + bag_text(*winner));
    note("P20B2C1 loser bag: " + bag_text(*loser));
    check(count_prefix(*winner, "OutpostRushRewardL6") == 1, "P20B2C1: the winner of the narrow OPR win gets one OPR crate");
    check(count_prefix(*winner, "DarkMatter") == 10, "P20B2C1: a narrow OPR win gives the T2 table (10 DarkMatter)");
    check(count_prefix(*loser, "OutpostRushRewardL6") == 1, "P20B2C1: the loser gets one OPR crate");
    check(count_prefix(*loser, "DarkMatter") == 7, "P20B2C1: an OPR loss gives the loss table (7 DarkMatter)");
}

void p20b2_opr_big_win(const Options&) {
    // Target 60: A takes Sun and holds it to 60-0: margin 100% of the cap, full presence: T4.
    Match m("soulwarden-p20b2-opr2.sqlite");
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.targetScore = 60;
    if (!m.start("OutpostRush", opts)) {
        return;
    }
    const world::Instance* opr = m.live.world->instances().instance_of(kA);
    if (opr == nullptr) {
        return;
    }
    const std::uint8_t teamA = opr->members.at(kA).pvpTeam;
    m.a->position = opr->pvpMatch.objectives[0].position;
    m.run_until_end(60);
    check(m.ended(), "P20B2C2: the OPR match ends at the target score");
    world::Entity* winner = teamA == 1 ? m.a : m.b;
    world::Entity* loser = teamA == 1 ? m.b : m.a;
    note("P20B2C2 winner bag: " + bag_text(*winner));
    check(count_prefix(*winner, "DarkMatter") == 20, "P20B2C2: a big OPR win (60-0) with full presence gives T4 (20 DarkMatter)");
    check(count_prefix(*loser, "DarkMatter") == 7, "P20B2C2: the OPR loser gets the loss table (7 DarkMatter)");

    // No double grant: more ticks after the end change nothing.
    const std::uint32_t before = count_prefix(*winner, "DarkMatter") + count_prefix(*winner, "OutpostRushRewardL6");
    for (int i = 0; i < 5; ++i) {
        m.tick(5);
    }
    check(count_prefix(*winner, "DarkMatter") + count_prefix(*winner, "OutpostRushRewardL6") == before,
          "P20B2C2: no second crate after the match ended");
}

void p20b2_opr_big_win_low_presence(const Options&) {
    Match m("soulwarden-p20b2-opr3.sqlite");
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.targetScore = 60;
    if (!m.start("OutpostRush", opts)) {
        return;
    }
    const world::Instance* opr = m.live.world->instances().instance_of(kA);
    if (opr == nullptr) {
        return;
    }
    const std::uint8_t teamA = opr->members.at(kA).pvpTeam;
    m.a->position = opr->pvpMatch.objectives[0].position;
    // Play until close to the end, then mark the winner as joined late (less than half of the match present).
    for (int i = 0; i < 60 && !m.ended(); ++i) {
        m.tick(1);
        const world::Instance* now = m.live.world->instances().instance_of(kA);
        if (now == nullptr) {
            break;
        }
        if (now->pvpMatch.scores[teamA - 1] >= 40) {
            auto* mutableMatch = const_cast<world::Instance*>(now);
            mutableMatch->members.at(kA).joinedAt = m.live.clock.now();
            break;
        }
    }
    m.run_until_end(60);
    check(m.ended(), "P20B2C3: the OPR match ends");
    world::Entity* winner = teamA == 1 ? m.a : m.b;
    note("P20B2C3 winner bag: " + bag_text(*winner));
    check(count_prefix(*winner, "DarkMatter") == 10,
          "P20B2C3: a big OPR win with low presence of the winner gives T2 (10 DarkMatter)");
}

void p20b2_ctf(const Options&) {
    // Target 1: A takes B's flag and returns: 1-0, margin 100%: T4 for the winner, the loss table for the loser.
    Match m("soulwarden-p20b2-ctf.sqlite");
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.targetScore = 1;
    if (!m.start("CaptureTheFlag", opts)) {
        return;
    }
    const world::Instance* ctf = m.live.world->instances().instance_of(kA);
    check(ctf != nullptr && ctf->pvpMatch.objectives.size() == 2, "P20B2C4: CTF has 2 flag bases");
    if (ctf == nullptr) {
        return;
    }
    const std::uint8_t teamA = ctf->members.at(kA).pvpTeam;
    const std::size_t own = teamA == 1 ? 0U : 1U;
    m.a->position = ctf->pvpMatch.objectives[1U - own].position;
    m.tick(1);
    m.a->position = ctf->pvpMatch.objectives[own].position;
    m.tick(1);
    m.run_until_end(5);
    check(m.ended(), "P20B2C4: the CTF match ends");
    world::Entity* winner = m.a;
    world::Entity* loser = m.b;
    note("P20B2C4 A bag: " + bag_text(*winner));
    note("P20B2C4 B bag: " + bag_text(*loser));
    check(count_prefix(*winner, "CaptureTheFlagRewardL6") == 1, "P20B2C4: the CTF winner gets a CTF crate");
    check(count_prefix(*winner, "DarkMatter") == 20, "P20B2C4: the CTF win 1-0 with full presence gives T4 (20 DarkMatter)");
    check(count_prefix(*loser, "CaptureTheFlagRewardL6") == 1, "P20B2C4: the CTF loser gets a CTF crate");
    check(count_prefix(*loser, "DarkMatter") == 7, "P20B2C4: a CTF loss gives the loss table (7 DarkMatter)");
}

void p20b2_war(const Options&) {
    // War ends on its timer: the defenders win. Both sides get WarEvent.
    Match m("soulwarden-p20b2-war.sqlite");
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.timeLimitSeconds = 10;
    if (!m.start("War", opts)) {
        return;
    }
    m.run_until_end(20);
    check(m.ended(), "P20B2C5: the War ends on its timer");
    note("P20B2C5 A bag: " + bag_text(*m.a));
    note("P20B2C5 B bag: " + bag_text(*m.b));
    check(count_prefix(*m.a, "WarRewardContainer") == 1 && count_prefix(*m.b, "WarRewardContainer") == 1,
          "P20B2C5: War gives the WarEvent container to both sides");
}

// ---------------------------------------------------------------- teleporters

const gamedata::InteractionObject* object_by_key(const gamedata::InteractionData& data, const std::string& key) {
    for (const gamedata::InteractionObject& o : data.objects()) {
        if (o.key == key) {
            return &o;
        }
    }
    return nullptr;
}

world::InteractionVerdict use_teleporter(Live& live, world::SessionId session, const std::string& key) {
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, key);
    if (obj == nullptr) {
        return world::InteractionVerdict::unknownObject;
    }
    const std::uint32_t teleporter = gamedata::interaction_option_id("InteractTeleporter");
    for (std::uint32_t bi = 0; bi < obj->bounds.size(); ++bi) {
        for (const gamedata::BoundOption& item : obj->bounds[bi].options) {
            const gamedata::InteractionOption& row = live.interactions.options()[item.option];
            if (row.id != teleporter) {
                continue;
            }
            world::InteractionRequest request;
            request.object.actor = obj->actor;
            request.object.group = obj->group;
            request.object.target = obj->bounds[bi].target;
            request.action = row.action;
            request.baseAction = row.committed ? row.action : 0;
            request.optionEntity = item.entity;
            request.optionId = row.id;
            request.committed = row.committed;
            return live.world->interactions().request(session, request);
        }
    }
    return world::InteractionVerdict::unknownOption;
}

float dist(const state::WorldPosition& a, const state::WorldPosition& b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

void p20b2_mammoth_teleporter(const Options&) {
    Live live("soulwarden-p20b2-mammoth.sqlite");
    if (!live.ok) {
        return;
    }
    const std::string key = "7b1b533e-855c-e613-b951-b366890c993e";
    const gamedata::InteractionObject* gate = object_by_key(live.interactions, key);
    check(gate != nullptr, "P20B2T1: the Mammoth trial teleporter is in the interaction data");
    const gamedata::TeleporterDestination* dest = gamedata::teleporter_destination(key);
    check(dest != nullptr, "P20B2T1: the Mammoth trial teleporter has a destination");
    check(gamedata::teleporter_destination_count() == 89, "P20B2T1: the teleporter table has 89 destinations (87, and the Ebonscale and Season 4 exits of Phase 20)");
    if (gate == nullptr || dest == nullptr) {
        return;
    }
    world::Entity* a = live.spawn(kA, 201, gate->bounds[0].position);
    if (a == nullptr) {
        return;
    }
    a->position = gate->bounds[0].position;
    a->positionEstimated = false;
    // Without the trial achievement the gate of the data stays closed.
    const world::InteractionVerdict gated = use_teleporter(live, 201, key);
    check(gated != world::InteractionVerdict::accepted && dist(a->position, gate->bounds[0].position) < 0.5F,
          "P20B2T1: before the Mammoth trial is complete the teleporter is refused (verdict " + std::to_string(static_cast<int>(gated)) + ")");
    const auto bit = live.world->ownership().achievement_bit("09A_M11_MammothTrialComplete");
    check(bit.has_value(), "P20B2T1: the achievement 09A_M11_MammothTrialComplete exists");
    if (!bit) {
        return;
    }
    a->achievements.push_back(*bit);
    std::sort(a->achievements.begin(), a->achievements.end());
    const world::InteractionVerdict used = use_teleporter(live, 201, key);
    a = live.world->find_character(kA);
    note("P20B2T1 verdict " + std::to_string(static_cast<int>(used)) + " position " + std::to_string(a->position.x) + " "
         + std::to_string(a->position.y) + " " + std::to_string(a->position.z));
    check(used == world::InteractionVerdict::accepted,
          "P20B2T1: after the Mammoth trial the teleporter is accepted (verdict " + std::to_string(static_cast<int>(used)) + ")");
    check(dist(a->position, dest->destination) < 0.5F, "P20B2T1: the Mammoth teleporter moves the player to its destination");
}

void p20b2_unresolved_teleporter(const Options&) {
    Live live("soulwarden-p20b2-unresolved.sqlite");
    if (!live.ok) {
        return;
    }
    // Phase 20: the Necropolis teleporter is no longer refused (its pads have destinations; phase20t_tests.cpp).
    check(!gamedata::teleporter_refused("b93dc1c6-4c92-5a50-986a-9889275dc2d5"), "P20B2T2: the Necropolis teleporter is not refused");
    const std::string key = "b93dc1c6-4c92-5a50-986a-9889275dc2d5";
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, key);
    check(obj != nullptr, "P20B2T2: the Necropolis teleporter is in the interaction data");
    if (obj == nullptr) {
        return;
    }
    world::Entity* a = live.spawn(kA, 201, obj->bounds[0].position);
    if (a == nullptr) {
        return;
    }
    a->position = obj->bounds[0].position;
    a->positionEstimated = false;
    const state::WorldPosition before = a->position;
    const world::InteractionVerdict verdict = use_teleporter(live, 201, key);
    a = live.world->find_character(kA);
    // Phase 20: the Necropolis pads have destinations (phase20t_tests.cpp). The first bound is slot 31, a wrong pad of group 1, which
    // goes back to the puzzle-start landing.
    (void)before;
    check(verdict == world::InteractionVerdict::accepted,
          "P20B2T2: the Necropolis pad is accepted (verdict " + std::to_string(static_cast<int>(verdict)) + ")");
    check(a != nullptr && dist(a->position, state::WorldPosition{4590.205F, 9210.449F, 365.021F}) < 0.5F,
          "P20B2T2: the wrong Necropolis pad moves the player to the puzzle-start landing");

}

} // namespace

std::vector<Case> phase20b2_cases() {
    return {
        {"P20B2C1", "Phase 20B-2: OPR loss gives the loss table, a narrow OPR win gives T2", p20b2_opr_loss_and_narrow_win},
        {"P20B2C2", "Phase 20B-2: a big OPR win with full presence gives T4, no double grant", p20b2_opr_big_win},
        {"P20B2C3", "Phase 20B-2: a big OPR win with low presence gives T2", p20b2_opr_big_win_low_presence},
        {"P20B2C4", "Phase 20B-2: CTF win and loss crates", p20b2_ctf},
        {"P20B2C5", "Phase 20B-2: War gives WarEvent to both sides", p20b2_war},
        {"P20B2T1", "Phase 20B-2: the Mammoth trial teleporter moves the player to its destination", p20b2_mammoth_teleporter},
        {"P20B2T2", "Phase 20B-2: an unresolved teleporter is refused without moving the player", p20b2_unresolved_teleporter},
    };
}

} // namespace soulwarden::backend::tests
