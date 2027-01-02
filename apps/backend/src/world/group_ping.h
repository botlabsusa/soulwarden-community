#pragma once

#include <array>
#include <cstdint>

namespace soulwarden::backend::world {

// Phase 21T-B. TODO: confirm solo display with client 22469132 before adding a solo ping group entity.
// Solo players currently get no group entity; their ping requests are ignored.
inline constexpr bool kEnableSoloPingGroupEntity = false;

inline constexpr std::uint8_t kPingTypeContextual = 0;
inline constexpr std::uint8_t kPingTypeMove = 2;
inline constexpr std::uint8_t kPingTypeMax = 14;

/** ReplicatedPingData. A count of 0 or a type of 0 cancels the ping in the client. */
struct PingData {
    std::uint8_t type{0};
    std::array<float, 3> position{};
    bool shout{false};
    std::uint8_t count{0};
    bool operator==(const PingData&) const = default;
};

struct LeaderPingData {
    PingData ping;
    std::uint8_t memberIndex{0xFF};
    bool operator==(const LeaderPingData&) const = default;
};

/** groupMemberPingTargetPosition. */
struct TargetPingData {
    std::uint64_t target{~std::uint64_t{0}};
    std::uint8_t count{0};
    bool operator==(const TargetPingData&) const = default;
};

/** Zero is reserved for a cancelled ping. */
inline std::uint8_t next_ping_count(std::uint8_t count) {
    return count == 255U ? std::uint8_t{1} : static_cast<std::uint8_t>(count + 1U);
}

} // namespace soulwarden::backend::world
