// Phase 5C (Real Gear Salvage, Repair & Death Durability) tests:
// - P5C1: gear salvage (Inventory::salvage and the 1733 dispatch) removes gear and gives coin + RepairParts; refuses locked,
//   Nonremovable/NotDroppable, and non-gear items; loot containers still open on 1733.
// - P5C2: repair_item / repair_all with RepairKitT1..T5 (1 kit, 0 coin) and with coin + RepairParts (cost, refusals).
// - P5C3: a PvE death lowers durable gear by deathDurabilityLossPercent (default 10%, not below 0, no item drop); 0 disables it.
// - P5C4: /admin/v1/tuning round-trips deathDurabilityLossPercent; /admin/v1/salvage-repair 401 unauthed / 200 authed.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/item_catalog.h"
#include "gamedata/loot_tables.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/health.h"
#include "world/inventory.h"
#include "world/item_containers.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr const char* kP5cAdminToken = "phase5c-salvage-repair-admin-token-0123456789";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

struct P5cSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct P5cHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::LootTables loot;
    std::unique_ptr<world::World> world;
    P5cSink sink;
    world::SessionId nextSession{700};
    bool dataLoaded{false};

    P5cHost() {
        (void)store.open(":memory:");
        const std::filesystem::path dir = game_data_dir();
        const bool catalogOk = catalog.load((dir / "item-catalog.json").string());
        const bool lootOk = loot.load((dir / "loot-tables.json").string());
        dataLoaded = catalogOk && lootOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.lootTables = &loot;
        world = std::make_unique<world::World>(clock, store, tables, options);
        world->start_thread(std::chrono::milliseconds(1));
    }

    template <class Fn>
    void run(Fn&& fn) {
        std::promise<void> done;
        world->post([&](world::World& w) {
            fn(w);
            done.set_value();
        });
        done.get_future().get();
    }

    world::SessionId enter(const std::string& characterId, const std::string& personaId) {
        const world::SessionId session = nextSession++;
        run([&](world::World& w) { (void)w.enter(session, sink, characterId, personaId); });
        return session;
    }
};

state::WorldPosition p5c_pos() {
    state::WorldPosition pos;
    pos.x = 8950.0F;
    pos.y = 5228.0F;
    pos.z = 151.0F;
    return pos;
}

