#include "server/rep/trading_post_messages.h"

#include <algorithm>

namespace soulwarden::backend::server::rep {
namespace {

constexpr std::uint32_t kMaxWirePerks = 32;

void write_item_descriptor(hub::Writer& w, const WireItemDescriptor& d) {
    // Verified writer 0x5c74e20 (12 fields).
    w.u32(d.itemCrc);
    w.u16(d.gearScore);
    w.u32(d.quantity);
    w.u8(0); // bool +0x0c
    w.u32(0xFFFFFFFFU); // +0x50
    w.u32(0x33U);       // +0x54
    w.u8(0);            // bool +0x0b
    w.u8(0);            // bool +0x09
    w.size(static_cast<std::uint32_t>(d.perks.size()));
    for (std::uint32_t p : d.perks) {
        w.u32(p);
    }
    w.size(0); // u32 list +0x80
    w.u8(0);   // bool +0x0a
    w.size(0); // u32 list +0x38
}

void write_sell_contract_polymorphic(hub::Writer& w, const WireSellContract& c) {
    // Polymorphic entry: present=1, class prefix=2991 (SellContract).
    w.u8(1);
    w.size(kClassSellContract);

    // ContractBase (writer 0x2d8a070 + continuation 0x2d65500).
    w.raw(c.contractId);
    w.u32(c.version);
    w.u32(c.status);
    w.u64(c.creationTime);
    w.u64(c.completionTime);
    w.u64(c.lastUpdateTime);
    w.u64(c.postingDuration);

    // m_visibilityCriteria (16 bytes + u32).
    w.zeros(16);
    w.u32(0);

    // m_isLocalPlayerCreator.
    w.u8(c.isLocalPlayerCreator ? 1U : 0U);

    // m_participantEventsMap (empty map: count 0).
    w.size(0);

    // m_itemData (writer 0x2dd8320, 12 fields).
    w.string(c.itemCategory);
    w.string(c.itemFamily);
    w.string(c.itemGroup);
    w.string(c.itemName);
    w.u32(c.gearScore);
    w.u32(c.tier);
    w.size(static_cast<std::uint32_t>(c.perks.size()));
    for (std::uint32_t p : c.perks) {
        w.u32(p);
    }
    w.size(0); // m_perkAttributes
    w.u32(c.rarityLevel);
    w.u32(c.requiredLevel);
    w.u32(static_cast<std::uint32_t>(c.perks.size())); // m_perkCount
    w.u32(c.gemPerkCount);

    // Six component entity ids (+0x270..+0x298).
    w.u64(c.rootPlayerEntityId);
    w.u64(0);
    w.u64(0);
    w.u64(0);
    w.u64(0);
    w.u64(0);

    // m_invalidParticipant (16 bytes + u32).
    w.zeros(16);
    w.u32(0);

    // m_invalidParticipantEvent (string, four u32, empty item descriptor).
    w.string("");
    w.u32(0);
    w.u32(0);
    w.u32(0);
    w.u32(0);
    write_item_descriptor(w, WireItemDescriptor{});

    // m_invalidReason.
    w.u32(0);

    // SellContract tail: 16 bytes (settlement u64 + reserved u64), unitPrice u64, openQty u32, item descriptor.
    w.u64(c.settlementId);
    w.u64(0);
    w.u64(c.unitPriceCents);
    w.u32(c.quantity);
    write_item_descriptor(w, c.descriptor);
}

} // namespace

std::optional<SearchContractsRequest> read_search_contracts_request(std::span<const std::uint8_t> body) {
    if (body.size() < 32) {
        return std::nullopt;
    }
    hub::Reader r(body);
    SearchContractsRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    // Minimum path: echo the trailing 16-byte lookup id (+0x30 written after the query block).
    const auto tail = body.subspan(body.size() - 16, 16);
    std::copy(tail.begin(), tail.end(), req.lookupId.begin());
    return req;
}

std::optional<LookupContractsByParticipantRequest> read_lookup_by_participant_request(std::span<const std::uint8_t> body) {
    if (body.size() < 32) {
        return std::nullopt;
    }
    hub::Reader r(body);
    LookupContractsByParticipantRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    const auto id = r.raw(16);
    if (!r.ok()) {
        return std::nullopt;
    }
    std::copy(id.begin(), id.end(), req.lookupId.begin());
    return req;
}

std::optional<CreateContractRequest> read_create_contract_request(std::span<const std::uint8_t> body) {
    // Header (16) + named fields (at least 4+8+4+4+4+2+1+1+12 = 40) + tail (16+16+4 = 36) = 92 bytes min.
    if (body.size() < 92) {
        return std::nullopt;
    }
    hub::Reader r(body);
    CreateContractRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    req.contractType = r.u32();
    req.unitPriceCents = r.u64();
    req.quantity = r.u32();
    req.durationDays = r.u32();
    req.itemCrc = r.u32();
    req.gearScore = r.u16();
    req.rarityLevel = r.u8();
    const std::uint32_t perkLen = r.size();
    if (!r.ok() || perkLen > kMaxWirePerks) {
        return std::nullopt;
    }
    req.perks.reserve(perkLen);
    for (std::uint32_t i = 0; i < perkLen; ++i) {
        req.perks.push_back(r.u32());
    }
    req.perkCount = r.u32();
    req.gemPerkCount = r.u32();
    (void)r.u32(); // unnamed step 11 at params+0x68
    // Steps 12..13 are two unnamed byte blocks; read steps 14..16 (itemInstanceId:16, requestId:16, trailing:u32) from the final 36 bytes.
    if (!r.ok() || r.position() + 36 > body.size()) {
        return std::nullopt;
    }
    hub::Reader tail(body.subspan(body.size() - 36, 36));
    const auto inst = tail.raw(16);
    const auto reqId = tail.raw(16);
    req.trailing = tail.u32();
    if (!tail.ok()) {
        return std::nullopt;
    }
    std::copy(inst.begin(), inst.end(), req.itemInstanceId.begin());
    std::copy(reqId.begin(), reqId.end(), req.requestId.begin());
    return req;
}

std::optional<CompleteContractRequest> read_complete_contract_request(std::span<const std::uint8_t> body) {
    // Header (16) + contractId (16) + requestId (16) + type/count/reason/crc/qty (20) + gs (2) + perks size (1+) + trailing (4) >= 75.
    if (body.size() < 75) {
        return std::nullopt;
    }
    hub::Reader r(body);
    CompleteContractRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    const auto cid = r.raw(16);
    const auto rid = r.raw(16);
    if (!r.ok()) {
        return std::nullopt;
    }
    std::copy(cid.begin(), cid.end(), req.contractId.begin());
    std::copy(rid.begin(), rid.end(), req.requestId.begin());
    req.contractType = r.u32();
    req.count = r.u32();
    req.reason = r.u32();
    req.itemCrc = r.u32();
    req.descriptorQuantity = r.u32();
    req.gearScore = r.u16();
    const std::uint32_t perkLen = r.size();
    if (!r.ok() || perkLen > kMaxWirePerks) {
        return std::nullopt;
    }
    req.perks.reserve(perkLen);
    for (std::uint32_t i = 0; i < perkLen; ++i) {
        req.perks.push_back(r.u32());
    }
    req.trailing = r.u32();
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return req;
}

hub::Bytes search_contracts_reply_body(std::uint64_t target, std::uint64_t entity,
                                       const std::array<std::uint8_t, 16>& lookupId,
                                       std::span<const WireSellContract> contracts) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(lookupId);
    w.size(static_cast<std::uint32_t>(contracts.size()));
    for (const WireSellContract& c : contracts) {
        write_sell_contract_polymorphic(w, c);
    }
    w.string(""); // next-page token
    w.u32(static_cast<std::uint32_t>(contracts.size()));
    w.u64(0);
    w.u8(0);
    return w.data();
}

