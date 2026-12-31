#include <cstdlib>
// Phase 9A: Endgame Gear & Build Loop
// - P9A1: 73 Artifact Kiln recipes unblocked (GS 725 output, ingredients consumed; non-Artifact achievement recipes still refused; Phase 20R: unlocked NamedCrafting recipes known).
// - P9A2: Umbral Upgrades 700 -> 800 (cost curve, atomic UmbralShardT1 deduction, bag & equipped Gear refresh, SQLite persistence, refusals).
// - P9A3: Gem & Runeglass Socketing (cut gems + Runeglass class-aware perk resolution, replacement, NoGem refusal, full-slot refusal, Runeglass recipes unblocked).
// - P9A4: Azoth-paid Weapon Mastery Respec (free ranks 0-9, authentic Azoth cost ranks 10-19, insufficient Azoth refusal, freeFastTravelAndRespec override, SQLite persistence).
// - P9A5: /admin/v1/endgame GET & POST routes (auth check, upgradeUmbral, socketGem, respecMastery).

#include <algorithm>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/crafting_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/perk_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/world.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/crafting_fixture.h"
#include "support/server_host.h"
#include "world/crafting.h"
#include "world/inventory.h"
#include "world/skills.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

std::string sw_game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::string(home != nullptr ? home : ".") + "/.local/share/soulwarden/gamedata/";
}
constexpr const char* kSteamIdA = "76561198000009001";
constexpr const char* kCharacterA = "9a000000-0000-4000-8000-0000000000a1";
constexpr float kHeight = 100.0F;