/** The first bag slot with the item, or -1. */
int bag_slot_of(world::World& w, const std::string& id, const std::string& itemId) {
    const world::Entity* e = w.find_character(id);
    if (e == nullptr) {
        return -1;
    }
    for (std::uint32_t slot = 0; slot < e->bag.slots.size(); ++slot) {
        if (e->bag.slots[slot].item && e->bag.slots[slot].item->itemId == itemId) {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::uint64_t bag_quantity(world::World& w, const std::string& id, const std::string& itemId) {
    const world::Entity* e = w.find_character(id);
    return e != nullptr ? world::Inventory::bag_count(*e, itemId) : 0;
}

std::uint64_t coin_of(world::World& w, const std::string& id) {
    const world::Entity* e = w.find_character(id);
    return e != nullptr ? e->wallet.coin : 0;
}

// ---- P5C1 ---------------------------------------------------------------------------------------------------------------

void p5c1_gear_salvage(const Options&) {
    P5cHost host;
    check(host.dataLoaded, "P5C1: gamedata loads");
    const Player p = add_player(host.store, "76561198000007601", "Salvager", "p5c-salvage-1", "Salvager", p5c_pos());
    const std::string id = "p5c-salvage-1";
    (void)host.enter(id, p.account.personaId);

    host.run([&](world::World& w) {
        world::Inventory& inv = w.inventory();
        check(inv.loot_container_item("QuestReward_MB_Meat_Pouch"), "P5C1: the Meat Pouch is a loot container");
        check(inv.salvageable_gear("1hSwordT2") && !inv.salvageable_gear("PotionHealthT1"),
              "P5C1: a sword is salvageable gear, a potion is not");

        // A tier 2 sword with no perks: 200 coin units (2.00 coin) and 16 repair parts.
        check(inv.give(id, "1hSwordT2", 1).ok(), "P5C1: give 1hSwordT2");
        const int slot = bag_slot_of(w, id, "1hSwordT2");
        check(slot >= 0, "P5C1: the sword is in the bag");
        const std::uint64_t coinBefore = coin_of(w, id);
        const std::uint64_t partsBefore = inv.repair_parts(id);
        const world::SalvageResult r = inv.salvage(id, static_cast<std::uint32_t>(slot), 1);
        check(r.ok() && r.salvaged == 1 && r.coin == 200 && r.repairParts == 16,
              "P5C1: salvaging a tier 2 sword gives 2.00 coin and 16 repair parts");
        check(bag_quantity(w, id, "1hSwordT2") == 0, "P5C1: the salvaged sword left the bag");
        check(coin_of(w, id) == coinBefore + 200 && inv.repair_parts(id) == partsBefore + 16,
              "P5C1: the coin and the repair parts are credited");
        check(w.find_character(id)->bag.slots[static_cast<std::size_t>(slot)].action == world::sync::kSalvageReward,
              "P5C1: the salvaged slot has the cause SalvageReward (33)");
        check(host.store.currency(id, "RepairParts") == partsBefore + 16, "P5C1: the repair parts are stored in currencies");

        // Locked.
        check(inv.give(id, "1hSwordT2", 1).ok(), "P5C1: give a second sword");
        const int locked = bag_slot_of(w, id, "1hSwordT2");
        check(inv.set_locked(id, static_cast<std::uint32_t>(locked), nullptr, true).ok(), "P5C1: lock the sword");
        const world::SalvageResult lockedResult = inv.salvage(id, static_cast<std::uint32_t>(locked), 1);
        check(!lockedResult.ok() && lockedResult.error == world::ItemError::itemLocked && bag_quantity(w, id, "1hSwordT2") == 1,
              "P5C1: a locked item is refused and stays");
        check(inv.set_locked(id, static_cast<std::uint32_t>(locked), nullptr, false).ok(), "P5C1: unlock the sword");

        // Equipped: the sword moves to the paperdoll, so its bag slot no longer holds it.
        check(inv.equip(id, static_cast<std::uint32_t>(locked), std::nullopt, nullptr, std::nullopt).ok(), "P5C1: equip the sword");
        check(bag_quantity(w, id, "1hSwordT2") == 0, "P5C1: the equipped sword is not in the bag");
        const world::SalvageResult equippedResult = inv.salvage(id, static_cast<std::uint32_t>(locked), 1);
        check(!equippedResult.ok(), "P5C1: salvaging the bag slot of an equipped item is refused");
        bool swordEquipped = false;
        for (const auto& [paperSlot, entry] : w.find_character(id)->equipment.slots) {
            if (entry.item && entry.item->itemId == "1hSwordT2") {
                swordEquipped = true;
            }
        }
        check(swordEquipped, "P5C1: the equipped sword stays on the paperdoll");

        // NotDroppable artifact.
        check(inv.give(id, "Artifact_Set1_HeavyHead", 1).ok(), "P5C1: give a NotDroppable artifact");
        const int artifact = bag_slot_of(w, id, "Artifact_Set1_HeavyHead");
        const world::SalvageResult protectedResult = inv.salvage(id, static_cast<std::uint32_t>(artifact), 1);
        check(!protectedResult.ok() && protectedResult.error == world::ItemError::itemProtected
                  && bag_quantity(w, id, "Artifact_Set1_HeavyHead") == 1,
              "P5C1: a NotDroppable item is refused and stays");

        // Not gear.
        check(inv.give(id, "PotionHealthT1", 2).ok(), "P5C1: give potions");
        const int potion = bag_slot_of(w, id, "PotionHealthT1");
        const world::SalvageResult potionResult = inv.salvage(id, static_cast<std::uint32_t>(potion), 1);
        check(!potionResult.ok() && !potionResult.detail.empty() && bag_quantity(w, id, "PotionHealthT1") == 2,
              "P5C1: a non-gear item is refused and stays");

        // A loot container is not salvaged as gear.
        check(inv.give(id, "QuestReward_MB_Meat_Pouch", 1).ok(), "P5C1: give a Meat Pouch");
        const int pouch = bag_slot_of(w, id, "QuestReward_MB_Meat_Pouch");
        const world::SalvageResult pouchSalvage = inv.salvage(id, static_cast<std::uint32_t>(pouch), 1);
        check(!pouchSalvage.ok() && bag_quantity(w, id, "QuestReward_MB_Meat_Pouch") == 1,
              "P5C1: Inventory::salvage refuses a loot container");
        world::Entity* e = w.find_character(id);
        const world::InstanceId pouchInstance = e->bag.slots[static_cast<std::size_t>(pouch)].item->instance;
        const world::OpenResult opened = w.item_containers().open(*e, static_cast<std::uint32_t>(pouch), pouchInstance, 1);
        check(opened.ok() && bag_quantity(w, id, "QuestReward_MB_Meat_Pouch") == 0,
              "P5C1: the loot container still opens normally");
    });
}

// ---- P5C2 ---------------------------------------------------------------------------------------------------------------

void p5c2_repair(const Options&) {
    P5cHost host;
    check(host.dataLoaded, "P5C2: gamedata loads");
    const Player p = add_player(host.store, "76561198000007602", "Repairer", "p5c-repair-2", "Repairer", p5c_pos());
    const std::string id = "p5c-repair-2";
    (void)host.enter(id, p.account.personaId);

    host.run([&](world::World& w) {
        world::Inventory& inv = w.inventory();
        check(inv.give(id, "1hSwordT2", 1).ok(), "P5C2: give 1hSwordT2");
        int slot = bag_slot_of(w, id, "1hSwordT2");
        const auto durability = [&]() {
            const int s = bag_slot_of(w, id, "1hSwordT2");
            const auto& item = w.find_character(id)->bag.slots[static_cast<std::size_t>(s)].item;
            return std::pair<std::uint32_t, std::uint32_t>{item->durability, item->maxDurability};
        };
        // Full durability is refused.
        const world::RepairResult full = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), false);
        check(!full.ok() && full.detail == "the item is at full durability", "P5C2: an item at full durability is refused");

        // Damage: one death at 10% of 1500 = 150.
        check(inv.apply_death_durability_loss(id, 10.0) >= 1, "P5C2: damage the sword");
        auto d = durability();
        check(d.second == 1500 && d.first == 1350, "P5C2: the sword is at 1350 / 1500");

        // Kit of a lower tier is not enough: tier 2 item, RepairKitT1 only.
        check(inv.give(id, "RepairKitT1", 1).ok(), "P5C2: give RepairKitT1");
        slot = bag_slot_of(w, id, "1hSwordT2");
        const world::RepairResult lowKit = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), true);
        check(!lowKit.ok() && bag_quantity(w, id, "RepairKitT1") == 1 && durability().first == 1350,
              "P5C2: a kit below the tier of the item is refused");

        // Matching or higher kit: RepairKitT3.
        check(inv.give(id, "RepairKitT3", 1).ok(), "P5C2: give RepairKitT3");
        slot = bag_slot_of(w, id, "1hSwordT2");
        const std::uint64_t coinBeforeKit = coin_of(w, id);
        const world::RepairResult kit = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), true);
        check(kit.ok() && kit.kitsUsed == 1 && kit.coinCost == 0 && kit.repairPartsCost == 0 && durability().first == 1500,
              "P5C2: RepairKitT3 repairs the tier 2 sword to full at no cost");
        check(bag_quantity(w, id, "RepairKitT3") == 0 && coin_of(w, id) == coinBeforeKit, "P5C2: one kit is consumed, no coin");

        // Coin + repair parts: missing 150 / 1500 = 10%, tier 2: coin ceil(0.1 * 2 * 200) = 40, parts ceil(0.1 * 2 * 8) = 2.
        check(inv.apply_death_durability_loss(id, 10.0) >= 1 && durability().first == 1350, "P5C2: damage the sword again");
        check(inv.set_coin(id, 1000).ok() && inv.set_repair_parts(id, 10), "P5C2: set coin and repair parts");
        slot = bag_slot_of(w, id, "1hSwordT2");
        const world::RepairResult paid = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), false);
        check(paid.ok() && paid.coinCost == 40 && paid.repairPartsCost == 2 && durability().first == 1500,
              "P5C2: the paid repair costs 0.40 coin and 2 repair parts and restores full durability");
        check(coin_of(w, id) == 960 && inv.repair_parts(id) == 8, "P5C2: the coin and the repair parts are deducted");

        // Broke.
        check(inv.apply_death_durability_loss(id, 10.0) >= 1, "P5C2: damage the sword a third time");
        check(inv.set_coin(id, 0).ok(), "P5C2: take the coin away");
        slot = bag_slot_of(w, id, "1hSwordT2");
        const world::RepairResult broke = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), false);
        check(!broke.ok() && broke.error == world::ItemError::notEnoughCoin && durability().first == 1350,
              "P5C2: a paid repair without coin is refused and changes nothing");

        // Not enough repair parts.
        check(inv.set_coin(id, 1000).ok() && inv.set_repair_parts(id, 0), "P5C2: coin but no repair parts");
        const world::RepairResult noParts = inv.repair_item(id, 1, static_cast<std::uint32_t>(slot), false);
        check(!noParts.ok() && coin_of(w, id) == 1000 && durability().first == 1350,
              "P5C2: a paid repair without repair parts is refused and changes nothing");

        // repair_all on the equipped sword and the bag sword.
        check(inv.equip(id, static_cast<std::uint32_t>(slot), std::nullopt, nullptr, std::nullopt).ok(), "P5C2: equip the sword");
        check(inv.give(id, "2hGreatAxeT5", 1).ok(), "P5C2: give 2hGreatAxeT5");
        check(inv.apply_death_durability_loss(id, 20.0) >= 2, "P5C2: damage equipped and bag gear");
        check(inv.set_repair_parts(id, 100) && inv.set_coin(id, 10000).ok(), "P5C2: funds for repair all");
        const world::RepairResult all = inv.repair_all(id, false);
        check(all.ok() && all.repaired >= 2, "P5C2: repair_all repairs each damaged item");
        bool anyDamaged = false;
        const world::Entity* e = w.find_character(id);
        for (const auto& s : e->bag.slots) {
            if (s.item && s.item->maxDurability > 0 && s.item->durability < s.item->maxDurability) anyDamaged = true;
        }
        for (const auto& [ps, entry] : e->equipment.slots) {
            if (entry.item && entry.item->maxDurability > 0 && entry.item->durability < entry.item->maxDurability) anyDamaged = true;
        }
        check(!anyDamaged, "P5C2: after repair_all no durable item is damaged");
        const world::RepairResult none = inv.repair_all(id, false);
        check(!none.ok(), "P5C2: repair_all with nothing damaged is refused");
    });
}

