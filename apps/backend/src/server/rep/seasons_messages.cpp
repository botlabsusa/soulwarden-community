#include "server/rep/seasons_messages.h"

namespace soulwarden::backend::server::rep {

std::optional<RedeemSeasonsRewardRequest> read_redeem_seasons_reward_request(std::span<const std::uint8_t> body) {
    // Wire layout (0x3274810): target:u64, entity:u64, seasonCrc:u32 BE (+0x24), rewardCrc:u32 BE (+0x20).
    if (body.size() != 24) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    RedeemSeasonsRewardRequest req;
    req.call.target = rd.u64();
    req.call.entity = rd.u64();
    req.seasonCrc = rd.u32();
    req.rewardCrc = rd.u32();
    if (!rd.ok() || rd.left() != 0) {
        return std::nullopt;
    }
    return req;
}

std::optional<ActivitiesStampSquareRequest> read_activities_stamp_square_request(std::span<const std::uint8_t> body) {
    // Wire layout (0x3D72E40): target:u64, entity:u64, taskCrc:u32 BE (+4), taskIndex:u8 (+3, <=0x7F),
    // col:u8 (+2, <=3), row:u8 (+1, <=3), useWildStamp:bool (+0).
    if (body.size() != 24) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    ActivitiesStampSquareRequest req;
    req.call.target = rd.u64();
    req.call.entity = rd.u64();
    req.taskCrc = rd.u32();
    req.taskIndex = rd.u8();
    req.col = rd.u8();
    req.row = rd.u8();
    const std::uint8_t wild = rd.u8();
    if (!rd.ok() || rd.left() != 0 || req.taskIndex > 0x7FU || req.col > 3U || req.row > 3U || wild > 1U) {
        return std::nullopt;
    }
    req.useWildStamp = wild != 0U;
    return req;
}

std::optional<ComponentCall> read_seasons_header_only(std::span<const std::uint8_t> body) {
    // Wire layout (0x259E1E0): target:u64, entity:u64.
    if (body.size() != 16) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    ComponentCall call;
    call.target = rd.u64();
    call.entity = rd.u64();
    if (!rd.ok() || rd.left() != 0) {
        return std::nullopt;
    }
    return call;
}

hub::Bytes write_redeem_seasons_reward_response(std::uint64_t target, std::uint64_t entity,
                                                std::uint32_t seasonCrc, std::uint32_t rewardCrc,
                                                std::uint32_t result) {
    // Wire layout (0x3D94380): target:u64, entity:u64, seasonCrc:u32 BE (+0x28), rewardCrc:u32 BE (+0x24), result:u32 BE (+0x20).
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(seasonCrc);
    w.u32(rewardCrc);
    w.u32(result);
    return w.data();
}

hub::Bytes write_activities_result_response(std::uint64_t target, std::uint64_t entity, std::uint32_t result) {
    // Wire layout (0x26D52A0): target:u64, entity:u64, result:u32 BE (+0x20).
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(result);
    return w.data();
}

} // namespace soulwarden::backend::server::rep
