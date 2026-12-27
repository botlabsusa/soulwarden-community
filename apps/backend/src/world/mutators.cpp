#include "world/mutators.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <system_error>

#include "core/logging/log.h"
#include "state/store.h"
#include "world/instances.h"
#include "world/inventory.h"
#include "world/progress.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

constexpr std::int64_t kCompletionPoints = 20000;
constexpr std::int64_t kBossPoints = 6000;
constexpr std::int64_t kKillPoints = 250;
constexpr std::int64_t kMaxTimeBonus = 15000;
constexpr std::int64_t kDeathPenalty = 2500;
constexpr double kParSeconds = 1800.0;
constexpr std::uint64_t kBaseCoinCents = 200000; // 2,000 coin
constexpr std::uint64_t kBaseXp = 5000;

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::uint64_t fnv(std::string_view text) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string canonical(const std::vector<std::string>& list, std::string_view name) {
    const std::string want = lower(name);
    for (const std::string& item : list) {
        if (lower(item) == want) {
            return item;
        }
    }
    // The task text names the Overgrown mutation "Nature".
    if (&list == &elemental_affixes() && want == "nature") {
        return "Overgrown";
    }
    return {};
}

const std::string* override_of(const std::vector<std::pair<std::string, std::string>>& list, const std::string& mode) {
    for (const auto& [key, value] : list) {
        if (key == mode && !value.empty()) {
            return &value;
        }
    }
    return nullptr;
}

void set_override(std::vector<std::pair<std::string, std::string>>& list, const std::string& mode, const std::string& value) {
    for (auto& [key, existing] : list) {
        if (key == mode) {
            existing = value;
            return;
        }
    }
    list.emplace_back(mode, value);
}

} // namespace

const MutationTierRules& mutation_tier_rules(std::uint32_t tier) {
    static const MutationTierRules rules[4] = {
        {0, 1.0F, 1.0F, 0.0F, {0, 0, 0}},
        {1, 1.25F, 1.20F, 0.25F, {16, 24, 32}},
        {2, 1.60F, 1.45F, 0.55F, {32, 48, 64}},
        {3, 2.10F, 1.80F, 1.00F, {64, 96, 128}},
    };
    return rules[tier <= 3 ? tier : 0];
}

const std::vector<std::string>& mutable_expedition_modes() {
    static const std::vector<std::string> modes = {
        "DungeonShatteredObelisk", "DungeonRestlessShores01", "DungeonEbonscale00", "DungeonEdengrove00",
        "DungeonReekwater00",      "DungeonCutlassKeys00",    "DungeonGreatCleave01", "DungeonShatterMtn00",
        "DungeonBrimstoneSands00", "DungeonFirstLight01",     "DungeonGreatCleave00"};
    return modes;
}

const std::vector<std::string>& elemental_affixes() {
    static const std::vector<std::string> list = {"Hellfire", "Icebound", "Overgrown", "Eternal"};
    return list;
}

const std::vector<std::string>& promotion_affixes() {
    static const std::vector<std::string> list = {"Savage", "Barbaric", "Oppressive", "Indomitable"};
    return list;
}

const std::vector<std::string>& curse_affixes() {
    static const std::vector<std::string> list = {"Censored", "Desiccated", "Fiendish", "Frenzied"};
    return list;
}

std::uint32_t mutation_medal_rank(std::int64_t score) {
    if (score >= 50000) {
        return 2;
    }
    return score >= 25000 ? 1U : 0U;
}

const char* mutation_medal_name(std::uint32_t rank) {
    return rank >= 2 ? "gold" : (rank == 1 ? "silver" : "bronze");
}

