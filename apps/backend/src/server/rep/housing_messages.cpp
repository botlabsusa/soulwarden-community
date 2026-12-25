#include "server/rep/housing_messages.h"

#include <algorithm>

namespace soulwarden::backend::server::rep {

std::optional<HousingFacetHeader> read_housing_header(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    HousingFacetHeader out;
    out.target = reader.u64();
    out.entity = reader.u64();
    if (!reader.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<HousingPlotRequest> read_housing_plot_request(std::span<const std::uint8_t> body, bool hasExtraU64) {
    hub::Reader reader(body);
    HousingPlotRequest out;
    out.target = reader.u64();
    out.entity = reader.u64();
    const std::span<const std::uint8_t> guid = reader.raw(16);
    if (!reader.ok() || guid.size() != 16) {
        return std::nullopt;
    }
    std::copy(guid.begin(), guid.end(), out.plotGuid.begin());
    out.houseId = reader.u64();
    if (hasExtraU64) {
        out.extra = reader.u64();
    }
    if (!reader.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<PlaceHouseItemRequest> read_place_house_item_request(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    PlaceHouseItemRequest out;
    out.target = reader.u64();
    out.entity = reader.u64();
    out.bagSlot = reader.u32();
    out.posX = reader.f32();
    out.posY = reader.f32();
    out.posZ = reader.f32();
    out.rotX = reader.f32();
    out.rotY = reader.f32();
    out.rotZ = reader.f32();
    out.rotW = reader.f32();
    if (!reader.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<MoveHouseItemRequest> read_move_house_item_request(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    MoveHouseItemRequest out;
    out.target = reader.u64();
    out.entity = reader.u64();
    out.placedId = reader.u16();
    out.posX = reader.f32();
    out.posY = reader.f32();
    out.posZ = reader.f32();
    out.rotX = reader.f32();
    out.rotY = reader.f32();
    out.rotZ = reader.f32();
    out.rotW = reader.f32();
    if (!reader.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<RemoveHouseItemRequest> read_remove_house_item_request(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    RemoveHouseItemRequest out;
    out.target = reader.u64();
    out.entity = reader.u64();
    out.placedId = reader.u16();
    if (!reader.ok()) {
        return std::nullopt;
    }
    return out;
}

hub::Bytes receive_taxes_due_body(std::uint64_t target, std::uint64_t entity, std::uint32_t taxesDueCents) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    writer.u32(taxesDueCents);
    return writer.data();
}

hub::Bytes pay_tax_finished_body(std::uint64_t target, std::uint64_t entity, bool success) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    writer.u8(success ? 1 : 0);
    return writer.data();
}

hub::Bytes house_item_result_body(std::uint64_t target, std::uint64_t entity, std::uint8_t resultCode,
                                  std::uint16_t placedId) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    writer.u8(resultCode);
    writer.u16(placedId);
    return writer.data();
}

} // namespace soulwarden::backend::server::rep

