#include "world/mail_chat.h"

#include <algorithm>
#include <cctype>
#include <charconv>

#include "state/store.h"
#include "world/mail.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Splits off the first whitespace-delimited word. rest gets the remainder, trimmed.
std::string_view next_word(std::string_view& rest) {
    rest = trim(rest);
    std::size_t end = 0;
    while (end < rest.size() && !std::isspace(static_cast<unsigned char>(rest[end]))) {
        ++end;
    }
    const std::string_view word = rest.substr(0, end);
    rest = trim(rest.substr(end));
    return word;
}

bool parse_id(std::string_view word, std::uint64_t& out) {
    if (word.empty() || word.size() > 20) {
        return false;
    }
    const auto result = std::from_chars(word.data(), word.data() + word.size(), out);
    return result.ec == std::errc() && result.ptr == word.data() + word.size() && out > 0;
}

std::string coin_text(std::uint64_t cents) {
    std::string frac = std::to_string(cents % 100);
    if (frac.size() < 2) {
        frac.insert(frac.begin(), '0');
    }
    return std::to_string(cents / 100) + "." + frac;
}

std::vector<std::string> help_lines() {
    return {
        "Mail commands:",
        "/mail - list your mail",
        "/mail <id> - read a message",
        "/mail claim <id> - take the attachments of a message",
        "/mail claimall - take every unclaimed attachment",
        "/mail send <name> <subject> | <body> - send mail to a character",
        "/mail delete <id> - delete a message (claim its attachments first)",
        "/mail help - show this list",
    };
}

std::string error_text(const std::string& error) {
    if (error == "mail_not_found") return "No mail with that id.";
    if (error == "unclaimed_attachment") return "That mail has unclaimed attachments. Claim them first.";
    if (error == "no_attachment") return "That mail has no attachments.";
    if (error == "already_claimed") return "The attachments of that mail were already claimed.";
    if (error == "grant_failed") return "The attachments could not be put in your bag.";
    if (error == "inbox_full") return "That mailbox is full.";
    if (error == "cannot_mail_self") return "You cannot send mail to yourself.";
    if (error == "mail_disabled") return "Mail is disabled on this server.";
    if (error == "not_enough_coin") return "You do not have enough coin.";
    if (error == "unknown_recipient") return "No character with that name.";
    if (error == "invalid_arguments") return "That mail command is not valid.";
    return "Mail error: " + error + ".";
}

} // namespace

bool is_mail_chat_command(std::string_view text) {
    text = trim(text);
    if (text.size() < 5 || lower(text.substr(0, 5)) != "/mail") {
        return false;
    }
    return text.size() == 5 || std::isspace(static_cast<unsigned char>(text[5]));
}

MailChatCommand parse_mail_chat(std::string_view text) {
    MailChatCommand cmd;
    if (!is_mail_chat_command(text)) {
        return cmd;
    }
    std::string_view rest = trim(text).substr(5);
    const std::string_view verb = next_word(rest);
    if (verb.empty()) {
        cmd.kind = MailChatKind::list;
        return cmd;
    }
    const std::string v = lower(verb);
    if (v == "help") {
        cmd.kind = rest.empty() ? MailChatKind::help : MailChatKind::invalid;
        cmd.error = "Usage: /mail help";
        return cmd;
    }
    if (v == "claimall") {
        cmd.kind = rest.empty() ? MailChatKind::claimAll : MailChatKind::invalid;
        cmd.error = "Usage: /mail claimall";
        return cmd;
    }
    if (v == "claim") {
        if (lower(rest) == "all") {
            cmd.kind = MailChatKind::claimAll;
            return cmd;
        }
        cmd.kind = parse_id(rest, cmd.mailId) ? MailChatKind::claim : MailChatKind::invalid;
        cmd.error = "Usage: /mail claim <id>";
        return cmd;
    }
    if (v == "delete") {
        cmd.kind = parse_id(rest, cmd.mailId) ? MailChatKind::remove : MailChatKind::invalid;
        cmd.error = "Usage: /mail delete <id>";
        return cmd;
    }
    if (v == "send") {
        cmd.kind = MailChatKind::invalid;
        cmd.error = "Usage: /mail send <name> <subject> | <body>";
        const std::string_view name = next_word(rest);
        if (name.empty() || rest.empty()) {
            return cmd;
        }
        cmd.recipientName = std::string(name);
        const std::size_t bar = rest.find('|');
        if (bar == std::string_view::npos) {
            cmd.subject = std::string(trim(rest));
        } else {
            cmd.subject = std::string(trim(rest.substr(0, bar)));
            cmd.body = std::string(trim(rest.substr(bar + 1)));
        }
        if (cmd.subject.empty()) {
            cmd.error = "Mail needs a subject. Usage: /mail send <name> <subject> | <body>";
            return cmd;
        }
        cmd.kind = MailChatKind::send;
        return cmd;
    }
    if (parse_id(verb, cmd.mailId) && rest.empty()) {
        cmd.kind = MailChatKind::read;
        return cmd;
    }
    cmd.kind = MailChatKind::invalid;
    cmd.error = "Unknown mail command. Type /mail help.";
    return cmd;
}

