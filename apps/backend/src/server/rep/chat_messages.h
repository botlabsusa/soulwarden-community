#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Phase 20F-1: text chat.
//
// 1291 ChatComponentServerFacet_SendChatMessage (client to server), after the facet header (target u64, entity u64):
//   channel u32, body string (at most 320 bytes), recipient string (at most 16 bytes), item links (count, then 17 bytes each, at most 20).
// 293 ChatComponentClientFacet_ReceiveBatchedChatMessages (server to client), after the facet header:
//   count, then for each line: senderId string, senderName string, senderKind u8, recipientName string, channel u32,
//   body string, filteredBody string, 5 reserved bytes, item links, platform u32, platformId string, flag bool, trailer u8.

namespace soulwarden::backend::server::rep {

inline constexpr std::uint32_t kTypeSendChatMessage = 1291;
inline constexpr std::uint32_t kTypeReceiveBatchedChatMessages = 293;
inline constexpr std::uint32_t kTypeReceiveLocalizedSystemChatMessage = 1886;
inline constexpr std::uint32_t kChatChannelArea = 0;
inline constexpr std::uint32_t kChatChannelGlobal = 2;
inline constexpr std::uint32_t kChatChannelCompany = 3;
inline constexpr std::uint32_t kChatChannelGroup = 7;
inline constexpr std::uint32_t kChatChannelWhisper = 11;
inline constexpr std::uint32_t kChatChannelSystem = 12;
inline constexpr std::uint32_t kChatChannelRecruitment = 14;
inline constexpr std::uint32_t kChatChannelFaction = 17;

/** Live-test flippable: plain-text fallback templates for 1886 whisper errors (can be switched to @ui_* keys). */
inline constexpr const char* kWhisperErrorOfflinePrefix = "Player is offline or does not exist: ";
inline constexpr const char* kWhisperErrorBlockedPrefix = "Unable to whisper player: ";
inline constexpr std::size_t kChatBodyLimit = 320;
inline constexpr std::size_t kChatRecipientLimit = 16;
inline constexpr std::size_t kChatLinkLimit = 20;
inline constexpr std::size_t kChatLinkSize = 17;
inline constexpr std::uint8_t kChatSenderKind = 2;
inline constexpr std::uint8_t kChatTrailer = 3;
inline constexpr std::size_t kChatRateCount = 5;
inline constexpr std::chrono::seconds kChatRateWindow{5};
inline constexpr const char* kChatComponentName = "Social/b3fbca0b-358f-426c-9c8f-6d362e9b30de";

struct ChatSend {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t channel{0};
    std::string body;
    std::string recipient;
    std::vector<std::vector<std::uint8_t>> links;
};

[[nodiscard]] std::optional<ChatSend> read_chat_send(std::span<const std::uint8_t> body);

/** True for relayed non-whisper channels: Area (0), Global (2), Company (3), Group (7), Recruitment (14), Faction (17). */
[[nodiscard]] bool chat_channel_is_public(std::uint32_t channel);

[[nodiscard]] std::vector<std::uint8_t> write_chat_batch(std::uint64_t target, std::uint64_t entity, const std::string& senderId,
                                                        const std::string& senderName, std::uint32_t channel, const std::string& text,
                                                        const std::string& recipientName = {});

/** Phase 21A: 1886 ChatComponentClientFacet_ReceiveLocalizedSystemChatMessage (verified 0x3E5ED30 -> 0x7FC360 -> 0x7FC0C0). */
[[nodiscard]] std::vector<std::uint8_t> write_localized_system_chat(
    std::uint64_t target, std::uint64_t entity, const std::string& body, std::uint32_t channel = kChatChannelSystem,
    const std::string& senderName = {}, const std::string& recipientName = {},
    std::span<const std::pair<std::uint32_t, std::string>> params = {});

/** Sliding window: at most 5 relayed lines in 5 seconds, per session. */
class ChatRateLimit {
public:
    bool allow(std::chrono::steady_clock::time_point now);

private:
    std::deque<std::chrono::steady_clock::time_point> m_sent;
};

[[nodiscard]] std::vector<std::pair<std::uint32_t, const char*>> social_capture_types();
[[nodiscard]] bool social_capture_type(std::uint32_t type);

inline constexpr std::uintmax_t kSocialCaptureFileLimit = 2U * 1024U * 1024U;
inline constexpr std::size_t kSocialCapturePayloadLimit = 256;

/** Enables capture into an owner-only file. An empty path disables it. Disabled until the backend configures it. */
void configure_social_capture(const std::filesystem::path& file);
[[nodiscard]] bool social_capture_enabled_by_env();

/** Captures one unhandled message of a known social type. Whispers and other non-public chat are never captured. */
void capture_social_message(std::uint32_t type, std::span<const std::uint8_t> body);

} // namespace soulwarden::backend::server::rep