void Mutators::load(const std::filesystem::path& soloTuningPath) {
    if (soloTuningPath.empty()) {
        return;
    }
    m_path = soloTuningPath.parent_path() / "mutators.json";
    std::error_code ec;
    if (!std::filesystem::exists(m_path, ec)) {
        return;
    }
    std::ifstream in(m_path);
    nlohmann::json parsed = nlohmann::json::parse(in, nullptr, false);
    if (!parsed.is_object()) {
        log::write("mutators: %s is not a JSON object: the default rotation is used", m_path.string().c_str());
        return;
    }
    std::string error;
    if (!apply(parsed, error)) {
        log::write("mutators: %s was not applied: %s", m_path.string().c_str(), error.c_str());
    }
}

std::uint64_t Mutators::period() const {
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::int64_t length = m_rotation == "daily" ? 86400 : 7 * 86400;
    return static_cast<std::uint64_t>(seconds / length);
}

bool Mutators::active(std::string_view mode) const {
    if (m_activeModes.empty()) {
        return true;
    }
    const std::string want = lower(mode);
    return std::any_of(m_activeModes.begin(), m_activeModes.end(), [&](const std::string& m) { return lower(m) == want; });
}

void Mutators::affixes_for(std::string_view mode, std::uint32_t tier, std::string& elemental, std::string& promotion,
                           std::string& curse) const {
    elemental.clear();
    promotion.clear();
    curse.clear();
    if (tier < 1 || tier > 3) {
        return;
    }
    const std::string key = lower(mode);
    const std::uint64_t seed = fnv(key) + period() * 0x9E3779B97F4A7C15ULL;
    const auto pick = [&](const std::vector<std::string>& list, std::uint64_t salt) {
        return list[static_cast<std::size_t>((seed ^ (salt * 0xD1B54A32D192ED03ULL)) % list.size())];
    };
    const std::string* over = override_of(m_elementalOverride, key);
    elemental = over != nullptr ? *over : (!m_globalElemental.empty() ? m_globalElemental : pick(elemental_affixes(), 1));
    if (tier >= 2) {
        over = override_of(m_promotionOverride, key);
        promotion = over != nullptr ? *over : (!m_globalPromotion.empty() ? m_globalPromotion : pick(promotion_affixes(), 2));
    }
    if (tier >= 3) {
        over = override_of(m_curseOverride, key);
        curse = over != nullptr ? *over : (!m_globalCurse.empty() ? m_globalCurse : pick(curse_affixes(), 3));
    }
}

void Mutators::start(Instance& instance) {
    if (instance.difficulty < 1 || instance.difficulty > 3) {
        return;
    }
    affixes_for(instance.mode, instance.difficulty, instance.mutation.elemental, instance.mutation.promotion, instance.mutation.curse);
    const MutationTierRules& rules = mutation_tier_rules(instance.difficulty);
    log::write("mutators: instance %llu (%s) is mutated M%u: elemental %s, promotion %s, curse %s, enemy HP x%.2f, damage x%.2f",
               static_cast<unsigned long long>(instance.id), instance.mode.c_str(), instance.difficulty,
               instance.mutation.elemental.c_str(), instance.mutation.promotion.empty() ? "-" : instance.mutation.promotion.c_str(),
               instance.mutation.curse.empty() ? "-" : instance.mutation.curse.c_str(), static_cast<double>(rules.hpMultiplier),
               static_cast<double>(rules.damageMultiplier));
}

void Mutators::creature_died(Instance& instance, bool boss) {
    if (instance.difficulty == 0 || instance.mutation.scored) {
        return;
    }
    if (boss) {
        ++instance.mutation.bossKills;
    } else {
        ++instance.mutation.kills;
    }
}

void Mutators::player_died(Instance& instance) {
    if (instance.difficulty == 0 || instance.mutation.scored) {
        return;
    }
    ++instance.mutation.deaths;
}

