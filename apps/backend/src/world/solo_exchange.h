#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/item_catalog.h"

namespace soulwarden::backend::world {

/** One purchasable item in the Solo Exchange (prices are in coin hundredths: 100 = 1.00 coin). */
struct ExchangeEntry {
    std::string itemId;
    std::string name;
    std::string category;
    std::string type;
    std::uint32_t tier{0};
    std::uint32_t maxStack{1};
    std::uint64_t unitPriceCents{100};
    bool curated{false};
};

[[nodiscard]] std::vector<std::string> exchange_categories();
[[nodiscard]] std::optional<ExchangeEntry> exchange_lookup(const gamedata::ItemCatalog* catalog, std::string_view itemId);
[[nodiscard]] nlohmann::json exchange_catalog_json(const gamedata::ItemCatalog* catalog,
                                                   std::string_view category,
                                                   std::string_view query,
                                                   std::size_t limit = 100);

} // namespace soulwarden::backend::world