std::vector<std::string> run_mail_chat(World& world, const std::string& characterId, const MailChatCommand& command) {
    MailManager& mail = world.mail();
    switch (command.kind) {
    case MailChatKind::none:
        return {};
    case MailChatKind::help:
        return help_lines();
    case MailChatKind::invalid: {
        std::vector<std::string> out{command.error.empty() ? std::string("Unknown mail command.") : command.error};
        return out;
    }
    case MailChatKind::list: {
        const nlohmann::json snap = mail.snapshot_json(characterId);
        const auto& messages = snap.at("messages");
        if (messages.empty()) {
            return {"Your mailbox is empty. Type /mail help for commands."};
        }
        std::vector<std::string> out;
        out.push_back("Mail: " + std::to_string(messages.size()) + " message(s), "
                      + std::to_string(snap.at("unreadCount").get<int>()) + " unread, "
                      + std::to_string(snap.at("unclaimedCount").get<int>()) + " with unclaimed attachments.");
        for (const auto& m : messages) {
            std::string line = "#" + std::to_string(m.at("mailId").get<std::uint64_t>());
            line += m.at("read").get<bool>() ? " [read]" : " [unread]";
            line += " from " + m.at("senderName").get<std::string>() + ": " + m.at("subject").get<std::string>();
            if (m.at("hasAttachment").get<bool>() && !m.at("claimed").get<bool>()) {
                line += " [attachment]";
            }
            out.push_back(std::move(line));
        }
        out.push_back("Type /mail <id> to read a message, /mail help for commands.");
        return out;
    }
    case MailChatKind::read: {
        const auto marked = mail.mark_read(characterId, command.mailId);
        if (!marked.ok) {
            return {error_text(marked.error)};
        }
        // mark_read saved the inbox; reload through the snapshot to format the message.
        const nlohmann::json snap = mail.snapshot_json(characterId);
        for (const auto& m : snap.at("messages")) {
            if (m.at("mailId").get<std::uint64_t>() != command.mailId) {
                continue;
            }
            std::vector<std::string> out;
            out.push_back("Mail #" + std::to_string(command.mailId) + " from " + m.at("senderName").get<std::string>());
            out.push_back("Subject: " + m.at("subject").get<std::string>());
            const std::string body = m.at("body").get<std::string>();
            std::string_view rest(body);
            while (!rest.empty()) {
                const std::size_t nl = rest.find('\n');
                out.push_back(std::string(rest.substr(0, nl)));
                if (nl == std::string_view::npos) {
                    break;
                }
                rest = rest.substr(nl + 1);
            }
            if (m.at("hasAttachment").get<bool>()) {
                std::string att = "Attachments: ";
                const std::uint64_t coin = m.at("coinCents").get<std::uint64_t>();
                const std::string item = m.at("itemId").get<std::string>();
                const std::uint32_t qty = m.at("itemQuantity").get<std::uint32_t>();
                if (coin > 0) {
                    att += coin_text(coin) + " coin";
                }
                if (!item.empty() && qty > 0) {
                    if (coin > 0) att += ", ";
                    att += std::to_string(qty) + " x " + item;
                }
                att += m.at("claimed").get<bool>() ? " (claimed)" : " (unclaimed, /mail claim " + std::to_string(command.mailId) + ")";
                out.push_back(std::move(att));
            }
            return out;
        }
        return {"No mail with that id."};
    }
    case MailChatKind::claim: {
        const auto res = mail.claim(characterId, command.mailId);
        if (!res.ok) {
            return {error_text(res.error)};
        }
        std::string line = "Claimed the attachments of mail #" + std::to_string(command.mailId) + ": ";
        bool any = false;
        if (res.coinClaimed > 0) {
            line += coin_text(res.coinClaimed) + " coin";
            any = true;
        }
        if (res.itemsClaimed > 0) {
            if (any) line += ", ";
            line += std::to_string(res.itemsClaimed) + " item(s)";
        }
        line += ".";
        return {line};
    }
    case MailChatKind::claimAll: {
        const auto res = mail.claim_all(characterId);
        if (!res.ok) {
            return {error_text(res.error)};
        }
        if (res.claimedCount == 0) {
            return {"No attachments to claim."};
        }
        std::string line = "Claimed attachments from " + std::to_string(res.claimedCount) + " message(s)";
        if (res.coinClaimed > 0) {
            line += ": " + coin_text(res.coinClaimed) + " coin";
        }
        if (res.itemsClaimed > 0) {
            line += (res.coinClaimed > 0 ? ", " : ": ") + std::to_string(res.itemsClaimed) + " item(s)";
        }
        return {line + "."};
    }
    case MailChatKind::remove: {
        const auto res = mail.remove(characterId, command.mailId, false);
        if (!res.ok) {
            return {error_text(res.error)};
        }
        return {"Deleted mail #" + std::to_string(command.mailId) + "."};
    }
    case MailChatKind::send: {
        const auto recipient = world.store().find_character_id_by_name(command.recipientName);
        if (!recipient) {
            return {"No character named " + command.recipientName + "."};
        }
        const auto res = mail.send_player(characterId, *recipient, command.subject, command.body);
        if (!res.ok) {
            return {error_text(res.error)};
        }
        return {"Mail #" + std::to_string(res.mailId) + " sent to " + command.recipientName + "."};
    }
    }
    return {};
}