int find_bag_slot(const world::Holdings& h, std::string_view itemId) {
    for (std::uint32_t i = 0; i < h.bag.slots.size(); ++i) {
        if (h.bag.slots[i].item && h.bag.slots[i].item->itemId == itemId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void artifact_kiln_recipes(const Options&) {
    using crafting::Crafter;
    Crafter shop(false, false);
    check(shop.host.progression.load(sw_game_data_dir() + "progression-tables.json"), "P9A1: load progression-tables.json");
    check(shop.host.catalog.load(sw_game_data_dir() + "item-catalog.json"), "P9A1: load item-catalog.json");
    check(shop.host.perks.load(sw_game_data_dir() + "perk-data.json"), "P9A1: load perk-data.json");
    check(shop.host.crafting.load(sw_game_data_dir()), "P9A1: load crafting-data.json");

    stations::StationParts parts = stations::station_parts();
    parts.templates[0].assembly = gamedata::InteractionAssembly{"GypsumStation1", true, stations::kFunctional, stations::kAssemblyComponent, true};
    check(stations::set_stations(shop.host.interactions, std::move(parts)), "P9A1: setup GypsumStation1");
    shop.enter(false);

    const gamedata::CraftingData& data = shop.host.crafting;
    std::size_t artifactKilnTotal = 0;
    std::size_t artifactKilnUnblocked = 0;
    std::size_t namedCraftingTotal = 0;
    std::size_t namedCraftingKnown = 0;
    std::size_t gatedKilnTotal = 0;
    std::size_t gatedKilnUnsupported = 0;
    for (const gamedata::Recipe& recipe : data.recipes()) {
        if (recipe.stations.size() == 1 && recipe.stations.front() == "gypsumstation1") {
            if (recipe.category == "ArtifactCrafting" && !recipe.unsupported.empty()) {
                ++artifactKilnTotal;
                const world::CraftPreview preview = shop.crafting().preview(crafting::kCharacterA, recipe.id, 1);
                if (preview.verdict != world::CraftVerdict::unsupported) {
                    ++artifactKilnUnblocked;
                }
            } else if (recipe.category == "NamedCrafting" && !recipe.unsupported.empty()) {
                // Phase 20R: NamedCrafting kiln recipes with no learning item and no achievement rule are known.
                ++namedCraftingTotal;
                const world::CraftPreview preview = shop.crafting().preview(crafting::kCharacterA, recipe.id, 1);
                if (preview.verdict != world::CraftVerdict::unsupported && world::unteachable_recipe_known(recipe)) {
                    ++namedCraftingKnown;
                }
            } else if (recipe.category != "ArtifactCrafting" &&
                       (!recipe.requiredAchievement.empty() || !recipe.hiddenByAchievement.empty() || !recipe.unlockedAchievement.empty())) {
                ++gatedKilnTotal;
                const world::CraftPreview preview = shop.crafting().preview(crafting::kCharacterA, recipe.id, 1);
                if (preview.verdict == world::CraftVerdict::unsupported) {
                    ++gatedKilnUnsupported;
                }
            }
        }
    }
    note("ArtifactCrafting kiln recipes unblocked: " + std::to_string(artifactKilnUnblocked) + "/" + std::to_string(artifactKilnTotal));
    check(artifactKilnTotal == 73 && artifactKilnUnblocked == 73,
          "P9A1: all 73 ArtifactCrafting Gypsum Kiln recipes are unblocked");
    check(namedCraftingTotal == 1004 && namedCraftingKnown == namedCraftingTotal,
          "P9A1: NamedCrafting kiln recipes with no learning item and no achievement rule are known: "
              + std::to_string(namedCraftingKnown) + "/" + std::to_string(namedCraftingTotal));
    check(gatedKilnTotal > 0 && gatedKilnUnsupported == gatedKilnTotal,
          "P9A1: non-Artifact achievement-gated kiln recipes remain unsupported: "
              + std::to_string(gatedKilnUnsupported) + "/" + std::to_string(gatedKilnTotal));

    // End-to-end craft of Artifact_Set1_1hFlail at GypsumStation1 -> GS 725 output.
    shop.host.world.inventory().set_coin(crafting::kCharacterA, 1000000);
    shop.give(crafting::kCharacterA, "Artifact_Set1_1hFlail", 1);
    shop.give(crafting::kCharacterA, "Matrix_Weapon", 1);
    shop.give(crafting::kCharacterA, "DarkMatter", 500);
    shop.give(crafting::kCharacterA, "GypsumOrb", 5);
    shop.give(crafting::kCharacterA, "ChromaticSeal", 1);

    shop.use_station(shop.clientA);
    const world::CraftPreview flailPreview = shop.crafting().preview(crafting::kCharacterA, "Artifact_Set1_1hFlail", 1);
    check(flailPreview.verdict == world::CraftVerdict::accepted && flailPreview.gearScore == 725,
          "P9A1: preview of Artifact_Set1_1hFlail at Gypsum Kiln is accepted with GS 725");

    shop.craft(shop.clientA, crafting::kCharacterA, "Artifact_Set1_1hFlail", 1,
               {crafting::entry("Matrix_Weapon", 1), crafting::entry("Artifact_Set1_1hFlail", 1),
                crafting::entry("DarkMatter", 500), crafting::entry("GypsumOrb", 5), crafting::entry("ChromaticSeal", 1)},
               100000, 725);
    for (int i = 0; i < 4; ++i) {
        shop.finish();
    }

    const auto holdings = shop.host.world.inventory().holdings(crafting::kCharacterA);
    check(holdings.has_value(), "P9A1: holdings available after Artifact Kiln craft");
    const int flailSlot = find_bag_slot(*holdings, "Artifact_Set1_1hFlail");
    check(flailSlot >= 0 && holdings->bag.slots[static_cast<std::size_t>(flailSlot)].item->gearScore == 725,
          "P9A1: crafted Artifact_Set1_1hFlail has upgraded gearScore 725");
    check(shop.count(crafting::kCharacterA, "Matrix_Weapon") == 0
              && shop.count(crafting::kCharacterA, "DarkMatter") == 0
              && shop.count(crafting::kCharacterA, "GypsumOrb") == 0
              && shop.count(crafting::kCharacterA, "ChromaticSeal") == 0,
          "P9A1: Artifact Kiln craft consumed Matrix_Weapon, DarkMatter, GypsumOrb, and ChromaticSeal");
}

void umbral_upgrades_700_to_800(const Options&) {
    // Cost curve checks.
    check(world::Inventory::umbral_upgrade_cost(699, 700) == 0, "P9A2: GS < 700 has 0 cost (invalid)");
    check(world::Inventory::umbral_upgrade_cost(700, 700) == 0, "P9A2: same GS has 0 cost (invalid)");
    check(world::Inventory::umbral_upgrade_cost(700, 801) == 0, "P9A2: GS > 800 has 0 cost (invalid)");
    const std::uint64_t step700 = world::Inventory::umbral_upgrade_cost(700, 701);
    const std::uint64_t band1 = world::Inventory::umbral_upgrade_cost(700, 725);
    const std::uint64_t band2 = world::Inventory::umbral_upgrade_cost(725, 750);
    const std::uint64_t band3 = world::Inventory::umbral_upgrade_cost(750, 775);
    const std::uint64_t band4 = world::Inventory::umbral_upgrade_cost(775, 800);
    check(step700 == 10 && band1 < band2 && band2 < band3 && band3 < band4,
          "P9A2: Umbral cost curve increases monotonically from 700 to 800");
    check(world::Inventory::umbral_upgrade_cost(700, 800) == band1 + band2 + band3 + band4,
          "P9A2: Umbral cost curve is additive across multi-step upgrades");

    ServerHost host;
    check(host.progression.load(sw_game_data_dir() + "progression-tables.json"), "P9A2: load progression tables");
    check(host.catalog.load(sw_game_data_dir() + "item-catalog.json"), "P9A2: load item catalog");
    check(host.perks.load(sw_game_data_dir() + "perk-data.json"), "P9A2: load perk data");
    add_player(host.store, kSteamIdA, "Tester A", kCharacterA, "Alpha", state::WorldPosition{100.0F, 200.0F, kHeight});
    world::Inventory& inv = host.world.inventory();

    // Give GS 700 artifact, GS 600 sword (ineligible), and UmbralShardT1.
    world::GiveOptions gs700;
    gs700.gearScore = 700;
    check(inv.give(kCharacterA, "Artifact_Set1_1hFlail", 1, gs700).ok(), "P9A2: give GS 700 Artifact_Set1_1hFlail");
    world::GiveOptions gs600;
    gs600.gearScore = 600;
    check(inv.give(kCharacterA, "1hSwordT5", 1, gs600).ok(), "P9A2: give GS 600 1hSwordT5");
    const std::uint64_t totalCost = world::Inventory::umbral_upgrade_cost(700, 800);
    check(inv.give(kCharacterA, "UmbralShardT1", 10000).ok(), "P9A2: give first stack of 10000 UmbralShardT1");
    check(inv.give(kCharacterA, "UmbralShardT1", 10000).ok(), "P9A2: give second stack of 10000 UmbralShardT1");
    check(inv.give(kCharacterA, "UmbralShardT1", 5000).ok(), "P9A2: give third stack of 5000 UmbralShardT1");

    auto h = inv.holdings(kCharacterA);
    const int flailSlot = find_bag_slot(*h, "Artifact_Set1_1hFlail");
    const int swordSlot = find_bag_slot(*h, "1hSwordT5");
    const int shardSlot = find_bag_slot(*h, "UmbralShardT1");
    check(flailSlot >= 0 && swordSlot >= 0 && shardSlot >= 0, "P9A2: all items in bag");

    // Refusal: GS < 700 item.
    const auto below700 = inv.upgrade_gear_umbral(kCharacterA, state::kContainerBag, static_cast<std::uint32_t>(swordSlot), 710);
    check(!below700.ok(), "P9A2: refuses upgrading item below GS 700");

    // Refusal: non-gear item.
    const auto nonGear = inv.upgrade_gear_umbral(kCharacterA, state::kContainerBag, static_cast<std::uint32_t>(shardSlot), 710);
    check(!nonGear.ok(), "P9A2: refuses upgrading non-gear resource item");

    // Refusal: target > 800.
    const auto over800 = inv.upgrade_gear_umbral(kCharacterA, state::kContainerBag, static_cast<std::uint32_t>(flailSlot), 801);
    check(!over800.ok(), "P9A2: refuses target gear score > 800");

    // Bag upgrade 700 -> 725.
    const auto up725 = inv.upgrade_gear_umbral(kCharacterA, state::kContainerBag, static_cast<std::uint32_t>(flailSlot), 725);
    check(up725.ok() && up725.gearScoreBefore == 700 && up725.gearScoreAfter == 725 && up725.shardsSpent == band1
              && up725.shardsRemaining == 25000 - band1,
          "P9A2: upgrades bag Artifact from GS 700 to 725 and deducts exact UmbralShardT1");

    // Equip the Artifact and upgrade 725 -> 800 on paperdoll.
    const auto eq = inv.equip(kCharacterA, static_cast<std::uint32_t>(flailSlot), world::paperdoll::kMainHand1);
    check(eq.ok(), "P9A2: equip GS 725 Artifact to MainHand1");
    const auto up800 = inv.upgrade_gear_umbral(kCharacterA, state::kContainerPaperdoll, world::paperdoll::kMainHand1, 800);
    check(up800.ok() && up800.gearScoreBefore == 725 && up800.gearScoreAfter == 800
              && up800.shardsSpent == totalCost - band1 && up800.shardsRemaining == 25000 - totalCost,
          "P9A2: upgrades equipped Artifact from GS 725 to 800 across multiple shard stacks");

    // Verify SQLite persistence.
    const auto rows = host.store.list_items(kCharacterA);
    bool foundPersisted800 = false;
    for (const state::ItemRow& row : rows) {
        if (row.itemId == "Artifact_Set1_1hFlail" && row.container == state::kContainerPaperdoll
            && row.slot == world::paperdoll::kMainHand1 && row.gearScore == 800) {
            foundPersisted800 = true;
        }
    }
    check(foundPersisted800, "P9A2: upgraded GS 800 Artifact is persisted in SQLite");

    // Refusal: already at 800 / insufficient shards on a fresh GS 700 item.
    check(inv.give(kCharacterA, "Artifact_Set1_HeavyHead", 1, gs700).ok(), "P9A2: give second GS 700 artifact");
    h = inv.holdings(kCharacterA);
    const int headSlot = find_bag_slot(*h, "Artifact_Set1_HeavyHead");
    const auto noShards = inv.upgrade_gear_umbral(kCharacterA, state::kContainerBag, static_cast<std::uint32_t>(headSlot), 800);
    check(!noShards.ok() && noShards.error == world::ItemError::missingMaterials,
          "P9A2: refuses upgrade when UmbralShardT1 balance is insufficient");
    h = inv.holdings(kCharacterA);
    check(h->bag.slots[static_cast<std::size_t>(headSlot)].item->gearScore == 700,
          "P9A2: refused upgrade leaves target gearScore untouched");
}

void gem_and_runeglass_socketing(const Options&) {
    ServerHost host;
    check(host.progression.load(sw_game_data_dir() + "progression-tables.json"), "P9A3: load progression tables");
    check(host.catalog.load(sw_game_data_dir() + "item-catalog.json"), "P9A3: load item catalog");
    check(host.perks.load(sw_game_data_dir() + "perk-data.json"), "P9A3: load perk data");
    check(host.crafting.load(sw_game_data_dir()), "P9A3: load crafting data");
    add_player(host.store, kSteamIdA, "Tester A", kCharacterA, "Alpha", state::WorldPosition{100.0F, 200.0F, kHeight});
    world::Inventory& inv = host.world.inventory();

    // Confirm all Runeglass crafting recipes are unblocked in crafting-data.json.
    std::size_t runeglassRecipes = 0;
    std::size_t runeglassUnsupported = 0;
    for (const gamedata::Recipe& r : host.crafting.recipes()) {
        if (r.id.find("Runeglass") != std::string::npos || r.item.find("Runeglass") != std::string::npos) {
            ++runeglassRecipes;
            if (!r.unsupported.empty()) {
                ++runeglassUnsupported;
            }
        }
    }
    check(runeglassRecipes >= 150 && runeglassUnsupported == 0,
          "P9A3: all Runeglass crafting recipes in crafting-data.json are unblocked");

    // Give weapon, armor, NoGem artifact (Boltcaster), cut gem, and Runeglass gems.
    check(inv.give(kCharacterA, "1hSwordT5", 1).ok(), "P9A3: give sword");
    check(inv.give(kCharacterA, "Artifact_Set1_HeavyHead", 1).ok(), "P9A3: give heavy head");
    check(inv.give(kCharacterA, "Artifact_Set1_2hBow", 1).ok(), "P9A3: give NoGem bow (Boltcaster)");
    check(inv.give(kCharacterA, "AmberCutT4", 2).ok(), "P9A3: give AmberCutT4 x2");
    check(inv.give(kCharacterA, "Runeglass_Gem_Amber_Arcane", 3).ok(), "P9A3: give Runeglass_Gem_Amber_Arcane x3");

    auto h = inv.holdings(kCharacterA);
    const std::uint32_t flailSlot = static_cast<std::uint32_t>(find_bag_slot(*h, "1hSwordT5"));
    const std::uint32_t headSlot = static_cast<std::uint32_t>(find_bag_slot(*h, "Artifact_Set1_HeavyHead"));
    const std::uint32_t bowSlot = static_cast<std::uint32_t>(find_bag_slot(*h, "Artifact_Set1_2hBow"));
    const std::uint32_t cutGemSlot = static_cast<std::uint32_t>(find_bag_slot(*h, "AmberCutT4"));
    const std::uint32_t rgSlot = static_cast<std::uint32_t>(find_bag_slot(*h, "Runeglass_Gem_Amber_Arcane"));

    // 1. Socket cut gem into weapon.
    const auto r1 = inv.socket_gem(kCharacterA, state::kContainerBag, flailSlot, cutGemSlot);
    check(r1.ok() && !r1.isRuneglass && r1.replacedPerkId.empty() && !r1.gemPerkId.empty(),
          "P9A3: socket AmberCutT4 into weapon succeeds");
    h = inv.holdings(kCharacterA);
    check(h->bag.slots[cutGemSlot].item->quantity == 1 && h->bag.slots[flailSlot].item->perks[r1.perkSlot] == r1.gemPerkId
              && h->bag.slots[flailSlot].item->perkIndex[r1.perkSlot] != 0,
          "P9A3: cut gem consumed and perkIndex resolved on weapon");

    // 2. Replace cut gem on weapon with Runeglass gem.
    const auto r2 = inv.socket_gem(kCharacterA, state::kContainerBag, flailSlot, rgSlot);
    check(r2.ok() && r2.isRuneglass && r2.replacedPerkId == r1.gemPerkId && r2.perkSlot == r1.perkSlot
              && r2.gemPerkId == "PerkID_RuneglassGem_NatureAdd_Arcane",
          "P9A3: Runeglass_Gem_Amber_Arcane replaces existing gem on weapon with weapon Runeglass perk");

    // 3. Equip armor and socket same Runeglass gem -> selects armor-compatible Runeglass perk from bucket.
    check(inv.equip(kCharacterA, headSlot, world::paperdoll::kHead).ok(), "P9A3: equip heavy head");
    const auto r3 = inv.socket_gem(kCharacterA, state::kContainerPaperdoll, world::paperdoll::kHead, rgSlot);
    check(r3.ok() && r3.isRuneglass && r3.gemPerkId == "PerkID_RuneglassGem_NatureSub_Arcane",
          "P9A3: Runeglass_Gem_Amber_Arcane on equipped armor selects armor Runeglass perk");

    // 4. Reject NoGem artifact (Boltcaster).
    const auto noGem = inv.socket_gem(kCharacterA, state::kContainerBag, bowSlot, rgSlot);
    check(!noGem.ok() && noGem.error == world::ItemError::badPerk,
          "P9A3: refuses socketing gem into NoGem artifact (Boltcaster)");

    // 5. Reject locked gem.
    check(inv.set_locked(kCharacterA, rgSlot, nullptr, true).ok(), "P9A3: lock remaining Runeglass gem");
    const auto lockedGem = inv.socket_gem(kCharacterA, state::kContainerBag, flailSlot, rgSlot);
    check(!lockedGem.ok() && lockedGem.error == world::ItemError::itemLocked,
          "P9A3: refuses socketing a locked gem");

    // 6. Verify SQLite persistence of Runeglass perk on equipped head.
    const auto rows = host.store.list_items(kCharacterA);
    bool persistedRg = false;
    for (const state::ItemRow& row : rows) {
        if (row.itemId == "Artifact_Set1_HeavyHead" && row.container == state::kContainerPaperdoll
            && row.perks[r3.perkSlot] == "PerkID_RuneglassGem_NatureSub_Arcane") {
            persistedRg = true;
        }
    }
    check(persistedRg, "P9A3: socketed Runeglass gem perk is persisted in SQLite");
}

void azoth_weapon_mastery_respec(const Options&) {
    ServerHost host;
    check(host.progression.load(sw_game_data_dir() + "progression-tables.json"), "P9A4: load progression tables");
    add_player(host.store, kSteamIdA, "Tester A", kCharacterA, "Alpha", state::WorldPosition{100.0F, 200.0F, kHeight});
    world::Skills& skills = host.world.skills();
    const std::uint32_t sword = gamedata::progression_id("SwordAbilityTable");
    const std::uint32_t firstNode = gamedata::progression_id("Ability_Sword_WhirlingBlade");

    // 1. Rank 9 with 0 Azoth: free respec succeeds.
    check(skills.set_rank(kCharacterA, "SwordAbilityTable", gamedata::ProgressionKind::weapon, 9).ok(), "P9A4: set sword rank 9");
    check(skills.assign(kCharacterA, sword, firstNode, 1).ok(), "P9A4: assign node at rank 9");
    const auto freeRank9 = skills.reset_tree(kCharacterA, sword);
    check(freeRank9.ok() && freeRank9.freePoints == 9 && host.store.list_skills(kCharacterA).nodes.empty(),
          "P9A4: rank 9 weapon mastery respec is free with 0 Azoth");

    // 2. Rank 10 (cost 6 Azoth) with 5 Azoth: refused, node stays, Azoth stays 5.
    check(skills.set_rank(kCharacterA, "SwordAbilityTable", gamedata::ProgressionKind::weapon, 10).ok(), "P9A4: set sword rank 10");
    check(skills.assign(kCharacterA, sword, firstNode, 1).ok(), "P9A4: assign node at rank 10");
    check(skills.set_balance(kCharacterA, world::kAzothCurrency, 5, 2500).ok(), "P9A4: set Azoth to 5");
    const auto tooPoor = skills.reset_tree(kCharacterA, sword);
    check(!tooPoor.ok() && tooPoor.error == world::ProgressError::costNotPaid
              && world::Skills::balance(skills.view(kCharacterA)->skills, world::kAzothCurrency) == 5
              && host.store.list_skills(kCharacterA).nodes.size() == 1,
          "P9A4: rank 10 respec with 5 Azoth (< 6) is refused without clearing nodes or spending Azoth");

    // 3. Rank 10 with 10 Azoth: succeeds, spends 6 Azoth (4 left), clears nodes, refunds 10 points.
    check(skills.set_balance(kCharacterA, world::kAzothCurrency, 10, 2500).ok(), "P9A4: set Azoth to 10");
    const auto paid10 = skills.reset_tree(kCharacterA, sword);
    check(paid10.ok() && paid10.freePoints == 10
              && world::Skills::balance(skills.view(kCharacterA)->skills, world::kAzothCurrency) == 4
              && host.store.list_skills(kCharacterA).nodes.empty(),
          "P9A4: rank 10 respec with 10 Azoth deducts 6 Azoth (4 left) and refunds all 10 points");

    // 4. Rank 19 (cost 50 Azoth) with 50 Azoth: succeeds, spends 50 Azoth (0 left).
    check(skills.set_rank(kCharacterA, "SwordAbilityTable", gamedata::ProgressionKind::weapon, 19).ok(), "P9A4: set sword rank 19");
    check(skills.assign(kCharacterA, sword, firstNode, 1).ok(), "P9A4: assign node at rank 19");
    check(skills.set_balance(kCharacterA, world::kAzothCurrency, 50, 2500).ok(), "P9A4: set Azoth to 50");
    const auto paid19 = skills.reset_tree(kCharacterA, sword);
    check(paid19.ok() && paid19.freePoints == 19
              && world::Skills::balance(skills.view(kCharacterA)->skills, world::kAzothCurrency) == 0
              && host.store.list_skills(kCharacterA).nodes.empty(),
          "P9A4: rank 19 respec with 50 Azoth deducts 50 Azoth (0 left) and clears tree");

    // 5. Rank 19 with 0 Azoth and freeFastTravelAndRespec=true: succeeds for 0 Azoth.
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.freeFastTravelAndRespec = true;
    check(host.world.set_solo_tuning(tuning), "P9A4: enable freeFastTravelAndRespec");
    check(skills.assign(kCharacterA, sword, firstNode, 1).ok(), "P9A4: assign node at rank 19 under free tuning");
    const auto freeSolo = skills.reset_tree(kCharacterA, sword);
    check(freeSolo.ok() && freeSolo.freePoints == 19 && host.store.list_skills(kCharacterA).nodes.empty(),
          "P9A4: rank 19 respec with 0 Azoth succeeds when freeFastTravelAndRespec is enabled");
}

void endgame_admin_routes(const Options&) {
    ServerHost host;
    check(host.progression.load(sw_game_data_dir() + "progression-tables.json"), "P9A5: load progression tables");
    check(host.catalog.load(sw_game_data_dir() + "item-catalog.json"), "P9A5: load item catalog");
    check(host.perks.load(sw_game_data_dir() + "perk-data.json"), "P9A5: load perk data");
    check(host.crafting.load(sw_game_data_dir()), "P9A5: load crafting data");
    add_player(host.store, kSteamIdA, "Tester A", kCharacterA, "Alpha", state::WorldPosition{100.0F, 200.0F, kHeight});

    world::GiveOptions gs700;
    gs700.gearScore = 700;
    check(host.world.inventory().give(kCharacterA, "Artifact_Set1_1hFlail", 1, gs700).ok(), "P9A5: give flail");
    check(host.world.inventory().give(kCharacterA, "1hSwordT5", 1, gs700).ok(), "P9A5: give GS 700 sword for Runeglass");
    check(host.world.inventory().give(kCharacterA, "UmbralShardT1", 1000).ok(), "P9A5: give UmbralShardT1");
    check(host.world.inventory().give(kCharacterA, "Runeglass_Gem_Amber_Arcane", 1).ok(), "P9A5: give Runeglass gem");
    const std::uint32_t sword = gamedata::progression_id("SwordAbilityTable");
    const std::uint32_t firstNode = gamedata::progression_id("Ability_Sword_WhirlingBlade");
    check(host.world.skills().set_rank(kCharacterA, "SwordAbilityTable", gamedata::ProgressionKind::weapon, 10).ok(), "P9A5: set sword rank 10");
    check(host.world.skills().assign(kCharacterA, sword, firstNode, 1).ok(), "P9A5: assign sword node");
    check(host.world.skills().set_balance(kCharacterA, world::kAzothCurrency, 20, 2500).ok(), "P9A5: give 20 Azoth");

    gamedata::AppearanceTables tables{};
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", tables, host.world};
    server::http::AdminAccess access;
    check(access.add("phase9a-endgame-admin-token-0123456789", kSteamIdA), "P9A5: register admin token");
    server::http::register_admin_routes(router, services, access);
    host.world.start_thread(std::chrono::milliseconds(1));

    auto call = [&](const std::string& method, const std::string& path, const std::string& query, const std::string& body, bool authed = true) {
        service::HttpRequest r;
        r.method = method;
        r.path = path;
        r.query = query;
        r.target = query.empty() ? path : path + "?" + query;
        r.body = body;
        if (authed) {
            r.headers.emplace_back(server::http::kAdminTokenHeader, "phase9a-endgame-admin-token-0123456789");
        }
        return server::http::handle_request(router, r);
    };

    check(call("GET", "/admin/v1/endgame", "characterId=" + std::string(kCharacterA), "", false).status == 401,
          "P9A5: GET /admin/v1/endgame requires admin token");
    const auto g = call("GET", "/admin/v1/endgame", "characterId=" + std::string(kCharacterA), "");
    check(g.status == 200, "P9A5: GET /admin/v1/endgame returns 200");
    const json gj = json::parse(g.body);
    check(gj["azoth"].get<std::uint64_t>() == 20 && gj["umbralShards"].get<std::uint64_t>() == 1000
              && gj["upgradableGear"].size() == 1 && gj["gemsInBag"].size() == 1,
          "P9A5: GET /admin/v1/endgame reports azoth, umbralShards, upgradableGear, and gemsInBag");

    const std::uint32_t flailSlot = gj["upgradableGear"][0]["slot"].get<std::uint32_t>();
    const std::uint32_t rgSlot = gj["gemsInBag"][0]["slot"].get<std::uint32_t>();

    const auto pUp = call("POST", "/admin/v1/endgame", "",
                          json{{"characterId", kCharacterA}, {"action", "upgradeUmbral"}, {"container", 1}, {"slot", flailSlot}, {"targetGearScore", 710}}.dump());
    check(pUp.status == 200 && json::parse(pUp.body)["result"]["ok"].get<bool>()
              && json::parse(pUp.body)["result"]["gearScoreAfter"].get<std::uint32_t>() == 710,
          "P9A5: POST /admin/v1/endgame upgradeUmbral upgrades gear to GS 710");

    const auto swordHold = host.world.inventory().holdings(kCharacterA);
    const std::uint32_t swordSlot = static_cast<std::uint32_t>(find_bag_slot(*swordHold, "1hSwordT5"));
    const auto pGem = call("POST", "/admin/v1/endgame", "",
                           json{{"characterId", kCharacterA}, {"action", "socketGem"}, {"container", 1}, {"slot", swordSlot}, {"gemBagSlot", rgSlot}}.dump());
    check(pGem.status == 200 && json::parse(pGem.body)["result"]["ok"].get<bool>()
              && json::parse(pGem.body)["result"]["isRuneglass"].get<bool>(),
          "P9A5: POST /admin/v1/endgame socketGem sockets Runeglass gem");

    const auto pRespec = call("POST", "/admin/v1/endgame", "",
                              json{{"characterId", kCharacterA}, {"action", "respecMastery"}, {"weapon", "SwordAbilityTable"}}.dump());
    const json rj = json::parse(pRespec.body);
    check(pRespec.status == 200 && rj["result"]["ok"].get<bool>() && rj["azoth"].get<std::uint64_t>() == 14,
          "P9A5: POST /admin/v1/endgame respecMastery deducts 6 Azoth (20 -> 14)");
    host.world.stop_thread();
}

} // namespace

std::vector<Case> phase9a_cases() {
    return {
        {"P9A1", "73 Artifact Kiln recipes unblocked with GS 725 output", artifact_kiln_recipes},
        {"P9A2", "Umbral upgrades 700 -> 800 with UmbralShardT1", umbral_upgrades_700_to_800},
        {"P9A3", "Gem and Runeglass socketing with class compatibility", gem_and_runeglass_socketing},
        {"P9A4", "Azoth-paid Weapon Mastery respec and free solo override", azoth_weapon_mastery_respec},
        {"P9A5", "/admin/v1/endgame GET and POST routes", endgame_admin_routes},
    };
}

} // namespace soulwarden::backend::tests
