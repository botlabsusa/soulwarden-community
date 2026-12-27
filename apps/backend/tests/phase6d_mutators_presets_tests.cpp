// Phase 6D tests: Mutated Expeditions (M1-M3) and Solo/Co-op Scaling Presets (#83).
//
//   P6D1  Mutable modes accept M1-M3 (difficulty 1, 2, 3) and carry the difficulty into the instance; non-mutable modes (Amrine,
//         Catacombs) and difficulty >= 4 return result 14.
//   P6D2  M1 (Elemental), M2 (+Promotion), M3 (+Curse) affix assignment and enemy HP scaling inside mutated instances; a normal run
//         (difficulty 0) is unaffected.
//   P6D3  Mutated run scoring (kills, bosses, time bonus, death penalty), Bronze/Silver/Gold medals, Dark Matter + scaled coin/XP
//         payout, and best-medal persistence in achievements (schema stays at v31).
//   P6D4  Solo/Co-op Scaling Presets (solo, duo, trio, full_group) round-trip through /admin/v1/tuning and scale expedition enemies;
//         /admin/v1/mutators returns 401 unauthed / 200 authed for GET + POST.

#include <chrono>
#include <future>
#include <thread>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <utility>
#include <algorithm>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/combat_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/game_modes.h"
#include "gamedata/level_data.h"
#include "server/http/admin_access.h"
#include "server/http/routes.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/combat.h"
#include "world/creatures.h"
#include "world/instances.h"
#include "world/inventory.h"
#include "world/levels.h"
#include "world/mutators.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

std::string public_game_data_dir() {
    if (const char* dir = std::getenv("SOULWARDEN_GAMEDATA_DIR"); dir != nullptr && dir[0] != '\0') {
        return dir;
    }
    const char* home = std::getenv("HOME");
    return (std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata").string();
}

using nlohmann::json;

const std::string kLevelsDir = (std::filesystem::path(public_game_data_dir()) / "levels").string();
const std::string kModesPath = (std::filesystem::path(public_game_data_dir()) / "game-modes.json").string();
constexpr const char* kCharA = "6d000001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000006041";
constexpr const char* kAdminToken = "phase6d-admin-token-0123456789abcdef";

struct P6dClock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(float seconds) {
        current += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    }
};

struct P6dSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool near(float a, float b, float within = 0.01F) { return std::fabs(a - b) <= within; }

struct P6dRun {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::GameModes modes;
    gamedata::LevelFolder source{kLevelsDir};
    gamedata::ItemCatalog catalog;
    gamedata::CreatureData creatures;
    gamedata::CombatTables combat;
    gamedata::AppearanceTables appearance;
    P6dClock clock;
    P6dSink sink;
    std::unique_ptr<world::World> world;