hub::Bytes lookup_by_participant_reply_body(std::uint64_t target, std::uint64_t entity,
                                            const std::array<std::uint8_t, 16>& lookupId,
                                            std::span<const WireSellContract> contracts) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(lookupId);
    w.size(static_cast<std::uint32_t>(contracts.size()));
    for (const WireSellContract& c : contracts) {
        write_sell_contract_polymorphic(w, c);
    }
    w.string("");
    w.u32(static_cast<std::uint32_t>(contracts.size()));
    return w.data();
}

hub::Bytes create_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                      const std::array<std::uint8_t, 16>& requestId,
                                      const WireSellContract& contract) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    write_sell_contract_polymorphic(w, contract);
    return w.data();
}

hub::Bytes create_contract_id_reply_body(std::uint64_t target, std::uint64_t entity,
                                         const std::array<std::uint8_t, 16>& contractId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(contractId);
    return w.data();
}

hub::Bytes cancel_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                      const std::array<std::uint8_t, 16>& requestId,
                                      const WireSellContract& contract) {
    // 2965 uses the exact same marshal (0x2d9c3c0) as 634.
    return create_contract_reply_body(target, entity, requestId, contract);
}

hub::Bytes complete_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                        const std::array<std::uint8_t, 16>& requestId,
                                        const WireSellContract& contract,
                                        std::uint32_t completedQuantity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    write_sell_contract_polymorphic(w, contract);
    w.u32(completedQuantity);
    return w.data();
}

hub::Bytes contract_action_failed_body(std::uint64_t target, std::uint64_t entity,
                                       const std::array<std::uint8_t, 16>& requestId,
                                       std::uint32_t reason) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.u32(reason);
    return w.data();
}

} // namespace soulwarden::backend::server::rep
