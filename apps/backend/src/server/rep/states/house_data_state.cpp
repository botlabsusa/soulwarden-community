#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::HouseDataReplicatedState (Phase 21G part B; native-specs/phase21g-housing.md).
// Type index 3663 (c2938fce-af7a-447e-bae7-afcbfcc852af), constructor 0x3517D40.
// Slice: slices/housing/housedatamaster.dynamicslice (AssetId 901E86D093A25F4BBFE76F0B3CEF354B, subId 2),
// slot kHouseDataSlot = 1 (HouseDataComponent m_replicationIndex = 1).
//
// Group 0:
//   (0, 0) housingItems  ReplicatedVector<HousingItemServerData> full form:
//            changes:size = 0, version(has=0):u8 = 0, count:size, elements[count]:
//              1. m_positionOffset: 3x BE u16 (int16(round(m * 4)), clamped to [-32768, 32767])
//              2. m_rotation: compressed unit quaternion (0x87A8D0; identity = 0x6E)
//              3. m_itemIndex: BE u32 (ItemCatalog::find(itemId)->index)
//              4. m_state: u8 (0 by default)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kHouseDataGroups = 1;

} // namespace

std::uint16_t quantize_house_position(float meters) {
    if (!std::isfinite(meters)) {
        return 0U;
    }
    const double scaled = std::round(static_cast<double>(meters) * 4.0);
    const double clamped = std::clamp(scaled, -32768.0, 32767.0);
    const auto q = static_cast<std::int16_t>(clamped);
    return static_cast<std::uint16_t>(q);
}

void write_compressed_quaternion(hub::Writer& writer, float x, float y, float z, float w) {
    constexpr float kStep = 0.0055459356F;
    constexpr float kLowest = 0.70710677F;

    std::array<float, 4> q{x, y, z, w};
    const float lenSq = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(lenSq) || lenSq < 1.0e-12F) {
        q = {0.0F, 0.0F, 0.0F, 1.0F};
    } else {
        const float inv = 1.0F / std::sqrt(lenSq);
        for (float& c : q) {
            c *= inv;
        }
    }

    std::size_t largest = 0;
    for (std::size_t i = 1; i < 4; ++i) {
        if (std::abs(q[i]) > std::abs(q[largest])) {
            largest = i;
        }
    }
    // Negate if the largest component is negative so sign bit 0 stays 0.
    if (q[largest] < 0.0F) {
        for (float& c : q) {
            c = -c;
        }
    }

    std::uint8_t header = static_cast<std::uint8_t>(largest << 5U);
    std::array<std::uint8_t, 3> bytes{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        if (i == largest) {
            continue;
        }
        if (std::abs(q[i]) < kStep * 0.5F) {
            header |= static_cast<std::uint8_t>(1U << (1U + i));
        } else {
            const long encoded = std::lround((q[i] + kLowest) / kStep);
            bytes[count++] = static_cast<std::uint8_t>(std::clamp(encoded, 0L, 255L));
        }
    }

    writer.u8(header);
    for (std::size_t i = 0; i < count; ++i) {
        writer.u8(bytes[i]);
    }
}

hub::Bytes encode_house_data_state(const world::Entity& entity, View, const world::WorldClock&) {
    StateWriter state(kHouseDataGroups);
    hub::Writer& items = state.field(0, 0);
    items.size(0U);
    items.u8(0U);
    items.size(static_cast<std::uint32_t>(entity.object.houseDataItems.size()));
    for (const world::HouseDataItemSnapshot& item : entity.object.houseDataItems) {
        items.u16(quantize_house_position(item.posX));
        items.u16(quantize_house_position(item.posY));
        items.u16(quantize_house_position(item.posZ));
        write_compressed_quaternion(items, item.rotX, item.rotY, item.rotZ, item.rotW);
        items.u32(item.itemIndex);
        items.u8(item.state);
    }
    return state.finish();
}

} // namespace soulwarden::backend::server::rep
