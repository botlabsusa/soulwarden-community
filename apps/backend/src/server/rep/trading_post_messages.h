#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"
#include "world/item.h"

// Phase 20M: Native Trading Post window wire messages (client build 22469132).
// Authoritative spec: native-specs/trading-post.md.

namespace soulwarden::backend::server::rep {

/** Client -> server Trading Post message type indexes. */
inline constexpr std::uint32_t kTypeSearchContracts = 832;              // SearchContracts
inline constexpr std::uint32_t kTypeLookupContractsByParticipant = 2556; // LookupContractsByParticipant
inline constexpr std::uint32_t kTypeCreateContractRequest = 2972;       // CreateContractRequest
inline constexpr std::uint32_t kTypeCompleteContractRequest = 2212;     // CompleteContractRequest

/** Server -> client Trading Post message type indexes. */
inline constexpr std::uint32_t kTypeOnSearchContracts = 2538;             // OnSearchContracts
inline constexpr std::uint32_t kTypeOnLookupContractsByParticipant = 2278; // OnLookupContractsByParticipant
inline constexpr std::uint32_t kTypeOnCreateContract = 634;               // OnCreateContract
inline constexpr std::uint32_t kTypeOnCreateContractId = 1488;            // OnCreateContractId
inline constexpr std::uint32_t kTypeOnCancelContract = 2965;              // OnCancelContract
inline constexpr std::uint32_t kTypeOnContractActionFailed = 1298;        // OnContractActionFailed
inline constexpr std::uint32_t kTypeOnFullyCompleteContract = 2964;       // OnFullyCompleteContract
inline constexpr std::uint32_t kTypeOnPartiallyCompleteContract = 2451;   // OnPartiallyCompleteContract

/** Polymorphic contract class type indexes. */
inline constexpr std::uint32_t kClassBuyContract = 2957;
inline constexpr std::uint32_t kClassSellContract = 2991;

/** ContractType enum values. */
inline constexpr std::uint32_t kContractTypeBuy = 0;
inline constexpr std::uint32_t kContractTypeSell = 1;

/** ContractStatus enum values (Lua order: Unknown, Available, Unavailable, Accepted, Completed, Resolved). */
inline constexpr std::uint32_t kContractStatusUnknown = 0;
inline constexpr std::uint32_t kContractStatusAvailable = 1;
inline constexpr std::uint32_t kContractStatusCompleted = 4;
inline constexpr std::uint32_t kContractStatusResolved = 5;

/** ContractCompletionReason enum values (Lua order: None, Succeeded, Failed, Canceled, Expired). */
inline constexpr std::uint32_t kCompletionReasonNone = 0;
inline constexpr std::uint32_t kCompletionReasonSucceeded = 1;
inline constexpr std::uint32_t kCompletionReasonFailed = 2;
inline constexpr std::uint32_t kCompletionReasonCanceled = 3;
inline constexpr std::uint32_t kCompletionReasonExpired = 4;

/** Request 832 SearchContracts (minimum path: header + trailing 16-byte lookup id). */
struct SearchContractsRequest {
    ComponentCall call;
    std::array<std::uint8_t, 16> lookupId{};
};

/** Request 2556 LookupContractsByParticipant (minimum path: header + 16-byte lookup id). */
struct LookupContractsByParticipantRequest {
    ComponentCall call;
    std::array<std::uint8_t, 16> lookupId{};
};

/** Request 2972 CreateContractRequest (verified writer 0x2dacae0). */
struct CreateContractRequest {
    ComponentCall call;
    std::uint32_t contractType{0};
    std::uint64_t unitPriceCents{0};
    std::uint32_t quantity{0};
    std::uint32_t durationDays{0};
    std::uint32_t itemCrc{0};
    std::uint16_t gearScore{0};
    std::uint8_t rarityLevel{0};
    std::vector<std::uint32_t> perks;
    std::uint32_t perkCount{0};
    std::uint32_t gemPerkCount{0};
    world::InstanceId itemInstanceId{};
    std::array<std::uint8_t, 16> requestId{};
    std::uint32_t trailing{0};
};

/** Request 2212 CompleteContractRequest (flat completion block, verified 0x2da6c50). */
struct CompleteContractRequest {
    ComponentCall call;
    std::array<std::uint8_t, 16> contractId{};
    std::array<std::uint8_t, 16> requestId{};
    std::uint32_t contractType{0};
    std::uint32_t count{0};
    std::uint32_t reason{0};
    std::uint32_t itemCrc{0};
    std::uint32_t descriptorQuantity{0};
    std::uint16_t gearScore{0};
    std::vector<std::uint32_t> perks;
    std::uint32_t trailing{0};
};

/** Item descriptor (writer 0x5c74e20). */
struct WireItemDescriptor {
    std::uint32_t itemCrc{0};
    std::uint16_t gearScore{0};
    std::uint32_t quantity{0};
    std::vector<std::uint32_t> perks;
};

/** Wire SellContract payload (class 2991). */
struct WireSellContract {
    std::array<std::uint8_t, 16> contractId{};
    std::uint32_t version{1};
    std::uint32_t status{kContractStatusAvailable};
    std::uint64_t creationTime{0};
    std::uint64_t completionTime{0};
    std::uint64_t lastUpdateTime{0};
    std::uint64_t postingDuration{0};
    bool isLocalPlayerCreator{false};
    std::string itemCategory;
    std::string itemFamily;
    std::string itemGroup;
    std::string itemName;
    std::uint32_t gearScore{0};
    std::uint32_t tier{1};
    std::vector<std::uint32_t> perks;
    std::uint32_t rarityLevel{0};
    std::uint32_t requiredLevel{0};
    std::uint32_t gemPerkCount{0};
    std::uint64_t rootPlayerEntityId{0};
    std::uint64_t settlementId{12};
    std::uint64_t unitPriceCents{0};
    std::uint32_t quantity{0};
    WireItemDescriptor descriptor;
};

[[nodiscard]] std::optional<SearchContractsRequest> read_search_contracts_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<LookupContractsByParticipantRequest> read_lookup_by_participant_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<CreateContractRequest> read_create_contract_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<CompleteContractRequest> read_complete_contract_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes search_contracts_reply_body(std::uint64_t target, std::uint64_t entity,
                                                     const std::array<std::uint8_t, 16>& lookupId,
                                                     std::span<const WireSellContract> contracts);
[[nodiscard]] hub::Bytes lookup_by_participant_reply_body(std::uint64_t target, std::uint64_t entity,
                                                          const std::array<std::uint8_t, 16>& lookupId,
                                                          std::span<const WireSellContract> contracts);
[[nodiscard]] hub::Bytes create_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                                    const std::array<std::uint8_t, 16>& requestId,
                                                    const WireSellContract& contract);
[[nodiscard]] hub::Bytes create_contract_id_reply_body(std::uint64_t target, std::uint64_t entity,
                                                       const std::array<std::uint8_t, 16>& contractId);
[[nodiscard]] hub::Bytes cancel_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                                    const std::array<std::uint8_t, 16>& requestId,
                                                    const WireSellContract& contract);
[[nodiscard]] hub::Bytes complete_contract_reply_body(std::uint64_t target, std::uint64_t entity,
                                                      const std::array<std::uint8_t, 16>& requestId,
                                                      const WireSellContract& contract,
                                                      std::uint32_t completedQuantity);
[[nodiscard]] hub::Bytes contract_action_failed_body(std::uint64_t target, std::uint64_t entity,
                                                     const std::array<std::uint8_t, 16>& requestId,
                                                     std::uint32_t reason);

} // namespace soulwarden::backend::server::rep