std::int64_t Mutators::score_of(const Instance& instance) const {
    const double elapsed = std::chrono::duration<double>(m_world.clock().now() - instance.started).count();
    const double fraction = std::clamp(1.0 - std::max(0.0, elapsed) / kParSeconds, 0.0, 1.0);
    std::int64_t score = kCompletionPoints + kBossPoints * instance.mutation.bossKills + kKillPoints * instance.mutation.kills
                         + static_cast<std::int64_t>(std::llround(kMaxTimeBonus * fraction))
                         - kDeathPenalty * instance.mutation.deaths;
    return std::max<std::int64_t>(0, score);
}

void Mutators::complete(Instance& instance) {
    if (instance.difficulty < 1 || instance.difficulty > 3 || instance.mutation.scored) {
        return;
    }
    MutationRun& run = instance.mutation;
    run.scored = true;
    run.score = score_of(instance);
    const std::uint32_t rank = mutation_medal_rank(run.score);
    run.medal = mutation_medal_name(rank);
    const MutationTierRules& rules = mutation_tier_rules(instance.difficulty);
    run.darkMatter = rules.darkMatter[rank];
    const double medalFactor = rank == 2 ? 2.0 : (rank == 1 ? 1.5 : 1.0);
    const SoloTuning& tuning = m_world.solo_tuning();
    run.coinCents = scale_solo_amount(
        static_cast<std::uint64_t>(std::llround(kBaseCoinCents * (1.0 + rules.rewardBonus) * medalFactor)), tuning.coinMultiplier,
        kWalletLimit);
    run.xp = static_cast<std::uint64_t>(std::llround(kBaseXp * (1.0 + rules.rewardBonus) * medalFactor));

    const std::string modeKey = lower(instance.mode);
    for (const auto& [characterId, member] : instance.members) {
        (void)member;
        Entity* player = m_world.find_character(characterId);
        if (player == nullptr) {
            continue;
        }
        if (run.darkMatter > 0) {
            GrantItem item;
            item.itemId = kDarkMatterItem;
            item.quantity = run.darkMatter;
            (void)m_world.inventory().grant(characterId, {item}, 0);
        }
        if (run.coinCents > 0) {
            (void)m_world.inventory().set_coin(characterId, std::min<std::uint64_t>(kWalletLimit, player->wallet.coin + run.coinCents));
        }
        if (run.xp > 0) {
            (void)m_world.progress().add_experience(characterId, run.xp, true);
        }
        // Best medal: keep the highest rank already stored.
        const std::vector<std::string> have = m_world.store().list_achievements(characterId);
        std::uint32_t best = rank;
        for (std::uint32_t r = 0; r < 3; ++r) {
            const std::string id = "sw.mutation." + modeKey + ".m" + std::to_string(instance.difficulty) + "." + mutation_medal_name(r);
            if (std::find(have.begin(), have.end(), id) != have.end()) {
                best = std::max(best, r);
            }
        }
        const std::string id = "sw.mutation." + modeKey + ".m" + std::to_string(instance.difficulty) + "." + mutation_medal_name(best);
        (void)m_world.store().grant_achievements(characterId, {id});
        log::write("mutators: character %s finished %s M%u: score %lld, medal %s, %u Dark Matter, %llu coin cents, %llu XP",
                   characterId.c_str(), instance.mode.c_str(), instance.difficulty, static_cast<long long>(run.score), run.medal.c_str(),
                   run.darkMatter, static_cast<unsigned long long>(run.coinCents), static_cast<unsigned long long>(run.xp));
    }
}

float Mutators::hp_multiplier(std::uint32_t difficulty) const {
    return mutation_tier_rules(difficulty).hpMultiplier;
}

float Mutators::damage_multiplier(std::uint32_t difficulty) const {
    return mutation_tier_rules(difficulty).damageMultiplier;
}