// ---- P5C3 ---------------------------------------------------------------------------------------------------------------

void p5c3_death_durability(const Options&) {
    P5cHost host;
    check(host.dataLoaded, "P5C3: gamedata loads");
    const Player p = add_player(host.store, "76561198000007603", "Dier", "p5c-death-3", "Dier", p5c_pos());
    const std::string id = "p5c-death-3";
    (void)host.enter(id, p.account.personaId);

    host.run([&](world::World& w) {
        world::Inventory& inv = w.inventory();
        check(std::fabs(w.solo_tuning().deathDurabilityLossPercent - 10.0) < 1e-9, "P5C3: default deathDurabilityLossPercent is 10");
        check(inv.give(id, "1hSwordT2", 1).ok() && inv.give(id, "2hGreatAxeT5", 1).ok(), "P5C3: give two weapons");
        const int swordSlot = bag_slot_of(w, id, "1hSwordT2");
        check(inv.equip(id, static_cast<std::uint32_t>(swordSlot), std::nullopt, nullptr, std::nullopt).ok(), "P5C3: equip the sword");
        std::size_t itemsBefore = 0;
        const auto count_items = [&]() {
            std::size_t n = 0;
            const world::Entity* e = w.find_character(id);
            for (const auto& s : e->bag.slots) n += s.item ? 1 : 0;
            for (const auto& [ps, entry] : e->equipment.slots) n += entry.item ? 1 : 0;
            return n;
        };
        const auto durability_of = [&](const std::string& itemId) -> std::pair<std::uint32_t, std::uint32_t> {
            const world::Entity* e = w.find_character(id);
            for (const auto& s : e->bag.slots) {
                if (s.item && s.item->itemId == itemId) return {s.item->durability, s.item->maxDurability};
            }
            for (const auto& [ps, entry] : e->equipment.slots) {
                if (entry.item && entry.item->itemId == itemId) return {entry.item->durability, entry.item->maxDurability};
            }
            return {0, 0};
        };
        itemsBefore = count_items();
        world::Entity* e = w.find_character(id);
        const float maxHealth = e->vitals.healthMax;
        (void)w.health().hurt(id, maxHealth * 0.1F);
        check(!w.find_character(id)->life.dead && durability_of("1hSwordT2").first == 1500,
              "P5C3: damage that does not kill changes no durability");
        (void)w.health().hurt(id, maxHealth * 2.0F);
        check(w.find_character(id)->life.dead, "P5C3: the character is dead");
        check(durability_of("1hSwordT2").first == 1350, "P5C3: the equipped sword lost 10% of 1500 (150)");
        check(durability_of("2hGreatAxeT5").first == 2700, "P5C3: the bag great axe lost 10% of 3000 (300)");
        check(count_items() == itemsBefore, "P5C3: no item was dropped or deleted on death");

        // Respawn, disable loss, die again.
        world::SessionId session = 0;
        (void)session;
        w.find_character(id)->life.dead = false;
        w.find_character(id)->vitals.health = maxHealth;
        world::SoloTuning tuning = w.solo_tuning();
        tuning.deathDurabilityLossPercent = 0.0;
        std::string error;
        check(w.set_solo_tuning(tuning, &error), "P5C3: set deathDurabilityLossPercent to 0");
        (void)w.health().hurt(id, maxHealth * 2.0F);
        check(w.find_character(id)->life.dead && durability_of("1hSwordT2").first == 1350 && durability_of("2hGreatAxeT5").first == 2700,
              "P5C3: deathDurabilityLossPercent 0 disables the durability loss");

        // Clamp at 0: repeated large losses never go below 0.
        for (int i = 0; i < 5; ++i) {
            (void)inv.apply_death_durability_loss(id, 50.0);
        }
        check(durability_of("1hSwordT2").first == 0 && durability_of("2hGreatAxeT5").first == 0,
              "P5C3: durability is clamped at 0");
        check(count_items() == itemsBefore, "P5C3: broken items stay with the character");
    });
}

