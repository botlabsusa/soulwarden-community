#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "server/hub/wire.h"

// Phase 5B: Mount wire RPCs (Roadmap 5.7: Mount messages 6268, 6271).
//
// NOTE: Build 22469132 live-client captures for 6268 / 6271 have not been recorded yet.
// Both messages use the standard New World component RPC header (target:u64, entity:u64)
// with an optional trailing action byte (0=dismount, 1=summon/toggle, 2=sprint/dash, 3=feed).
// On first live client receipt, RepSession logs the exact payload size and hex bytes so any
// additional client fields can be verified and mapped cleanly.

namespace soulwarden::backend::server::rep {

inline constexpr std::uint32_t kTypeMountRequest = 6268;
inline constexpr std::uint32_t kTypeMountAction = 6271;

enum class MountWireAction : std::uint8_t {
    dismount = 0,
    summon = 1,
    sprint = 2,
    feed = 3,
    toggle = 0xFF,
};

struct MountWireRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    MountWireAction action{MountWireAction::toggle};
    std::uint8_t extraArg{0};
    bool hasActionByte{false};
};

[[nodiscard]] std::optional<MountWireRequest> read_mount_request(std::span<const std::uint8_t> body, std::uint32_t type);
[[nodiscard]] hub::Bytes mount_request_body(std::uint64_t target, std::uint64_t entity, MountWireAction action, std::uint8_t extraArg = 0);

} // namespace soulwarden::backend::server::rep