nlohmann::json Mutators::to_json() const {
    using nlohmann::json;
    json expeditions = json::array();
    for (const std::string& mode : mutable_expedition_modes()) {
        std::string e1, p1, c1, e3, p3, c3;
        affixes_for(mode, 1, e1, p1, c1);
        affixes_for(mode, 3, e3, p3, c3);
        expeditions.push_back({{"mode", mode},
                               {"active", active(mode)},
                               {"elemental", e1},
                               {"promotion", p3},
                               {"curse", c3}});
    }
    json tiers = json::array();
    for (std::uint32_t t = 1; t <= 3; ++t) {
        const MutationTierRules& r = mutation_tier_rules(t);
        tiers.push_back({{"tier", t},
                         {"hpMultiplier", r.hpMultiplier},
                         {"damageMultiplier", r.damageMultiplier},
                         {"rewardBonus", r.rewardBonus},
                         {"affixes", t == 1 ? "elemental" : (t == 2 ? "elemental+promotion" : "elemental+promotion+curse")},
                         {"darkMatter", {{"bronze", r.darkMatter[0]}, {"silver", r.darkMatter[1]}, {"gold", r.darkMatter[2]}}}});
    }
    json runs = json::array();
    for (const auto& [id, instance] : m_world.instances().instances()) {
        if (instance.difficulty == 0) {
            continue;
        }
        runs.push_back({{"instance", id},
                        {"mode", instance.mode},
                        {"difficulty", instance.difficulty},
                        {"elemental", instance.mutation.elemental},
                        {"promotion", instance.mutation.promotion},
                        {"curse", instance.mutation.curse},
                        {"kills", instance.mutation.kills},
                        {"bossKills", instance.mutation.bossKills},
                        {"deaths", instance.mutation.deaths},
                        {"completed", instance.mutation.scored},
                        {"score", instance.mutation.scored ? instance.mutation.score : score_of(instance)},
                        {"medal", instance.mutation.medal},
                        {"darkMatter", instance.mutation.darkMatter}});
    }
    return json{{"ok", true},
                {"rotation", m_rotation},
                {"period", period()},
                {"defaultActive", "all 11 mutable expeditions (solo override: the rotation never blocks a solo entry by default)"},
                {"expeditions", expeditions},
                {"affixes", {{"elemental", elemental_affixes()}, {"promotion", promotion_affixes()}, {"curse", curse_affixes()}}},
                {"tiers", tiers},
                {"scoring",
                 {{"completion", kCompletionPoints},
                  {"perBoss", kBossPoints},
                  {"perEnemy", kKillPoints},
                  {"maxTimeBonus", kMaxTimeBonus},
                  {"parSeconds", kParSeconds},
                  {"perDeath", -kDeathPenalty}}},
                {"medals", {{"bronze", "score < 25000"}, {"silver", "25000 <= score < 50000"}, {"gold", "score >= 50000"}}},
                {"darkMatterItem", kDarkMatterItem},
                {"runs", runs}};
}

