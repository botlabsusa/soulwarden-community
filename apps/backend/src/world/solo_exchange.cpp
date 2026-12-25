#include "world/solo_exchange.h"

#include <algorithm>
#include <unordered_set>

namespace soulwarden::backend::world {
namespace {

struct CuratedSpec {
    const char* itemId;
    const char* name;
    const char* category;
    std::uint64_t unitPriceCents;
};

constexpr const char* kCatBags = "Bags & Runes of Holding";
constexpr const char* kCatReagents = "Refining Reagents";
constexpr const char* kCatMaterials = "Metals, Wood, Cloth & Leather";
constexpr const char* kCatConsumables = "Consumables & Azoth";

constexpr CuratedSpec kCurated[] = {
    {"HoldingRuneT2", "Minor Rune of Holding", kCatBags, 25000},
    {"HoldingRuneT3", "Common Rune of Holding", kCatBags, 50000},
    {"HoldingRuneT4", "Major Rune of Holding", kCatBags, 100000},
    {"HoldingRuneT5", "Greater Rune of Holding", kCatBags, 150000},
    {"HoldingRuneT6", "Grand Rune of Holding", kCatBags, 250000},

    {"FluxT3", "Sand Flux", kCatReagents, 50},
    {"FluxT4", "Shelldust Flux", kCatReagents, 150},
    {"FluxT5", "Obsidian Flux", kCatReagents, 400},
    {"SandpaperT3", "Coarse Sandpaper", kCatReagents, 50},
    {"SandpaperT4", "Fine Sandpaper", kCatReagents, 150},
    {"SandpaperT5", "Obsidian Sandpaper", kCatReagents, 400},
    {"TanninT3", "Tannin", kCatReagents, 50},
    {"TanninT4", "Rested Tannin", kCatReagents, 150},
    {"TanninT5", "Aged Tannin", kCatReagents, 400},
    {"ClothWeaveT3", "Crossweave", kCatReagents, 50},
    {"ClothWeaveT4", "Silkweave", kCatReagents, 150},
    {"ClothWeaveT5", "Wireweave", kCatReagents, 400},
    {"SolventT3", "Weak Solvent", kCatReagents, 50},
    {"SolventT4", "Potent Solvent", kCatReagents, 150},
    {"SolventT5", "Pure Solvent", kCatReagents, 400},

    {"IngotT2", "Iron Ingot", kCatMaterials, 50},
    {"IngotT3", "Steel Ingot", kCatMaterials, 150},
    {"IngotT4", "Starmetal Ingot", kCatMaterials, 400},
    {"IngotT5", "Orichalcum Ingot", kCatMaterials, 1000},
    {"IngotT51", "Asmodeum", kCatMaterials, 6000},
    {"IngotT52", "Mythril Ingot", kCatMaterials, 1800},
    {"IngotT53", "Prismatic Ingot", kCatMaterials, 12000},

    {"TimberT2", "Timber", kCatMaterials, 40},
    {"TimberT3", "Lumber", kCatMaterials, 120},
    {"TimberT4", "Wyrdwood Planks", kCatMaterials, 350},
    {"TimberT5", "Ironwood Planks", kCatMaterials, 900},
    {"TimberT51", "Glittering Ebony", kCatMaterials, 5500},
    {"TimberT52", "Runewood Planks", kCatMaterials, 1600},
    {"TimberT53", "Prismatic Planks", kCatMaterials, 11000},

    {"ClothT2", "Linen", kCatMaterials, 40},
    {"ClothT3", "Sateen", kCatMaterials, 120},
    {"ClothT4", "Silk", kCatMaterials, 350},
    {"ClothT5", "Infused Silk", kCatMaterials, 900},
    {"ClothT51", "Phoenixweave", kCatMaterials, 5500},
    {"ClothT52", "Spinfiber", kCatMaterials, 1600},
    {"ClothT53", "Prismatic Cloth", kCatMaterials, 11000},

    {"LeatherT2", "Coarse Leather", kCatMaterials, 40},
    {"LeatherT3", "Rugged Leather", kCatMaterials, 120},
    {"LeatherT4", "Layered Leather", kCatMaterials, 350},
    {"LeatherT5", "Infused Leather", kCatMaterials, 900},
    {"LeatherT51", "Runic Leather", kCatMaterials, 5500},
    {"LeatherT52", "Dark Leather", kCatMaterials, 1600},
    {"LeatherT53", "Prismatic Leather", kCatMaterials, 11000},

    {"Bundle_AzothVial_5", "Vial of Suspended Azoth Bundle (x5)", kCatConsumables, 7500},
    {"AzothWaterT1", "Azoth Water", kCatConsumables, 1500},
    {"AzothInductor", "Azoth Inductor", kCatConsumables, 50000},
    {"PotionHealthT1", "Weak Health Potion", kCatConsumables, 50},
    {"PotionHealthT2", "Common Health Potion", kCatConsumables, 100},
    {"PotionHealthT3", "Strong Health Potion", kCatConsumables, 200},
    {"PotionHealthT4", "Powerful Health Potion", kCatConsumables, 400},
    {"PotionHealthT5", "Infused Health Potion", kCatConsumables, 800},
    {"PotionManaT1", "Weak Mana Potion", kCatConsumables, 50},
    {"PotionManaT2", "Common Mana Potion", kCatConsumables, 100},
    {"PotionManaT3", "Strong Mana Potion", kCatConsumables, 200},
    {"PotionManaT4", "Powerful Mana Potion", kCatConsumables, 400},
    {"PotionManaT5", "Infused Mana Potion", kCatConsumables, 800},
    {"PotionRegenT1", "Common Regeneration Potion", kCatConsumables, 150},
    {"PotionRegenT2", "Strong Regeneration Potion", kCatConsumables, 300},
    {"PotionRegenT3", "Powerful Regeneration Potion", kCatConsumables, 600},
    {"PotionRegenT4", "Infused Regeneration Potion", kCatConsumables, 1200},
    {"HoningStoneT2", "Weak Honing Stone", kCatConsumables, 500},
    {"HoningStoneT3", "Common Honing Stone", kCatConsumables, 1200},
    {"HoningStoneT4", "Strong Honing Stone", kCatConsumables, 2500},
    {"HoningStoneT5", "Powerful Honing Stone", kCatConsumables, 5000},
};

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

const CuratedSpec* find_curated(std::string_view itemId) {
    const std::string needle = lower_ascii(itemId);
    for (const CuratedSpec& spec : kCurated) {
        if (lower_ascii(spec.itemId) == needle) {
            return &spec;
        }
    }
    return nullptr;
}

std::uint64_t tier_price_cents(const gamedata::ItemDefinition& def) {
    std::uint64_t base = 100;
    switch (def.tier) {
    case 0:
    case 1:
        base = 100;
        break;
    case 2:
        base = 250;
        break;
    case 3:
        base = 600;
        break;
    case 4:
        base = 1500;
        break;
    default:
        base = 3500;
        break;
    }
    if (def.maxStack <= 1) {
        base *= 5;
    }
    return base;
}

ExchangeEntry make_entry(const gamedata::ItemDefinition& def, const CuratedSpec* curated) {
    ExchangeEntry entry;
    entry.itemId = def.id;
    entry.name = curated != nullptr ? std::string(curated->name) : def.id;
    entry.category = curated != nullptr ? std::string(curated->category) : (def.type.empty() ? "Catalog" : def.type);
    entry.type = def.type;
    entry.tier = def.tier;
    entry.maxStack = def.maxStack;
    entry.unitPriceCents = curated != nullptr ? curated->unitPriceCents : tier_price_cents(def);
    entry.curated = curated != nullptr;
    return entry;
}

nlohmann::json entry_to_json(const ExchangeEntry& entry) {
    return nlohmann::json{
        {"itemId", entry.itemId},
        {"name", entry.name},
        {"category", entry.category},
        {"type", entry.type},
        {"tier", entry.tier},
        {"maxStack", entry.maxStack},
        {"unitPriceCents", entry.unitPriceCents},
        {"unitPriceCoin", static_cast<double>(entry.unitPriceCents) / 100.0},
        {"curated", entry.curated},
    };
}

} // namespace

std::vector<std::string> exchange_categories() {
    return {kCatBags, kCatReagents, kCatMaterials, kCatConsumables};
}

std::optional<ExchangeEntry> exchange_lookup(const gamedata::ItemCatalog* catalog, std::string_view itemId) {
    if (catalog == nullptr || itemId.empty()) {
        return std::nullopt;
    }
    const gamedata::ItemDefinition* def = catalog->find(itemId);
    if (def == nullptr) {
        return std::nullopt;
    }
    return make_entry(*def, find_curated(def->id));
}

nlohmann::json exchange_catalog_json(const gamedata::ItemCatalog* catalog,
                                     std::string_view category,
                                     std::string_view query,
                                     std::size_t limit) {
    limit = std::clamp<std::size_t>(limit, 1, 200);
    nlohmann::json items = nlohmann::json::array();
    std::size_t total = 0;

    if (catalog != nullptr) {
        const std::string catLower = lower_ascii(category);
        const bool filterCategory = !catLower.empty() && catLower != "all";
        const std::string qLower = lower_ascii(query);

        if (qLower.empty()) {
            for (const CuratedSpec& spec : kCurated) {
                if (filterCategory && lower_ascii(spec.category) != catLower) {
                    continue;
                }
                const gamedata::ItemDefinition* def = catalog->find(spec.itemId);
                if (def == nullptr) {
                    continue;
                }
                ++total;
                if (items.size() < limit) {
                    items.push_back(entry_to_json(make_entry(*def, &spec)));
                }
            }
        } else {
            std::unordered_set<std::string> seen;
            for (const CuratedSpec& spec : kCurated) {
                if (filterCategory && lower_ascii(spec.category) != catLower) {
                    continue;
                }
                if (lower_ascii(spec.itemId).find(qLower) == std::string::npos
                    && lower_ascii(spec.name).find(qLower) == std::string::npos) {
                    continue;
                }
                const gamedata::ItemDefinition* def = catalog->find(spec.itemId);
                if (def == nullptr) {
                    continue;
                }
                seen.insert(lower_ascii(def->id));
                ++total;
                if (items.size() < limit) {
                    items.push_back(entry_to_json(make_entry(*def, &spec)));
                }
            }
            if (!filterCategory || catLower == "catalog") {
                std::size_t searchTotal = 0;
                const auto found = catalog->search(query, 0, limit, &searchTotal);
                for (const gamedata::ItemDefinition* def : found) {
                    if (def == nullptr || def->maxStack == 0) {
                        continue;
                    }
                    const std::string key = lower_ascii(def->id);
                    if (!seen.insert(key).second) {
                        continue;
                    }
                    ++total;
                    if (items.size() < limit) {
                        items.push_back(entry_to_json(make_entry(*def, find_curated(def->id))));
                    }
                }
            }
        }
    }

    return nlohmann::json{
        {"ok", true},
        {"categories", exchange_categories()},
        {"items", std::move(items)},
        {"total", total},
    };
}

} // namespace soulwarden::backend::world
