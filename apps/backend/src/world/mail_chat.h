#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace soulwarden::backend::world {

class World;

enum class MailChatKind {
    none,     // not a /mail command: the line is relayed as normal chat
    list,     // /mail
    read,     // /mail <id>
    claim,    // /mail claim <id>
    claimAll, // /mail claimall
    send,     // /mail send <name> <subject> | <body>
    remove,   // /mail delete <id>
    help,     // /mail help
    invalid,  // /mail with arguments that do not match a command
};

struct MailChatCommand {
    MailChatKind kind{MailChatKind::none};
    std::uint64_t mailId{0};
    std::string recipientName;
    std::string subject;
    std::string body;
    std::string error;
};

/** Phase 21O: true when a chat line is a /mail command ("/mail" or "/mail ...", any case). Such lines are never relayed. */
[[nodiscard]] bool is_mail_chat_command(std::string_view text);

/** Phase 21O: parses a /mail chat line. kind is none when the line is not a /mail command. */
[[nodiscard]] MailChatCommand parse_mail_chat(std::string_view text);

/** Phase 21O: runs a parsed /mail command for a character and returns the reply lines (not yet split). */
[[nodiscard]] std::vector<std::string> run_mail_chat(World& world, const std::string& characterId, const MailChatCommand& command);

/** Phase 21O: splits reply lines so each fits one chat line (at most limit bytes, never inside a UTF-8 sequence). */
[[nodiscard]] std::vector<std::string> split_mail_chat_lines(const std::vector<std::string>& lines, std::size_t limit = 300);

/** Phase 21O: the login notice lines for a character, empty when there is no unread mail. */
[[nodiscard]] std::vector<std::string> mail_login_notice(World& world, const std::string& characterId);

/** Phase 21O: the arrival notice for one new mail message. */
[[nodiscard]] std::string mail_arrival_notice(std::string_view senderName, std::string_view subject, std::uint64_t mailId);

} // namespace soulwarden::backend::world