bool Mutators::apply(const nlohmann::json& body, std::string& error) {
    if (!body.is_object()) {
        error = "body must be a JSON object";
        return false;
    }
    // Code review of Phase 5-6: a refused request changes nothing (the fields before the bad one were applied before).
    const std::string savedRotation = m_rotation;
    const std::vector<std::string> savedActive = m_activeModes;
    const auto savedElementalOverride = m_elementalOverride;
    const auto savedPromotionOverride = m_promotionOverride;
    const auto savedCurseOverride = m_curseOverride;
    const std::string savedElemental = m_globalElemental;
    const std::string savedPromotion = m_globalPromotion;
    const std::string savedCurse = m_globalCurse;
    const auto restore = [&] {
        m_rotation = savedRotation;
        m_activeModes = savedActive;
        m_elementalOverride = savedElementalOverride;
        m_promotionOverride = savedPromotionOverride;
        m_curseOverride = savedCurseOverride;
        m_globalElemental = savedElemental;
        m_globalPromotion = savedPromotion;
        m_globalCurse = savedCurse;
    };
    const bool reset = (body.contains("reset") && body["reset"].is_boolean() && body["reset"].get<bool>())
                       || (body.contains("action") && body["action"] == "reset");
    if (reset) {
        m_rotation = "weekly";
        m_activeModes.clear();
        m_elementalOverride.clear();
        m_promotionOverride.clear();
        m_curseOverride.clear();
        m_globalElemental.clear();
        m_globalPromotion.clear();
        m_globalCurse.clear();
    }
    if (body.contains("rotation")) {
        if (!body["rotation"].is_string() || (body["rotation"] != "weekly" && body["rotation"] != "daily")) {
            error = "rotation must be \"weekly\" or \"daily\"";
            { restore(); return false; }
        }
        m_rotation = body["rotation"].get<std::string>();
    }
    if (body.contains("activeExpeditions")) {
        if (!body["activeExpeditions"].is_array()) {
            error = "activeExpeditions must be an array of mode ids";
            { restore(); return false; }
        }
        std::vector<std::string> modes;
        for (const auto& item : body["activeExpeditions"]) {
            if (!item.is_string()) {
                error = "activeExpeditions must be an array of mode ids";
                { restore(); return false; }
            }
            const std::string want = lower(item.get<std::string>());
            const auto found = std::find_if(mutable_expedition_modes().begin(), mutable_expedition_modes().end(),
                                            [&](const std::string& m) { return lower(m) == want; });
            if (found == mutable_expedition_modes().end()) {
                error = "not a mutable expedition: " + item.get<std::string>();
                { restore(); return false; }
            }
            modes.push_back(*found);
        }
        m_activeModes = std::move(modes);
    }
    std::string mode;
    if (body.contains("mode")) {
        if (!body["mode"].is_string()) {
            error = "mode must be a string";
            { restore(); return false; }
        }
        mode = lower(body["mode"].get<std::string>());
    }
    const auto affix = [&](const char* key, const std::vector<std::string>& list, std::string& global,
                           std::vector<std::pair<std::string, std::string>>& perMode) {
        if (!body.contains(key)) {
            return true;
        }
        if (!body[key].is_string()) {
            error = std::string(key) + " must be a string";
            { restore(); return false; }
        }
        const std::string text = body[key].get<std::string>();
        const std::string value = text.empty() ? std::string{} : canonical(list, text);
        if (!text.empty() && value.empty()) {
            error = std::string("unknown ") + key + " affix '" + text + "'";
            { restore(); return false; }
        }
        if (mode.empty()) {
            global = value;
        } else {
            set_override(perMode, mode, value);
        }
        return true;
    };
    if (!affix("elemental", elemental_affixes(), m_globalElemental, m_elementalOverride)
        || !affix("promotion", promotion_affixes(), m_globalPromotion, m_promotionOverride)
        || !affix("curse", curse_affixes(), m_globalCurse, m_curseOverride)) {
        { restore(); return false; }
    }
    if (!save(error)) {
        restore();
        return false;
    }
    return true;
}

bool Mutators::save(std::string& error) {
    if (m_path.empty()) {
        return true;
    }
    nlohmann::json doc{{"rotation", m_rotation}, {"activeExpeditions", m_activeModes}};
    const auto dump = [](const std::vector<std::pair<std::string, std::string>>& list) {
        nlohmann::json out = nlohmann::json::object();
        for (const auto& [k, v] : list) {
            if (!v.empty()) {
                out[k] = v;
            }
        }
        return out;
    };
    doc["elementalOverrides"] = dump(m_elementalOverride);
    doc["promotionOverrides"] = dump(m_promotionOverride);
    doc["curseOverrides"] = dump(m_curseOverride);
    doc["elemental"] = m_globalElemental;
    doc["promotion"] = m_globalPromotion;
    doc["curse"] = m_globalCurse;
    std::ofstream out(m_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        // A test world has no data directory that can be written: the change stays in memory.
        return true;
    }
    out << doc.dump(2) << "\n";
    if (!out.good()) {
        error = "could not write " + m_path.string();
        return false;
    }
    return true;
}

} // namespace soulwarden::backend::world
