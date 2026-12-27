
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "support/test_progression.h"
#include "world/solo_exchange.h"
#include "world/build_presets.h"
#include "world/solo_tuning.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kCharId = "cccccccc-0000-4000-8000-00000000000c";
constexpr const char* kToken = "solo-tuning-test-token-0123456789abcdef01";

bool near_f(float a, float b, float eps = 0.001F) {
    return std::fabs(a - b) <= eps;
}

gamedata::ItemDefinition make_item(const char* id, const char* type, std::uint32_t tier, std::uint32_t maxStack) {
    gamedata::ItemDefinition def;
    def.id = id;
    def.nameKey = std::string("@") + id + "_MasterName";
    def.type = type;
    def.itemClass = type;
    def.tier = tier;
    def.maxStack = maxStack;
    return def;
}

struct SoloTestHost {
    ServerHost host;
    Player player;
    server::http::AdminAccess access;
    server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::Router router;

    SoloTestHost()
        : player(add_player(host.store, kSteamIdA, "Player", kCharId, "SoloHero", state::WorldPosition{100.0F, 200.0F, 50.0F})) {
        host.catalog.set({
            make_item("FluxT3", "Resource", 5, 10000),
            make_item("IngotT2", "Resource", 2, 10000),
            make_item("HoldingRuneT2", "Resource", 2, 10000),
            make_item("CustomMatT3", "Resource", 3, 100),
        });
        set_progression(host);
        if (!access.add(kToken, kSteamIdA)) {
            throw std::runtime_error("solo_tuning_tests: token setup failed");
        }
        server::http::register_admin_routes(router, services, access);
        host.tick();
    }

    service::HttpResponse send(const char* method,
                               const std::string& path,
                               const std::string& query,
                               const std::string& body,
                               const char* token = kToken) {
        service::HttpRequest req;
        req.method = method;
        req.path = path;
        req.query = query;
        req.body = body;
        if (token != nullptr) {
            req.headers.emplace_back(server::http::kAdminTokenHeader, token);
        }
        return server::http::handle_request(router, req);
    }
};

void solo_tuning_presets_clamping_and_persistence(const Options&) {
    const world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    check(vanilla.preset == "vanilla", "vanilla preset name");
    check(near_f(vanilla.characterXpMultiplier, 1.0F), "vanilla charXP is 1.0");
    check(!vanilla.removeFactionChangeCooldown && !vanilla.freeFastTravelAndRespec, "vanilla QoL toggles are false");

    const world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    check(balanced.preset == "solo-balanced", "solo-balanced preset name");
    check(near_f(balanced.characterXpMultiplier, 1.5F), "solo-balanced charXP is 1.5");
    check(near_f(balanced.weaponMasteryXpMultiplier, 2.0F), "solo-balanced weaponXP is 2.0");
    check(near_f(balanced.eliteBossHpMultiplier, 0.65F), "solo-balanced eliteHP is 0.65");
    check(balanced.removeFactionChangeCooldown && balanced.freeFastTravelAndRespec, "solo-balanced QoL toggles are true");

    world::SoloTuning dirty;
    dirty.characterXpMultiplier = 99.0F;
    dirty.coinMultiplier = -5.0F;
    dirty.eliteBossHpMultiplier = 0.05F;
    dirty.eliteBossDamageMultiplier = std::numeric_limits<float>::quiet_NaN();
    const world::SoloTuning clamped = world::clamp_solo_tuning(dirty);
    check(near_f(clamped.characterXpMultiplier, 5.0F), "charXP clamped to 5.0");
    check(near_f(clamped.coinMultiplier, 1.0F), "coin clamped to 1.0");
    check(near_f(clamped.eliteBossHpMultiplier, 0.25F), "eliteHP clamped to 0.25");
    check(near_f(clamped.eliteBossDamageMultiplier, 1.0F), "NaN eliteDmg falls back to 1.0");
    check(clamped.preset == "custom", "modified tuning becomes custom preset");

    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "soulwarden-solo-tuning-test.json";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    world::SoloTuning loaded;
    std::string err;
    check(world::load_solo_tuning(tmp, loaded, err), "missing file loads cleanly");
    check(loaded.preset == "vanilla", "missing file defaults to vanilla");

    const world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");
    check(world::save_solo_tuning(tmp, relaxed, err), "save solo-relaxed succeeds");
    check(world::load_solo_tuning(tmp, loaded, err), "reload solo-relaxed succeeds");
    check(loaded.preset == "solo-relaxed", "reloaded preset is solo-relaxed");
    check(near_f(loaded.characterXpMultiplier, 2.5F), "reloaded charXP is 2.5");
    check(near_f(loaded.eliteBossDamageMultiplier, 0.55F), "reloaded eliteDmg is 0.55");
    std::filesystem::remove(tmp, ec);
}

