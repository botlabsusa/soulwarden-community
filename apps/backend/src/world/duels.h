#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "world/entity.h"
#include "world/world_clock.h"

namespace soulwarden::backend::world {

class World;

// Phase 21T-C: no replicated duel component or duel-specific generic invite was confirmed in client 22469132.
// Duels are server-side and announced through chat; nothing below sends unconfirmed client state.
inline constexpr bool kEnableDuelClientReplication = false;

inline constexpr auto kDuelRequestTime = std::chrono::seconds(30);
inline constexpr auto kDuelCountdown = std::chrono::seconds(5);
inline constexpr auto kDuelDuration = std::chrono::minutes(3);
inline constexpr float kDuelRadius = 50.0F;

struct DuelRequest {
    std::string from;
    std::string to;
    std::string fromName;
    std::string toName;
    WorldClock::time_point expires{};
};

struct DuelPlayer {
    std::string characterId;
    std::string name;
    EntityId entity{0};
};

struct Duel {
    std::uint64_t id{0};
    std::array<DuelPlayer, 2> players{};
    state::WorldPosition center{};
    SpaceId space{0};
    WorldClock::time_point startsAt{};
    WorldClock::time_point endsAt{};
    bool active{false};
    int countdownLeft{5};
};

/** True for "/duel" or "/duel ..." in any case. Such chat lines are never relayed. */
[[nodiscard]] bool is_duel_chat_command(std::string_view text);

/** Phase 21T-C: opt-in duels between two players. In memory only; world thread only. */
class Duels {
public:
    explicit Duels(World& world) : m_world(world) {}

    void command(const std::string& characterId, std::string_view text);
    void tick();
    void on_disconnect(const Entity& entity);
    /** The loser would have reached 0 HP: ends the duel, the other player wins. */
    void defeated(const Entity& loser);

    [[nodiscard]] const std::vector<DuelRequest>& requests() const { return m_requests; }
    [[nodiscard]] const std::vector<Duel>& active() const { return m_duels; }

private:
    [[nodiscard]] Entity* online(const std::string& characterId);
    [[nodiscard]] Entity* player(const DuelPlayer& p);
    [[nodiscard]] bool in_duel(const std::string& characterId) const;
    [[nodiscard]] std::string unavailable(const Entity& a, const Entity& b) const;
    void notice(const std::string& characterId, const std::string& text);
    void request(Entity& from, const std::string& name);
    void reply(Entity& who, const std::string& name, bool accept);
    void cancel(Entity& who);
    /** Ends duel index. winner is 0 or 1; -1 means no winner. */
    void end(std::size_t index, int winner, const std::string& reason);
    [[nodiscard]] bool outside(const Duel& duel, const Entity& e) const;

    World& m_world;
    std::uint64_t m_nextId{1};
    std::vector<DuelRequest> m_requests;
    std::vector<Duel> m_duels;
};

} // namespace soulwarden::backend::world
