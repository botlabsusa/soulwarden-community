#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::world {

class World;

struct MailMessage {
    std::uint64_t mailId{0};
    std::string senderId;
    std::string senderName;
    std::string recipientId;
    std::string subject;
    std::string body;
    std::uint64_t coinCents{0};
    std::string itemId;
    std::uint32_t itemQuantity{0};
    std::optional<std::uint32_t> itemGearScore;
    bool systemMail{false};
    std::uint64_t sentAtEpoch{0};
    bool read{false};
    bool claimed{false};

    [[nodiscard]] bool has_attachment() const {
        return coinCents > 0 || (!itemId.empty() && itemQuantity > 0);
    }
};

struct MailActionResult {
    bool ok{false};
    std::string error;
    std::uint64_t mailId{0};
    std::uint64_t coinClaimed{0};
    std::uint32_t itemsClaimed{0};
    std::uint32_t claimedCount{0};
};

/**
 * Phase 21L: Offline Player-to-Player and System Mailbox backed by backend_metadata (schema 36).
 *
 * Client 22469132 has no native MailComponent; this provides persistent server-side offline
 * delivery for alts, LAN friends, and system rewards with atomic coin deduction on send and
 * idempotent Coin/Item attachment claiming via Inventory::grant.
 */
class MailManager {
public:
    explicit MailManager(World& world) : m_world(world) {}

    /** Phase 21O: tells an online recipient that mail arrived (plain server text, 293 channel 12). */
    void notify_arrival(const MailMessage& message);

    MailActionResult send_system(const std::string& recipientId,
                                 std::string_view senderName,
                                 std::string_view subject,
                                 std::string_view body,
                                 std::uint64_t coinCents = 0,
                                 std::string_view itemId = {},
                                 std::uint32_t itemQuantity = 0,
                                 std::optional<std::uint32_t> itemGearScore = {});

    MailActionResult send_player(const std::string& senderId,
                                 const std::string& recipientId,
                                 std::string_view subject,
                                 std::string_view body,
                                 std::uint64_t coinCents = 0,
                                 std::string_view itemId = {},
                                 std::uint32_t itemQuantity = 0,
                                 std::optional<std::uint32_t> itemGearScore = {});

    MailActionResult mark_read(const std::string& characterId, std::uint64_t mailId);
    MailActionResult claim(const std::string& characterId, std::uint64_t mailId);
    MailActionResult claim_all(const std::string& characterId);
    MailActionResult remove(const std::string& characterId, std::uint64_t mailId, bool force = false);

    [[nodiscard]] nlohmann::json snapshot_json(const std::string& characterId);

private:
    std::uint64_t next_mail_id();
    std::vector<MailMessage>& load_inbox(const std::string& characterId);
    void save_inbox(const std::string& characterId, const std::vector<MailMessage>& inbox);
    [[nodiscard]] std::string resolve_name(const std::string& characterId, std::string_view fallback);

    World& m_world;
    std::uint64_t m_nextId{0};
    std::unordered_map<std::string, std::vector<MailMessage>> m_inboxes;
};

} // namespace soulwarden::backend::world
