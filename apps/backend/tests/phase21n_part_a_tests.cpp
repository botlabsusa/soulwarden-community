// Phase 21N Part A: Crafting from storage (7046+7047+consume), bulk salvage (6468), and housing 3663 units check.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "gamedata/item_catalog.h"
#include "server/hub/wire.h"
#include "server/rep/crafting_messages.h"
#include "server/rep/item_requests.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/item.h"
#include "world/storage_shed.h"
#include "world/world.h"

namespace soulwarden::backend::tests {

namespace {

using missionfix::Factions;
using missionfix::kCharacterA;

void p21n1_storage_search_7046_and_7047_wire(const Options&) {
    const std::array<std::uint8_t, 16> uuid{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const std::vector<server::rep::StorageSearchItem> items{
        {gamedata::item_id_crc("FlintT1"), 42U},
        {gamedata::item_id_crc("WoodT1"), 120U},
    };
    const auto body7046 = server::rep::storage_search_result_body(101ULL, 202ULL, uuid, items);
    check(body7046.size() > 32, "P21N1: 7046 body contains StorageItemSimple (7049) entries");

    const auto body7047 = server::rep::storage_search_ready_body(101ULL, 202ULL, uuid, true);
    check(body7047.size() == 33, "P21N1: 7047 OnStorageSearchResponseReady is 16 header + 16 uuid + 1 ready byte");
    check(body7047.back() == 1U, "P21N1: 7047 trailing ready byte is 1");
}

void p21n2_storage_shed_count_and_consume_for_craft(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;

    // Deposit across two different settlements and verify cross-town aggregation + consumption
    const auto d1 = w.storage_shed().deposit_direct(kCharacterA, 2, "FlintT1", 10, 0, {}, false);
    const auto d2 = w.storage_shed().deposit_direct(kCharacterA, 6, "FlintT1", 15, 0, {}, false);
    check(d1.ok() && d2.ok(), "P21N2: deposit_direct succeeds across settlements 2 and 6");
    check(w.storage_shed().count_item(kCharacterA, "FlintT1") == 25, "P21N2: cross-town count_item sums to 25");

    const bool consumed = w.storage_shed().consume_for_craft(kCharacterA, {{"FlintT1", 18}});
    check(consumed, "P21N2: consume_for_craft deducts 18 across settlements");
    check(w.storage_shed().count_item(kCharacterA, "FlintT1") == 7, "P21N2: 7 remaining after consuming 18 of 25");

    const bool overdraw = w.storage_shed().consume_for_craft(kCharacterA, {{"FlintT1", 100}});
    check(!overdraw, "P21N2: consume_for_craft refuses overdraw");
}

void p21n3_bulk_salvage_6468_wire_and_sync_reasons(const Options&) {
    check(server::rep::kTypeSalvageItemsInInventory == 6468U,
          "P21N3: SalvageItemsInInventory verified as type 6468 in client 22469132");
    check(world::sync::kItemSalvaged == 24U && world::sync::kOpenRewardChest == 26U && world::sync::kSalvageReward == 33U,
          "P21N3: sync reasons 24, 26, and 33 match client 22469132");

    server::hub::Writer wr;
    wr.u64(0x1111ULL);
    wr.u64(0x2222ULL);
    wr.size(3U);
    wr.u32(0U);
    wr.u32(4U);
    wr.u32(9U);
    const auto parsed = server::rep::read_bulk_salvage_request(wr.data());
    check(parsed.has_value(), "P21N3: read_bulk_salvage_request parses valid 6468 payload");
    check(parsed && parsed->slots.size() == 3 && parsed->slots[0] == 0 && parsed->slots[1] == 4 && parsed->slots[2] == 9,
          "P21N3: parsed bag slot list matches [0, 4, 9]");
}

void p21n4_housing_3663_quantization_matches_exe_22469132(const Options&) {
    // Verified in NewWorld.exe 22469132 (0x35207A0 / 0x3534570): int16(round(m * 4)), step 0.25 m.
    check(server::rep::quantize_house_position(0.0F) == 0U, "P21N4: 0.0 m -> 0");
    check(server::rep::quantize_house_position(1.25F) == 5U, "P21N4: 1.25 m -> 5 (int16/4)");
    check(static_cast<std::int16_t>(server::rep::quantize_house_position(-2.5F)) == -10,
          "P21N4: -2.5 m -> -10 (int16/4)");
}

} // namespace

std::vector<Case> phase21n_part_a_cases() {
    return {
        {"P21N1", "Phase 21N-A: 7046 StorageItemSimple + 7047 ready=1 wire encoding", p21n1_storage_search_7046_and_7047_wire},
        {"P21N2", "Phase 21N-A: cross-town StorageShed count_item and consume_for_craft", p21n2_storage_shed_count_and_consume_for_craft},
        {"P21N3", "Phase 21N-A: bulk salvage 6468 wire reader and sync reasons 24/26/33", p21n3_bulk_salvage_6468_wire_and_sync_reasons},
        {"P21N4", "Phase 21N-A: housing 3663 position units verified as int16/4 m", p21n4_housing_3663_quantization_matches_exe_22469132},
    };
}

} // namespace soulwarden::backend::tests