std::vector<std::string> split_mail_chat_lines(const std::vector<std::string>& lines, std::size_t limit) {
    std::vector<std::string> out;
    if (limit == 0) {
        limit = 1;
    }
    for (const std::string& line : lines) {
        std::string_view rest(line);
        if (rest.empty()) {
            out.emplace_back();
            continue;
        }
        while (rest.size() > limit) {
            std::size_t cut = limit;
            // Prefer a space at or before the limit.
            std::size_t space = rest.rfind(' ', cut);
            if (space != std::string_view::npos && space > 0 && space >= limit / 2) {
                cut = space;
            } else {
                while (cut > 0 && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80) {
                    --cut;
                }
                if (cut == 0) {
                    cut = limit;
                }
            }
            out.emplace_back(rest.substr(0, cut));
            rest = rest.substr(cut);
            while (!rest.empty() && rest.front() == ' ') {
                rest.remove_prefix(1);
            }
        }
        if (!rest.empty()) {
            out.emplace_back(rest);
        }
    }
    return out;
}

std::vector<std::string> mail_login_notice(World& world, const std::string& characterId) {
    const nlohmann::json snap = world.mail().snapshot_json(characterId);
    const int unread = snap.at("unreadCount").get<int>();
    const int unclaimed = snap.at("unclaimedCount").get<int>();
    if (unread <= 0 && unclaimed <= 0) {
        return {};
    }
    std::string line = "You have " + std::to_string(unread) + " unread mail message(s)";
    if (unclaimed > 0) {
        line += " and " + std::to_string(unclaimed) + " with unclaimed attachments";
    }
    line += ". Type /mail to read your mail.";
    return {line};
}

std::string mail_arrival_notice(std::string_view senderName, std::string_view subject, std::uint64_t mailId) {
    return "New mail #" + std::to_string(mailId) + " from " + std::string(senderName) + ": " + std::string(subject)
           + ". Type /mail " + std::to_string(mailId) + " to read it.";
}

} // namespace soulwarden::backend::world
