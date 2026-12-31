#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"

// Phase 20F-2: native titles wire messages (client build 22469132).
// Authoritative spec: native-specs/titles.md.

namespace soulwarden::backend::server::rep {

/** Client -> server title messages (SocialComponentServerFacet). */
inline constexpr std::uint32_t kTypeRequestSetTitle = 2474;              // SocialComponentServerFacet_RequestSetTitle
inline constexpr std::uint32_t kTypeLegacyRequestSetTitle = 1600;        // RequestReportPlayer in 22469132; 20-byte fallback only
inline constexpr std::uint32_t kTypeSendAvailableTitlesToClient = 4143;  // SocialComponentServerFacet_SendAvailableTitlesToClient
inline constexpr std::uint32_t kTypeClearNewTitles = 4144;               // SocialComponentServerFacet_ClearNewTitles

/** Server -> client title messages (SocialComponentClientFacet). */
inline constexpr std::uint32_t kTypeOnTitleUnlock = 4146;                // SocialComponentClientFacet_OnTitleUnlock
inline constexpr std::uint32_t kTypeReceiveAvailableTitles = 4147;       // SocialComponentClientFacet_ReceiveAvailableTitles

inline constexpr const char* kSocialComponentName = "Social/9d7614d2-ef0c-479f-aa39-a8e44338cc86";
inline constexpr std::size_t kTitleHeaderBytes = 16;
inline constexpr std::size_t kSetTitlePayloadBytes = 20;

/**
 * Live-test flippable: 4147 unmarshal (0x3eaf1c0) reads the u32 list at +0x40 first on the wire,
 * then the u32 list at +0x20 second. True writes the "new" titles list first (+0x40) and the
 * available titles list second (+0x20); flip to false if the live client swaps them.
 */
inline constexpr bool kTitles4147NewListFirst = true;

struct SetTitleRequest {
    ComponentCall call;
    std::uint32_t titleCrc{0};
};

[[nodiscard]] std::optional<ComponentCall> read_title_header_only(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<SetTitleRequest> read_set_title_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes write_title_unlock(std::uint64_t target, std::uint64_t entity, std::uint32_t titleCrc);
[[nodiscard]] hub::Bytes write_available_titles(std::uint64_t target, std::uint64_t entity,
                                                std::span<const std::uint32_t> available,
                                                std::span<const std::uint32_t> newTitles);

} // namespace soulwarden::backend::server::rep