void solo_tuning_xp_and_respec_hooks(const Options&) {
    SoloTestHost s;
    world::SoloTuning tuning = world::solo_tuning_preset("vanilla");
    tuning.characterXpMultiplier = 2.0F;
    tuning.weaponMasteryXpMultiplier = 3.0F;
    tuning.tradeSkillXpMultiplier = 2.5F;
    tuning.freeFastTravelAndRespec = true;
    check(s.host.world.set_solo_tuning(tuning), "set_solo_tuning succeeds");

    const auto xp1 = s.host.world.progress().add_experience(kCharId, 100);
    check(xp1.ok() && xp1.experience == 200U, "gameplay charXP scales 2.0x (100 -> 200)");

    const auto xp2 = s.host.world.progress().add_experience(kCharId, 50, false);
    check(xp2.ok() && xp2.experience == 250U, "admin charXP (applyTuning=false) stays exact (+50 -> 250)");

    const auto wxp = s.host.world.skills().add_experience(kCharId, "SwordAbilityTable", 10);
    check(wxp.ok() && wxp.rank == 2U && wxp.points == 0U, "weapon mastery XP scales 3.0x (10 -> 30 = rank 2)");

    const auto txp = s.host.world.skills().add_experience(kCharId, "Mining", 10);
    check(txp.ok() && txp.points == 25U, "trade skill XP scales 2.5x (10 -> 25)");

    check(s.host.world.progress().set_level(kCharId, 6).ok(), "set_level(6) succeeds (test cap=6, resetCost=500)");
    const world::AttributeSpend spends[] = {{world::attribute::kStrength, 2}};
    check(s.host.world.progress().spend(kCharId, spends).ok(), "spend 2 STR succeeds");
    check(s.host.world.inventory().set_coin(kCharId, 0).ok(), "set_coin(0) succeeds");
    check(s.host.world.progress().reset_attributes(kCharId).ok(), "free attribute respec succeeds with 0 coin");
}

void solo_tuning_elite_boss_classification(const Options&) {
    auto kindWith = [](const char* type, bool promoted = false) {
        gamedata::CreatureKind k;
        k.creatureType = type;
        k.promotedElite = promoted;
        return k;
    };
    check(!world::is_elite_or_boss(kindWith("Solo")), "Solo is not elite/boss");
    check(!world::is_elite_or_boss(kindWith("Solo+")), "Solo+ is not elite/boss");
    check(!world::is_elite_or_boss(kindWith("Critter")), "Critter is not elite/boss");
    check(world::is_elite_or_boss(kindWith("Elite")), "Elite is elite/boss");
    check(world::is_elite_or_boss(kindWith("EliteBoss")), "EliteBoss is elite/boss");
    check(world::is_elite_or_boss(kindWith("Named_Solo+")), "Named_Solo+ is elite/boss");
    check(world::is_elite_or_boss(kindWith("Dungeon")), "Dungeon is elite/boss");
    check(world::is_elite_or_boss(kindWith("Raid10")), "Raid10 is elite/boss");
    check(world::is_elite_or_boss(kindWith("SoloBoss")), "SoloBoss is elite/boss");
    check(world::is_elite_or_boss(kindWith("Solo", true)), "promotedElite flag marks elite/boss");
}