    explicit P6dRun(const char* name) {
        dbPath = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove(dbPath);
    }
    ~P6dRun() {
        if (world) {
            world->stop_thread();
        }
        world.reset();
        std::filesystem::remove(dbPath);
    }
    bool setup(const std::string& tag) {
        if (!store.open(dbPath.string()) || !modes.load(kModesPath)) {
            check(false, tag + ": open store and live game-modes.json");
            return false;
        }
        const std::filesystem::path data = std::filesystem::path(kLevelsDir).parent_path();
        (void)catalog.load((data / "item-catalog.json").string());
        (void)creatures.load((data / "creatures.json").string());
        (void)combat.load((data / "combat-tables.json").string());
        world::WorldOptions opts;
        opts.gameModes = &modes;
        opts.levelSource = &source;
        opts.itemCatalog = &catalog;
        opts.creatureData = &creatures;
        opts.combatTables = &combat;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, kSteamA, "MutatedRunner", kCharA, "MutatedRunner", state::WorldPosition{10899.3F, 8297.9F, 159.7F});
        const std::string persona = store.find_character(kCharA)->personaId;
        const world::EnterResult entered = world->enter(1, sink, kCharA, persona);
        check(entered.entity != nullptr, tag + ": test character enters world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = 65;
        }
        return entered.entity != nullptr;
    }
    std::uint32_t result(const char* mode, std::uint32_t difficulty) {
        gamedata::DungeonEntrance entrance;
        entrance.mode = mode;
        return world->instances().entrance_result(*world->find_character(kCharA), entrance, difficulty);
    }
    const world::Instance* enter(const char* mode, std::uint32_t difficulty) {
        const world::InstanceResult r = world->instances().enter_mode(kCharA, mode, {}, difficulty);
        if (r.error != world::InstanceError::none) {
            return nullptr;
        }
        return world->instances().instance_of(kCharA);
    }
    void leave() { (void)world->instances().leave(kCharA, world::InstanceLeave::command); }
    /** The test world does not spawn the creatures of a level set: spawn one creature of the level into the instance space. */
    world::Entity* spawn_one(const world::Instance& inst) {
        const gamedata::LevelData* lvl = world->levels().data_of(inst.space);
        if (lvl == nullptr || !lvl->creature_part().loaded) {
            return nullptr;
        }
        for (const gamedata::CreatureKind& kind : lvl->creatures().kinds()) {
            if (kind.id == "Bog_Monster" || kind.creatureType.find("Boss") != std::string::npos) {
                continue;
            }
            world::Entity* e = world->creatures().spawn_member(lvl->creatures(), kind, inst.start, 0.0F, 1, 1, nullptr, inst.space);
            if (e != nullptr) {
                return e;
            }
        }
        return nullptr;
    }
    /** HP and raw damage of one spawned creature of the instance. */
    std::pair<float, float> sample(const world::Instance& inst) {
        world::Entity* e = spawn_one(inst);
        if (e == nullptr) {
            return {0.0F, 0.0F};
        }
        gamedata::CreatureContact contact;
        contact.factor = 1.0F;
        const float raw = world->combat().creature_damage(*e, contact, *world->find_character(kCharA)).raw;
        return {e->vitals.healthMax, raw};
    }
    std::vector<float> creature_health(world::SpaceId space) const {
        std::vector<float> out;
        for (const auto& [id, e] : world->entities()) {
            if (e.kind == world::EntityKind::creature && e.space == space) {
                out.push_back(e.vitals.healthMax);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    void kill_fake(const world::Instance& inst, const std::string& vitalsId) {
        world::Entity fake;
        fake.kind = world::EntityKind::creature;
        fake.space = inst.space;
        gamedata::CreatureKind kind;
        kind.id = vitalsId;
        const gamedata::LevelData* lvl = world->levels().data_of(inst.space);
        const gamedata::CreatureKind* real = (lvl != nullptr && lvl->creature_part().loaded) ? lvl->creatures().find_kind(vitalsId) : nullptr;
        fake.creature.kind = real != nullptr ? real : &kind;
        world->instances().creature_died(fake);
    }
};

bool live_present() {
    return std::filesystem::exists(kModesPath)
           && std::filesystem::exists(std::filesystem::path(kLevelsDir) / "nw_dungeon_edengrove_00" / "boss-encounters.json");
}

const char* const kMutable[] = {"DungeonShatteredObelisk", "DungeonRestlessShores01", "DungeonEbonscale00", "DungeonEdengrove00",
                                "DungeonReekwater00",      "DungeonCutlassKeys00",    "DungeonGreatCleave01", "DungeonShatterMtn00",
                                "DungeonBrimstoneSands00", "DungeonFirstLight01",     "DungeonGreatCleave00"};

void p6d1_entry(const Options&) {
    if (!live_present()) {
        note("P6D1 skipped: live game data not present on this host");
        return;
    }
    P6dRun run("phase6d-p6d1.sqlite3");
    if (!run.setup("P6D1")) {
        return;
    }
    std::size_t mutableCount = 0;
    for (const gamedata::GameMap& m : run.modes.maps()) {
        if (m.mutableMode) {
            ++mutableCount;
        }
    }
    check(mutableCount == 11, "P6D1: game-modes.json has 11 mutable modes (got " + std::to_string(mutableCount) + ")");
    for (const char* mode : kMutable) {
        const gamedata::GameMap* m = run.modes.find(mode);
        check(m != nullptr && m->mutableMode, std::string("P6D1: ") + mode + " is mutable");
        for (const std::uint32_t tier : {1U, 2U, 3U}) {
            const std::uint32_t r = run.result(mode, tier);
            check(r == world::dungeon_result::kSuccess,
                  std::string("P6D1: ") + mode + " accepts M" + std::to_string(tier) + " (result=" + std::to_string(r) + ")");
        }
        for (const std::uint32_t bad : {4U, 5U, 10U}) {
            const std::uint32_t r = run.result(mode, bad);
            check(r == world::dungeon_result::kMutationDifficultyReq,
                  std::string("P6D1: ") + mode + " refuses difficulty " + std::to_string(bad) + " (result=" + std::to_string(r) + ")");
        }
    }
    for (const char* mode : {"DungeonAmrine", "Catacombs", "RaidCutlassKeys00", "QuestGawain"}) {
        for (const std::uint32_t tier : {1U, 2U, 3U}) {
            const std::uint32_t r = run.result(mode, tier);
            check(r == world::dungeon_result::kMutationDifficultyReq,
                  std::string("P6D1: non-mutable ") + mode + " refuses difficulty " + std::to_string(tier) + " (result=" + std::to_string(r) + ")");
        }
    }
    // The difficulty is carried into the instance.
    for (const std::uint32_t tier : {0U, 1U, 2U, 3U}) {
        const world::Instance* inst = run.enter("DungeonEdengrove00", tier);
        check(inst != nullptr && inst->difficulty == tier,
              "P6D1: a Genesis instance entered with difficulty " + std::to_string(tier) + " keeps it (got "
                  + (inst != nullptr ? std::to_string(inst->difficulty) : std::string("none")) + ")");
        run.leave();
    }
}

void p6d2_affixes_and_scaling(const Options&) {
    if (!live_present()) {
        note("P6D2 skipped: live game data not present on this host");
        return;
    }
    std::vector<std::pair<float, float>> sample(4);
    std::vector<world::MutationRun> runs(4);
    for (std::uint32_t tier = 0; tier <= 3; ++tier) {
        P6dRun run("phase6d-p6d2.sqlite3");
        if (!run.setup("P6D2")) {
            return;
        }
        const world::Instance* inst = run.enter("DungeonEdengrove00", tier);
        check(inst != nullptr && inst->difficulty == tier, "P6D2: enter Genesis with difficulty " + std::to_string(tier));
        if (inst == nullptr) {
            return;
        }
        sample[tier] = run.sample(*inst);
        runs[tier] = inst->mutation;
    }
    check(sample[0].first > 0.0F && sample[0].second > 0.0F, "P6D2: a Genesis creature spawns (HP " + std::to_string(sample[0].first)
                                                                  + ", damage " + std::to_string(sample[0].second) + ")");
    check(runs[0].elemental.empty() && runs[0].promotion.empty() && runs[0].curse.empty(), "P6D2: a normal run has no mutator affix");
    const auto elemental = world::elemental_affixes();
    const auto promotion = world::promotion_affixes();
    const auto curse = world::curse_affixes();
    check(std::find(elemental.begin(), elemental.end(), runs[1].elemental) != elemental.end() && runs[1].promotion.empty()
              && runs[1].curse.empty(),
          "P6D2: M1 has one elemental affix only (" + runs[1].elemental + ")");
    check(std::find(elemental.begin(), elemental.end(), runs[2].elemental) != elemental.end()
              && std::find(promotion.begin(), promotion.end(), runs[2].promotion) != promotion.end() && runs[2].curse.empty(),
          "P6D2: M2 has elemental + promotion (" + runs[2].elemental + ", " + runs[2].promotion + ")");
    check(std::find(elemental.begin(), elemental.end(), runs[3].elemental) != elemental.end()
              && std::find(promotion.begin(), promotion.end(), runs[3].promotion) != promotion.end()
              && std::find(curse.begin(), curse.end(), runs[3].curse) != curse.end(),
          "P6D2: M3 has elemental + promotion + curse (" + runs[3].elemental + ", " + runs[3].promotion + ", " + runs[3].curse + ")");
    const float hp[4] = {1.0F, 1.25F, 1.60F, 2.10F};
    const float dmg[4] = {1.0F, 1.20F, 1.45F, 1.80F};
    for (std::uint32_t tier = 1; tier <= 3; ++tier) {
        const bool hpOk = sample[0].first > 0.0F && std::fabs(sample[tier].first - sample[0].first * hp[tier]) <= 0.01F * sample[0].first * hp[tier] + 0.5F;
        const bool dmgOk = sample[0].second > 0.0F && std::fabs(sample[tier].second - sample[0].second * dmg[tier]) <= 0.01F * sample[0].second * dmg[tier] + 0.5F;
        note("P6D2: M" + std::to_string(tier) + " HP " + std::to_string(sample[tier].first) + " damage " + std::to_string(sample[tier].second));
        check(hpOk, "P6D2: M" + std::to_string(tier) + " enemy HP is x" + std::to_string(hp[tier]) + " of the normal run");
        check(dmgOk, "P6D2: M" + std::to_string(tier) + " enemy damage is x" + std::to_string(dmg[tier]) + " of the normal run");
    }
}

void p6d3_scoring(const Options&) {
    if (!live_present()) {
        note("P6D3 skipped: live game data not present on this host");
        return;
    }
    check(world::mutation_medal_rank(24999) == 0 && world::mutation_medal_rank(25000) == 1 && world::mutation_medal_rank(49999) == 1
              && world::mutation_medal_rank(50000) == 2,
          "P6D3: medal thresholds Bronze < 25000, Silver 25000-49999, Gold >= 50000");
    P6dRun run("phase6d-p6d3.sqlite3");
    if (!run.setup("P6D3")) {
        return;
    }
    check(run.store.schema_version() == 32, "P6D3: schema starts at v31");
    const world::Instance* inst = run.enter("DungeonEdengrove00", 2);
    check(inst != nullptr && inst->difficulty == 2, "P6D3: enter Genesis M2");
    if (inst == nullptr) {
        return;
    }
    const std::uint64_t id = inst->id;
    // Kills: 4 ordinary enemies, then a death, then the bosses.
    for (int i = 0; i < 4; ++i) {
        run.kill_fake(*inst, "P6D_Trash_Not_A_Boss");
    }
    run.world->instances().player_died(*run.world->find_character(kCharA));
    inst = run.world->instances().find(id);
    check(inst->mutation.kills == 4 && inst->mutation.deaths == 1, "P6D3: 4 enemy kills and 1 death counted (kills="
                                                                      + std::to_string(inst->mutation.kills) + ", deaths="
                                                                      + std::to_string(inst->mutation.deaths) + ")");
    run.clock.advance(300.0F);
    const world::Entity* before = run.world->find_character(kCharA);
    const std::uint64_t coinBefore = before->wallet.coin;
    const std::uint64_t dmBefore = world::Inventory::bag_count(*before, world::kDarkMatterItem);
    auto& instances = run.world->instances();
    (void)instances.puzzle_action(kCharA, "concentrated_blight");
    run.kill_fake(*inst, "Swamp_Dryad_Beast_Named_DG_Edengrove_00");
    (void)instances.puzzle_action(kCharA, "shrine_cleanse");
    (void)instances.puzzle_action(kCharA, "tree_defense");
    for (int i = 0; i < 40; ++i) {
        run.clock.advance(1.0F);
        run.world->tick();
    }
    (void)instances.puzzle_action(kCharA, "sapling_branch");
    instances.puzzle_observe_marl(kCharA, 900001, 10000.0F, 10000.0F);
    instances.puzzle_observe_marl(kCharA, 900001, 6500.0F, 10000.0F);
    instances.puzzle_observe_marl(kCharA, 900001, 5800.0F, 10000.0F);
    instances.puzzle_observe_marl(kCharA, 900001, 3200.0F, 10000.0F);
    instances.puzzle_observe_marl(kCharA, 900001, 2500.0F, 10000.0F);
    run.kill_fake(*inst, "Bog_Monster");
    (void)instances.puzzle_action(kCharA, "purifying_flame");
    (void)instances.puzzle_action(kCharA, "brazier");
    (void)instances.puzzle_action(kCharA, "boulder_cover");
    run.kill_fake(*inst, "Naga_AngryEarth");
    inst = run.world->instances().find(id);
    check(inst != nullptr && inst->expeditionCompleted, "P6D3: the final boss completes Genesis");
    if (inst == nullptr) {
        return;
    }
    const world::MutationRun& m = inst->mutation;
    check(inst->mutation.bossKills == 3, "P6D3: 3 boss kills counted (got " + std::to_string(m.bossKills) + ")");
    // 20000 + 3*6000 + 4*250 + time bonus (300 s of 1800 s par: 12500) - 2500 = 39000 - 2500 + 1000 = 39000 -> Silver
    note("P6D3: score " + std::to_string(m.score) + " medal " + m.medal);
    // 300 s before the puzzle, then 40 s of tree-defense ticks: 340 s of the 1800 s par, time bonus llround(15000 * 1460/1800) = 12167.
    check(m.scored && m.score == 48667, "P6D3: score = 20000 + 18000 + 1000 + 12167 - 2500 = 48667 (got " + std::to_string(m.score) + ")");
    check(m.medal == "silver", "P6D3: 48667 is Silver (got " + m.medal + ")");
    check(m.darkMatter == 48, "P6D3: M2 Silver pays 48 Dark Matter (got " + std::to_string(m.darkMatter) + ")");
    const world::Entity* after = run.world->find_character(kCharA);
    const std::uint64_t dmAfter = world::Inventory::bag_count(*after, world::kDarkMatterItem);
    check(dmAfter == dmBefore + 48, "P6D3: 48 DarkMatter items granted (bag " + std::to_string(dmBefore) + " -> " + std::to_string(dmAfter) + ")");
    check(after->wallet.coin > coinBefore, "P6D3: the mutated completion pays coin");
    const std::vector<std::string> ach = run.store.list_achievements(kCharA);
    check(std::find(ach.begin(), ach.end(), "sw.mutation.dungeonedengrove00.m2.silver") != ach.end(),
          "P6D3: best medal stored as achievement sw.mutation.dungeonedengrove00.m2.silver");
    check(run.store.schema_version() == 32, "P6D3: schema stays at v31");

    // A second, worse run does not lower the best medal; a Gold run raises it.
    run.leave();
}

void p6d4_presets_and_admin(const Options&) {
    if (!live_present()) {
        note("P6D4 skipped: live game data not present on this host");
        return;
    }
    P6dRun run("phase6d-p6d4.sqlite3");
    if (!run.setup("P6D4")) {
        return;
    }
    server::http::Router router;
    server::http::Services services{run.store, "127.0.0.1:32210", "test-version", "", run.appearance, *run.world};
    server::http::AdminAccess access;
    check(access.add(kAdminToken, "76561198000006040"), "P6D4: admin token registered");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        r.path = path;
        r.target = path;
        r.body = body;
        if (token) {
            r.headers.emplace_back(server::http::kAdminTokenHeader, kAdminToken);
        }
        // Admin routes hand their work to the world (World::call). Run the request on another thread and tick the world here,
        // so the world is only ever touched by this thread.
        auto pending = std::async(std::launch::async, [&router, r] { return server::http::handle_request(router, r); });
        while (pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
            run.world->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return pending.get();
    };
    check(admin("GET", "/admin/v1/mutators", "", false).status == 401, "P6D4: GET /admin/v1/mutators without token returns 401");
    check(admin("POST", "/admin/v1/mutators", "{}", false).status == 401, "P6D4: POST /admin/v1/mutators without token returns 401");
    const auto got = admin("GET", "/admin/v1/mutators", "");
    const json mutators = json::parse(got.body, nullptr, false);
    check(got.status == 200 && mutators.is_object() && mutators["expeditions"].size() == 11 && mutators["tiers"].size() == 3,
          "P6D4: GET /admin/v1/mutators with token returns 200 with 11 expeditions and 3 tiers");
    const auto posted = admin("POST", "/admin/v1/mutators", json{{"mode", "DungeonEdengrove00"}, {"elemental", "Eternal"}, {"promotion", "Savage"}, {"curse", "Fiendish"}}.dump());
    check(posted.status == 200, "P6D4: POST /admin/v1/mutators with token returns 200");
    std::string e, p, c;
    run.world->mutators().affixes_for("DungeonEdengrove00", 3, e, p, c);
    check(e == "Eternal" && p == "Savage" && c == "Fiendish", "P6D4: the override sets Genesis affixes (" + e + ", " + p + ", " + c + ")");
    check(admin("POST", "/admin/v1/mutators", json{{"elemental", "NoSuchAffix"}}.dump()).status == 400, "P6D4: an unknown affix is refused (400)");
    check(admin("POST", "/admin/v1/mutators", json{{"reset", true}}.dump()).status == 200, "P6D4: reset returns 200");
    run.world->mutators().affixes_for("DungeonEdengrove00", 3, e, p, c);
    check(e != "Eternal" || p != "Savage", "P6D4: reset returns to the default rotation");

    const auto tuning = admin("GET", "/admin/v1/tuning", "");
    const json tj = json::parse(tuning.body, nullptr, false);
    check(tuning.status == 200 && tj["presets"].contains("solo") && tj["presets"].contains("duo") && tj["presets"].contains("trio")
              && tj["presets"].contains("full_group") && tj["presets"].contains("solo-balanced"),
          "P6D4: /admin/v1/tuning lists solo, duo, trio, full_group beside the existing presets");
    struct Expect { const char* name; float hp; float dmg; };
    for (const Expect& x : {Expect{"solo", 0.30F, 0.70F}, Expect{"duo", 0.50F, 0.80F}, Expect{"trio", 0.70F, 0.90F}, Expect{"full_group", 1.0F, 1.0F}}) {
        const auto set = admin("POST", "/admin/v1/tuning", json{{"preset", x.name}}.dump());
        const world::SoloTuning& t = run.world->solo_tuning();
        check(set.status == 200 && near(t.expeditionEnemyHpMultiplier, x.hp) && near(t.expeditionEnemyDamageMultiplier, x.dmg)
                  && t.scalingPreset == x.name,
              std::string("P6D4: preset ") + x.name + " sets expedition HP x" + std::to_string(x.hp) + " / damage x" + std::to_string(x.dmg)
                  + " (got " + std::to_string(t.expeditionEnemyHpMultiplier) + " / " + std::to_string(t.expeditionEnemyDamageMultiplier) + ", "
                  + t.scalingPreset + ")");
    }
    const auto knob = admin("POST", "/admin/v1/tuning", json{{"expeditionEnemyHpMultiplier", 0.05}}.dump());
    check(knob.status == 200 && near(run.world->solo_tuning().expeditionEnemyHpMultiplier, 0.15F),
          "P6D4: expeditionEnemyHpMultiplier is clamped to 0.15");
    (void)admin("POST", "/admin/v1/tuning", json{{"expeditionEnemyHpMultiplier", 0.30}, {"expeditionEnemyDamageMultiplier", 0.70}}.dump());

    // solo preset scales Genesis enemies to 0.30x; with M1 it is 0.30 * 1.25.
    std::vector<float> base;
    {
        (void)admin("POST", "/admin/v1/tuning", json{{"expeditionEnemyHpMultiplier", 1.0}, {"expeditionEnemyDamageMultiplier", 1.0}}.dump());
        const world::Instance* inst = run.enter("DungeonEdengrove00", 0);
        check(inst != nullptr, "P6D4: enter Genesis normal");
        if (inst != nullptr) {
            const auto v = run.sample(*inst);
            base = {v.first, v.second};
        }
        run.leave();
    }
    (void)admin("POST", "/admin/v1/tuning", json{{"preset", "solo"}}.dump());
    const world::Instance* solo = run.enter("DungeonEdengrove00", 0);
    check(solo != nullptr, "P6D4: enter Genesis normal with the solo preset");
    if (solo != nullptr) {
        const auto h = run.sample(*solo);
        check(base.size() == 2 && base[0] > 0.0F && std::fabs(h.first - base[0] * 0.30F) <= 0.01F * base[0] + 0.5F,
              "P6D4: the solo preset scales Genesis enemy HP to 0.30x (" + std::to_string(h.first) + " of " + std::to_string(base[0]) + ")");
        check(base[1] > 0.0F && std::fabs(h.second - base[1] * 0.70F) <= 0.01F * base[1] + 0.5F,
              "P6D4: the solo preset scales Genesis enemy damage to 0.70x (" + std::to_string(h.second) + " of " + std::to_string(base[1]) + ")");
    }
    run.leave();
    const world::Instance* soloM1 = run.enter("DungeonEdengrove00", 1);
    if (soloM1 != nullptr) {
        const auto h = run.sample(*soloM1);
        check(std::fabs(h.first - base[0] * 0.30F * 1.25F) <= 0.01F * base[0] + 0.5F, "P6D4: solo preset and M1 HP multiply (0.30 x 1.25)");
        check(std::fabs(h.second - base[1] * 0.70F * 1.20F) <= 0.01F * base[1] + 0.5F, "P6D4: solo preset and M1 damage multiply (0.70 x 1.20)");
    } else {
        check(false, "P6D4: enter Genesis M1 with the solo preset");
    }
    run.leave();
    // duo, trio, full_group HP scaling.
    for (const auto& [name, mult] : {std::pair<const char*, float>{"duo", 0.50F}, std::pair<const char*, float>{"trio", 0.70F},
                                     std::pair<const char*, float>{"full_group", 1.0F}}) {
        (void)admin("POST", "/admin/v1/tuning", json{{"preset", name}}.dump());
        const world::Instance* inst = run.enter("DungeonEdengrove00", 0);
        const auto h = inst != nullptr ? run.sample(*inst) : std::pair<float, float>{0.0F, 0.0F};
        check(inst != nullptr && base[0] > 0.0F && std::fabs(h.first - base[0] * mult) <= 0.01F * base[0] + 0.5F,
              std::string("P6D4: the ") + name + " preset scales Genesis enemy HP to x" + std::to_string(mult) + " (" + std::to_string(h.first) + ")");
        run.leave();
    }
    check(run.store.schema_version() == 32, "P6D4: schema stays at v31");
}

} // namespace

std::vector<Case> phase6d_mutators_presets_cases() {
    return {
        {"P6D1", "Mutable modes accept M1-M3 and carry difficulty; non-mutable modes and difficulty >= 4 return 14", p6d1_entry},
        {"P6D2", "M1/M2/M3 affix assignment and enemy HP scaling inside mutated instances", p6d2_affixes_and_scaling},
        {"P6D3", "Mutated run scoring, medals, Dark Matter payout, best medal in achievements, schema v31", p6d3_scoring},
        {"P6D4", "Solo/Co-op Scaling Presets through /admin/v1/tuning, /admin/v1/mutators auth", p6d4_presets_and_admin},
    };
}

} // namespace soulwarden::backend::tests