// ---- P5C4 ---------------------------------------------------------------------------------------------------------------

void p5c4_admin(const Options&) {
    P5cHost host;
    check(host.dataLoaded, "P5C4: gamedata loads");
    const Player p = add_player(host.store, "76561198000007604", "Admin", "p5c-admin-4", "Admin", p5c_pos());
    const std::string id = "p5c-admin-4";
    (void)host.enter(id, p.account.personaId);

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::AdminAccess access;
    check(access.add(kP5cAdminToken, "76561198000007600"), "P5C4: admin token registered");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        const auto q = path.find('?');
        r.path = q == std::string::npos ? path : path.substr(0, q);
        r.query = q == std::string::npos ? "" : path.substr(q + 1);
        r.target = path;
        r.body = body;
        if (token) r.headers.emplace_back(server::http::kAdminTokenHeader, kP5cAdminToken);
        return server::http::handle_request(router, r);
    };

    const auto tuningGet = admin("GET", "/admin/v1/tuning", "");
    check(tuningGet.status == 200 && std::fabs(json::parse(tuningGet.body)["tuning"]["deathDurabilityLossPercent"].get<double>() - 10.0) < 1e-9,
          "P5C4: GET /admin/v1/tuning shows deathDurabilityLossPercent 10.0");
    const auto set25 = admin("POST", "/admin/v1/tuning", json{{"deathDurabilityLossPercent", 25.0}}.dump());
    const auto get25 = admin("GET", "/admin/v1/tuning", "");
    check(set25.status == 200 && std::fabs(json::parse(get25.body)["tuning"]["deathDurabilityLossPercent"].get<double>() - 25.0) < 1e-9,
          "P5C4: deathDurabilityLossPercent 25 round-trips");
    (void)admin("POST", "/admin/v1/tuning", json{{"deathDurabilityLossPercent", 80.0}}.dump());
    const auto getClamped = admin("GET", "/admin/v1/tuning", "");
    check(std::fabs(json::parse(getClamped.body)["tuning"]["deathDurabilityLossPercent"].get<double>() - 50.0) < 1e-9,
          "P5C4: deathDurabilityLossPercent is clamped to 50");
    (void)admin("POST", "/admin/v1/tuning", json{{"deathDurabilityLossPercent", 10.0}}.dump());

    check(admin("GET", "/admin/v1/salvage-repair?characterId=" + id, "", false).status == 401,
          "P5C4: GET /admin/v1/salvage-repair without token returns 401");
    check(admin("POST", "/admin/v1/salvage-repair", json{{"characterId", id}, {"action", "repairAll"}}.dump(), false).status == 401,
          "P5C4: POST /admin/v1/salvage-repair without token returns 401");

    host.run([&](world::World& w) {
        check(w.inventory().give(id, "1hSwordT2", 2).ok(), "P5C4: give two swords");
    });
    int slot = -1;
    host.run([&](world::World& w) { slot = bag_slot_of(w, id, "1hSwordT2"); });
    const auto salvage = admin("POST", "/admin/v1/salvage-repair", json{{"characterId", id}, {"action", "salvage"}, {"slot", slot}}.dump());
    check(salvage.status == 200 && json::parse(salvage.body)["result"]["ok"].get<bool>()
              && json::parse(salvage.body)["result"]["repairParts"].get<std::uint64_t>() == 16,
          "P5C4: POST salvage returns 200 and gives 16 repair parts");
    host.run([&](world::World& w) {
        slot = bag_slot_of(w, id, "1hSwordT2");
        (void)w.inventory().apply_death_durability_loss(id, 10.0);
        (void)w.inventory().set_coin(id, 5000);
    });
    const auto repair = admin("POST", "/admin/v1/salvage-repair",
                              json{{"characterId", id}, {"action", "repair"}, {"container", 1}, {"slot", slot}, {"useRepairKit", false}}.dump());
    check(repair.status == 200 && json::parse(repair.body)["result"]["ok"].get<bool>(), "P5C4: POST repair returns 200 and repairs");
    host.run([&](world::World& w) { (void)w.inventory().apply_death_durability_loss(id, 10.0); });
    const auto repairAll = admin("POST", "/admin/v1/salvage-repair", json{{"characterId", id}, {"action", "repairAll"}}.dump());
    check(repairAll.status == 200 && json::parse(repairAll.body)["result"]["ok"].get<bool>(), "P5C4: POST repairAll returns 200");
    const auto got = admin("GET", "/admin/v1/salvage-repair?characterId=" + id, "");
    const json g = json::parse(got.body);
    check(got.status == 200 && g.contains("repairParts") && g.contains("coin") && g["damagedGear"].empty(),
          "P5C4: GET /admin/v1/salvage-repair returns repair parts, coin, and the damaged gear list");
}

} // namespace

std::vector<Case> phase5c_salvage_repair_cases() {
    return {
        {"P5C1", "Gear salvage gives coin + RepairParts, refuses locked/protected/non-gear/containers; loot containers still open", p5c1_gear_salvage},
        {"P5C2", "Repair with RepairKitT1-T5 or coin + RepairParts; refusals for full durability, low kit, broke", p5c2_repair},
        {"P5C3", "PvE death durability loss (default 10%, clamped at 0, no item drop); 0 disables it", p5c3_death_durability},
        {"P5C4", "/admin/v1/tuning deathDurabilityLossPercent round-trip + /admin/v1/salvage-repair auth and actions", p5c4_admin},
    };
}

} // namespace soulwarden::backend::tests