void solo_tuning_admin_routes_and_exchange_buy(const Options&) {
    SoloTestHost s;

    check(s.send("GET", "/admin/v1/tuning", "", "", nullptr).status == 401, "GET /admin/v1/tuning requires token");

    const auto get1 = s.send("GET", "/admin/v1/tuning", "", "");
    check(get1.status == 200, "GET /admin/v1/tuning returns 200");
    const json j1 = json::parse(get1.body);
    check(j1["ok"].get<bool>() && j1["tuning"]["preset"].get<std::string>() == "vanilla", "default tuning is vanilla");
    check(j1["presets"].contains("solo-balanced"), "presets include solo-balanced");
    check(j1["hooks"]["characterXp"].get<bool>() && j1["hooks"]["fastTravelAzothCost"].get<bool>(), "hooks report active accurately (Phase 5E: fast-travel Azoth cost)");

    const auto set1 = s.send("POST", "/admin/v1/tuning", "", R"({"preset":"solo-balanced"})");
    check(set1.status == 200 && json::parse(set1.body)["tuning"]["preset"].get<std::string>() == "solo-balanced", "POST preset solo-balanced");

    const auto set2 = s.send("POST", "/admin/v1/tuning", "", R"({"characterXpMultiplier":3.25})");
    check(set2.status == 200, "POST custom override returns 200");
    const json j2 = json::parse(set2.body);
    check(j2["tuning"]["preset"].get<std::string>() == "custom" && near_f(j2["tuning"]["characterXpMultiplier"].get<float>(), 3.25F),
          "custom override switches preset to custom");

    const auto catRes = s.send("GET", "/admin/v1/exchange/catalog", "", "");
    check(catRes.status == 200 && json::parse(catRes.body)["items"].size() == 3U, "exchange catalog filters dynamically against loaded items");

    const auto searchRes = s.send("GET", "/admin/v1/exchange/catalog", "q=CustomMat", "");
    check(searchRes.status == 200, "exchange catalog search returns 200");
    const json searchJson = json::parse(searchRes.body);
    check(searchJson["items"].size() == 1U && searchJson["items"][0]["unitPriceCents"].get<std::uint64_t>() == 600U,
          "search prices T3 stackable item at 600 cents (6.00 coin)");

    check(s.host.world.inventory().set_coin(kCharId, 0).ok(), "set coin to 0");
    check(s.send("POST", "/admin/v1/exchange/buy", "", R"({"itemId":"FluxT3","quantity":10})").status == 400,
          "exchange buy rejects with 400 on 0 coin");

    check(s.host.world.inventory().set_coin(kCharId, 1000).ok(), "set coin to 10.00 (1000 cents)");
    const auto okBuy = s.send("POST", "/admin/v1/exchange/buy", "", R"({"itemId":"FluxT3","quantity":10})");
    check(okBuy.status == 200, "exchange buy 10 FluxT3 succeeds");
    const json buyJson = json::parse(okBuy.body);
    check(buyJson["totalCostCents"].get<std::uint64_t>() == 500U && buyJson["coinCents"].get<std::uint64_t>() == 500U
              && buyJson["itemCount"].get<std::uint32_t>() == 10U,
          "exchange buy deducts 500 cents and grants 10 FluxT3");

    check(s.send("POST", "/admin/v1/exchange/buy", "", R"({"itemId":"FluxT3","quantity":20})").status == 400,
          "exchange buy rejects when remaining coin is insufficient");
    check(s.host.store.currency(kCharId, state::kCurrencyCoin) == 500U, "failed buy leaves coin untouched at 500 cents");
}


