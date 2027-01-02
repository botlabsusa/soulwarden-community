#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace soulwarden::backend::world {

class World;

// Phase 21E: real LAN player-to-player trade (in-range, lock -> confirm, single atomic SQLite Batch swap).
inline constexpr float kTradeMaxRange = 15.0F;
inline constexpr std::size_t kTradeMaxOfferedItems = 12;

struct TradeOfferedItem {
    std::string instanceId;
    std::uint32_t quantity{0};
};

struct TradeSide {
    std::string characterId;
    std::uint64_t coin{0};
    std::vector<TradeOfferedItem> items;
    bool locked{false};
    bool confirmed{false};
};

struct TradeSession {
    std::uint64_t id{0};
    TradeSide a;
    TradeSide b;
};

enum class TradeError {
    none = 0,
    noSession,
    notOnline,
    selfTarget,
    blocked,
    alreadyInTrade,
    outOfRange,
    offerLocked,
    notLocked,
    insufficientCoin,
    walletCapExceeded,
    invalidItem,
    duplicateItem,
    boundItem,
    insufficientSpace,
    commitFailed,
};

struct TradeConfirmResult {
    TradeError error{TradeError::none};
    bool completed{false};
};

struct PendingGenericInvite {
    std::array<std::uint8_t, 16> inviteId{};
    std::uint32_t activityCrc{0};
    std::uint8_t forwardType{0};
    std::string inviterCharacterId;
    std::string targetCharacterId;
};

class P2PTradeManager {
public:
    explicit P2PTradeManager(World& world);

    // Phase 21E Generic Invite lifecycle (3404 / 3406 / 2454 + state 3408 slot 58).
    [[nodiscard]] TradeError create_generic_invite(const std::string& inviterCharacterId,
                                                   std::uint32_t activityCrc,
                                                   std::uint8_t forwardType,
                                                   std::string_view targetIdOrName);
    [[nodiscard]] TradeError reply_generic_invite(const std::string& characterId, bool accept);
    [[nodiscard]] bool cancel_generic_invite(const std::string& characterId);
    [[nodiscard]] std::optional<PendingGenericInvite> pending_invite_of(const std::string& characterId) const;

    [[nodiscard]] TradeError start_session(const std::string& initiatorCharacterId, std::string_view targetIdOrName);
    [[nodiscard]] TradeError update_coin(const std::string& characterId, std::uint64_t coin);
    [[nodiscard]] TradeError update_items(const std::string& characterId, const std::vector<TradeOfferedItem>& items);
    [[nodiscard]] TradeError lock_offer(const std::string& characterId);
    [[nodiscard]] TradeError cancel_lock(const std::string& characterId);
    [[nodiscard]] TradeConfirmResult confirm(const std::string& characterId);
    [[nodiscard]] bool cancel(const std::string& characterId, std::uint32_t reason = 0);
    void on_disconnect(const std::string& characterId);

    [[nodiscard]] std::optional<TradeSession> session_of(const std::string& characterId) const;
    [[nodiscard]] bool in_trade(const std::string& characterId) const;

private:
    TradeSession* find_session_mut(const std::string& characterId);
    TradeSide* side_of(TradeSession& session, const std::string& characterId);
    TradeSide* other_side(TradeSession& session, const std::string& characterId);
    [[nodiscard]] bool in_range(const std::string& charA, const std::string& charB) const;
    [[nodiscard]] TradeError validate_item_tradeable(const std::string& itemId, std::uint32_t flags) const;
    [[nodiscard]] TradeError commit_session(TradeSession& session);
    void close_session(std::uint64_t sessionId);
    void sync_generic_invite_state(const PendingGenericInvite& inv);
    void clear_generic_invite_state(const std::string& characterId);
    void sync_trade_state(const TradeSession& session);
    void clear_trade_state(const std::string& characterId);

    World& m_world;
    std::uint64_t m_nextSessionId{1};
    std::uint64_t m_nextInviteId{1};
    std::map<std::uint64_t, TradeSession> m_sessions;
    std::map<std::string, std::uint64_t> m_charToSession;
    std::map<std::uint64_t, PendingGenericInvite> m_invites;
    std::map<std::string, std::uint64_t> m_charToInvite;
};

} // namespace soulwarden::backend::world
