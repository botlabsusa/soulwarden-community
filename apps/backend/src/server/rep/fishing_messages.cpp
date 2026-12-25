#include "server/rep/fishing_messages.h"

namespace soulwarden::backend::server::rep {

std::optional<FishingFacetHeader> read_fishing_header(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    FishingFacetHeader out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) return std::nullopt;
    return out;
}

std::optional<ApplyBaitRequest> read_apply_bait_request(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    ApplyBaitRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.baitCrc = r.u32();
    if (!r.ok()) return std::nullopt;
    return out;
}

std::optional<FishingStateRequest> read_fishing_state_request(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    FishingStateRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.fishingState = r.u16();
    if (!r.ok()) return std::nullopt;
    return out;
}

hub::Bytes fishing_header_body(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

hub::Bytes apply_bait_body(std::uint64_t target, std::uint64_t entity, std::uint32_t baitCrc) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(baitCrc);
    return w.data();
}

hub::Bytes fishing_state_body(std::uint64_t target, std::uint64_t entity, std::uint16_t fishingState) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u16(fishingState);
    return w.data();
}

hub::Bytes bait_data_received_body(std::uint64_t target, std::uint64_t entity, std::uint32_t baitCrc) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(baitCrc);
    return w.data();
}

hub::Bytes bobber_position_body(const BobberPositionMessage& msg) {
    hub::Writer w;
    w.u64(msg.target);
    w.u64(msg.entity);
    w.f32(msg.bobberX);
    w.f32(msg.bobberY);
    w.f32(msg.bobberZ);
    w.u32(msg.waterTypeCrc);
    return w.data();
}

hub::Bytes fishing_catch_data_body(const FishingCatchDataMessage& msg) {
    hub::Writer w;
    w.u64(msg.target);
    w.u64(msg.entity);
    w.u32(msg.catchableIdCrc);
    w.u32(msg.behaviorIdCrc);
    w.u8(msg.flags);
    w.f32(msg.weightLbs);
    w.f32(msg.lengthIn);
    w.size(msg.extraCount);
    return w.data();
}

hub::Bytes notify_personal_best_body(std::uint64_t target, std::uint64_t entity, std::uint32_t fishIdCrc) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(fishIdCrc);
    return w.data();
}

std::optional<BobberPositionMessage> read_bobber_position_body(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    BobberPositionMessage out;
    out.target = r.u64();
    out.entity = r.u64();
    out.bobberX = r.f32();
    out.bobberY = r.f32();
    out.bobberZ = r.f32();
    out.waterTypeCrc = r.u32();
    if (!r.ok()) return std::nullopt;
    return out;
}

std::optional<FishingCatchDataMessage> read_fishing_catch_data_body(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    FishingCatchDataMessage out;
    out.target = r.u64();
    out.entity = r.u64();
    out.catchableIdCrc = r.u32();
    out.behaviorIdCrc = r.u32();
    out.flags = r.u8();
    out.weightLbs = r.f32();
    out.lengthIn = r.f32();
    out.extraCount = r.size();
    if (!r.ok()) return std::nullopt;
    return out;
}

} // namespace soulwarden::backend::server::rep