void solo_tuning_cosmetics_and_solo_veteran_preset(const Options&) {
    SoloTestHost s;
struct LocalSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};
    LocalSink sink;
    const auto entered = s.host.world.enter(1, sink, kCharId, s.player.account.personaId);
    check(entered.error == world::EnterError::none, "character enters world");
    const world::Entity* e = s.host.world.find_character(kCharId);
    check(e != nullptr, "entity present");

    // Default unlockAllStoreCosmetics == false -> vanilla entitlement count (< 100)
    const std::size_t vanillaBits = e->entitlements.size();
    check(!s.host.world.solo_tuning().unlockAllStoreCosmetics, "unlockAllStoreCosmetics defaults to false");
    check(vanillaBits < 100U, "vanilla mode does not unlock all store cosmetics");

    // POST unlockAllStoreCosmetics=true -> live updates online entity to all 4,600 entitlement bits (575 bytes)
    const auto enableRes = s.send("POST", "/admin/v1/tuning", "", R"({"unlockAllStoreCosmetics":true})");
    check(enableRes.status == 200 && json::parse(enableRes.body)["tuning"]["unlockAllStoreCosmetics"].get<bool>(),
          "POST unlockAllStoreCosmetics=true succeeds");
    check(e->entitlements.size() == 575U * 8U, "online entity gets all 4,600 entitlement bits live");

    // Switching preset preserves independent unlockAllStoreCosmetics toggle unless explicitly overridden
    const auto presetRes = s.send("POST", "/admin/v1/tuning", "", R"({"preset":"solo-balanced"})");
    check(presetRes.status == 200 && json::parse(presetRes.body)["tuning"]["unlockAllStoreCosmetics"].get<bool>(),
          "switching preset preserves unlockAllStoreCosmetics");

    // Turning off reverts back to vanilla bits
    const auto disableRes = s.send("POST", "/admin/v1/tuning", "", R"({"unlockAllStoreCosmetics":false})");
    check(disableRes.status == 200 && e->entitlements.size() == vanillaBits, "disabling reverts entitlement bits to vanilla");

    // Verify "solo-veteran" preset is registered in project_presets() with expected character spec
    const auto presets = world::project_presets();
    const auto it = std::find_if(presets.begin(), presets.end(), [](const world::BuildPreset& bp) { return bp.name == "solo-veteran"; });
    check(it != presets.end(), "solo-veteran preset exists in project_presets()");
    if (it != presets.end()) {
        check(it->level == 65U, "solo-veteran level is 65");
        check(it->attributes[world::attribute::kStrength] == 200U && it->attributes[world::attribute::kConstitution] == 131U,
              "solo-veteran attributes STR 200 / CON 131");
        check(it->coin && *it->coin == 2129127U, "solo-veteran coin is 21,291.27 (2129127 cents)");
        check(it->azoth && *it->azoth == 1000U, "solo-veteran azoth is 1000");
        check(it->faction && it->faction->faction == 2U && it->faction->rank == 1U && it->faction->reputation == 3000U,
              "solo-veteran faction Marauders Gladiator 3000 rep");
        check(it->tradeSkills.size() == 6U, "solo-veteran has 6 trade skills");
    }
}

} // namespace

std::vector<Case> solo_tuning_cases() {
    return {
        {"solo_tuning.presets_clamping_and_persistence", "presets, clamping, and JSON persistence", solo_tuning_presets_clamping_and_persistence},
        {"solo_tuning.xp_and_respec_hooks", "XP multipliers and free respec hooks", solo_tuning_xp_and_respec_hooks},
        {"solo_tuning.elite_boss_classification", "elite and boss creatureType classification", solo_tuning_elite_boss_classification},
        {"solo_tuning.admin_routes_and_exchange_buy", "admin tuning routes and Solo Exchange buy", solo_tuning_admin_routes_and_exchange_buy},
        {"solo_tuning.cosmetics_and_solo_veteran_preset", "store cosmetics toggle and Solo Veteran preset", solo_tuning_cosmetics_and_solo_veteran_preset},
    };
}

} // namespace soulwarden::backend::tests
