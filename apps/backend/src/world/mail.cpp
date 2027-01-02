#include "world/mail.h"

#include <algorithm>
#include <chrono>

#include "state/store.h"
#include "world/entity.h"
#include "world/inventory.h"
#include "world/mail_chat.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

constexpr const char* kNextIdKey = "mail.v1.next_id";
constexpr std::size_t kMaxInboxMessages = 200;

std::uint64_t now_epoch() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string inbox_key(const std::string& characterId) {
    return "mail.char." + characterId;
}

nlohmann::json mail_to_json(const MailMessage& m) {
    nlohmann::json j = {
        {"mailId", m.mailId},
        {"senderId", m.senderId},
        {"senderName", m.senderName},
        {"recipientId", m.recipientId},
        {"subject", m.subject},
        {"body", m.body},
        {"coinCents", m.coinCents},
        {"itemId", m.itemId},
        {"itemQuantity", m.itemQuantity},
        {"systemMail", m.systemMail},
        {"sentAtEpoch", m.sentAtEpoch},
        {"read", m.read},
        {"claimed", m.claimed},
        {"hasAttachment", m.has_attachment()},
    };
    if (m.itemGearScore.has_value()) {
        j["itemGearScore"] = *m.itemGearScore;
    }
    return j;
}

} // namespace

void MailManager::notify_arrival(const MailMessage& message) {
    SessionSink* sink = m_world.sink_for_character(message.recipientId);
    if (sink == nullptr) {
        return;
    }
    const std::vector<std::string> lines =
        split_mail_chat_lines({mail_arrival_notice(message.senderName, message.subject, message.mailId)});
    for (const std::string& line : lines) {
        sink->system_chat_line(line);
    }
}

std::uint64_t MailManager::next_mail_id() {
    if (m_nextId == 0) {
        if (const auto raw = m_world.store().get_metadata(kNextIdKey); raw && !raw->empty()) {
            try {
                m_nextId = std::stoull(*raw);
            } catch (...) {
                m_nextId = 0;
            }
        }
    }
    m_nextId += 1;
    (void)m_world.store().set_metadata(kNextIdKey, std::to_string(m_nextId));
    return m_nextId;
}

std::vector<MailMessage>& MailManager::load_inbox(const std::string& characterId) {
    if (auto it = m_inboxes.find(characterId); it != m_inboxes.end()) {
        return it->second;
    }
    std::vector<MailMessage> msgs;
    if (const auto raw = m_world.store().get_metadata(inbox_key(characterId)); raw && !raw->empty()) {
        try {
            const nlohmann::json j = nlohmann::json::parse(*raw);
            if (j.is_array()) {
                for (const auto& row : j) {
                    if (!row.is_object()) {
                        continue;
                    }
                    MailMessage m;
                    m.mailId = row.value("mailId", std::uint64_t{0});
                    m.senderId = row.value("senderId", std::string{});
                    m.senderName = row.value("senderName", std::string{});
                    m.recipientId = row.value("recipientId", characterId);
                    m.subject = row.value("subject", std::string{});
                    m.body = row.value("body", std::string{});
                    m.coinCents = row.value("coinCents", std::uint64_t{0});
                    m.itemId = row.value("itemId", std::string{});
                    m.itemQuantity = row.value("itemQuantity", 0U);
                    if (row.contains("itemGearScore") && row["itemGearScore"].is_number_unsigned()) {
                        m.itemGearScore = row["itemGearScore"].get<std::uint32_t>();
                    }
                    m.systemMail = row.value("systemMail", false);
                    m.sentAtEpoch = row.value("sentAtEpoch", std::uint64_t{0});
                    m.read = row.value("read", false);
                    m.claimed = row.value("claimed", false);
                    if (m.mailId > 0) {
                        msgs.push_back(std::move(m));
                    }
                }
            }
        } catch (...) {
            // Fall back to empty inbox on corrupted metadata.
        }
    }
    auto [it, _] = m_inboxes.emplace(characterId, std::move(msgs));
    return it->second;
}

void MailManager::save_inbox(const std::string& characterId, const std::vector<MailMessage>& inbox) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& m : inbox) {
        arr.push_back(mail_to_json(m));
    }
    (void)m_world.store().set_metadata(inbox_key(characterId), arr.dump());
}

std::string MailManager::resolve_name(const std::string& characterId, std::string_view fallback) {
    if (!fallback.empty()) {
        return std::string(fallback);
    }
    if (const Entity* entity = m_world.find_character(characterId)) {
        if (!entity->name.empty()) {
            return entity->name;
        }
    }
    if (const auto row = m_world.store().find_character(characterId)) {
        if (!row->name.empty()) {
            return row->name;
        }
    }
    return characterId;
}

MailActionResult MailManager::send_system(const std::string& recipientId,
                                          std::string_view senderName,
                                          std::string_view subject,
                                          std::string_view body,
                                          std::uint64_t coinCents,
                                          std::string_view itemId,
                                          std::uint32_t itemQuantity,
                                          std::optional<std::uint32_t> itemGearScore) {
    MailActionResult res;
    if (!m_world.solo_tuning().mailEnabled) {
        res.error = "mail_disabled";
        return res;
    }
    if (recipientId.empty() || subject.empty()) {
        res.error = "invalid_arguments";
        return res;
    }
    if (!m_world.find_character(recipientId) && !m_world.store().find_character(recipientId)) {
        res.error = "unknown_recipient";
        return res;
    }
    if (coinCents > kWalletLimit) {
        res.error = "coin_limit_exceeded";
        return res;
    }
    if (!itemId.empty() && itemQuantity == 0) {
        res.error = "invalid_item_quantity";
        return res;
    }

    auto& inbox = load_inbox(recipientId);
    if (inbox.size() >= kMaxInboxMessages) {
        res.error = "inbox_full";
        return res;
    }

    MailMessage msg;
    msg.mailId = next_mail_id();
    msg.senderId = "system";
    msg.senderName = senderName.empty() ? std::string{"Soulwarden Post"} : std::string(senderName);
    msg.recipientId = recipientId;
    msg.subject = std::string(subject);
    msg.body = std::string(body);
    msg.coinCents = coinCents;
    msg.itemId = std::string(itemId);
    msg.itemQuantity = itemId.empty() ? 0U : itemQuantity;
    msg.itemGearScore = itemGearScore;
    msg.systemMail = true;
    msg.sentAtEpoch = now_epoch();
    msg.read = false;
    msg.claimed = !msg.has_attachment();

    inbox.push_back(msg);
    save_inbox(recipientId, inbox);
    notify_arrival(inbox.back());

    res.ok = true;
    res.mailId = msg.mailId;
    return res;
}

MailActionResult MailManager::send_player(const std::string& senderId,
                                          const std::string& recipientId,
                                          std::string_view subject,
                                          std::string_view body,
                                          std::uint64_t coinCents,
                                          std::string_view itemId,
                                          std::uint32_t itemQuantity,
                                          std::optional<std::uint32_t> itemGearScore) {
    MailActionResult res;
    if (!m_world.solo_tuning().mailEnabled) {
        res.error = "mail_disabled";
        return res;
    }
    if (senderId.empty() || recipientId.empty() || subject.empty()) {
        res.error = "invalid_arguments";
        return res;
    }
    if (senderId == recipientId) {
        res.error = "cannot_mail_self";
        return res;
    }
    if (!m_world.find_character(senderId) && !m_world.store().find_character(senderId)) {
        res.error = "unknown_sender";
        return res;
    }
    if (!m_world.find_character(recipientId) && !m_world.store().find_character(recipientId)) {
        res.error = "unknown_recipient";
        return res;
    }
    if (coinCents > kWalletLimit) {
        res.error = "coin_limit_exceeded";
        return res;
    }
    if (!itemId.empty() && itemQuantity == 0) {
        res.error = "invalid_item_quantity";
        return res;
    }

    auto& inbox = load_inbox(recipientId);
    if (inbox.size() >= kMaxInboxMessages) {
        res.error = "inbox_full";
        return res;
    }

    if (coinCents > 0) {
        const ItemResult paid = m_world.inventory().pay(senderId, coinCents, [&](std::uint64_t newCoin) {
            return m_world.store().set_currency(senderId, state::kCurrencyCoin, newCoin);
        });
        if (!paid.ok()) {
            res.error = (paid.error == ItemError::notEnoughCoin) ? "not_enough_coin" : "coin_deduct_failed";
            return res;
        }
    }

    MailMessage msg;
    msg.mailId = next_mail_id();
    msg.senderId = senderId;
    msg.senderName = resolve_name(senderId, {});
    msg.recipientId = recipientId;
    msg.subject = std::string(subject);
    msg.body = std::string(body);
    msg.coinCents = coinCents;
    msg.itemId = std::string(itemId);
    msg.itemQuantity = itemId.empty() ? 0U : itemQuantity;
    msg.itemGearScore = itemGearScore;
    msg.systemMail = false;
    msg.sentAtEpoch = now_epoch();
    msg.read = false;
    msg.claimed = !msg.has_attachment();

    inbox.push_back(msg);
    save_inbox(recipientId, inbox);
    notify_arrival(inbox.back());

    res.ok = true;
    res.mailId = msg.mailId;
    return res;
}

MailActionResult MailManager::mark_read(const std::string& characterId, std::uint64_t mailId) {
    MailActionResult res;
    if (characterId.empty() || mailId == 0) {
        res.error = "invalid_arguments";
        return res;
    }
    auto& inbox = load_inbox(characterId);
    for (auto& m : inbox) {
        if (m.mailId == mailId) {
            m.read = true;
            save_inbox(characterId, inbox);
            res.ok = true;
            res.mailId = mailId;
            return res;
        }
    }
    res.error = "mail_not_found";
    return res;
}

MailActionResult MailManager::claim(const std::string& characterId, std::uint64_t mailId) {
    MailActionResult res;
    if (characterId.empty() || mailId == 0) {
        res.error = "invalid_arguments";
        return res;
    }
    auto& inbox = load_inbox(characterId);
    for (auto& m : inbox) {
        if (m.mailId != mailId) {
            continue;
        }
        if (!m.has_attachment()) {
            res.error = "no_attachment";
            return res;
        }
        if (m.claimed) {
            res.error = "already_claimed";
            return res;
        }
        std::vector<GrantItem> items;
        if (!m.itemId.empty() && m.itemQuantity > 0) {
            GrantItem gi;
            gi.itemId = m.itemId;
            gi.quantity = m.itemQuantity;
            gi.gearScore = m.itemGearScore;
            items.push_back(std::move(gi));
        }
        const ItemResult granted = m_world.inventory().grant(characterId, items, m.coinCents);
        if (!granted.ok()) {
            res.error = "grant_failed";
            return res;
        }
        m.claimed = true;
        m.read = true;
        save_inbox(characterId, inbox);

        res.ok = true;
        res.mailId = mailId;
        res.coinClaimed = m.coinCents;
        res.itemsClaimed = items.empty() ? 0U : m.itemQuantity;
        res.claimedCount = 1;
        return res;
    }
    res.error = "mail_not_found";
    return res;
}

MailActionResult MailManager::claim_all(const std::string& characterId) {
    MailActionResult res;
    if (characterId.empty()) {
        res.error = "character_required";
        return res;
    }
    auto& inbox = load_inbox(characterId);
    std::vector<std::uint64_t> ids;
    for (const auto& m : inbox) {
        if (m.has_attachment() && !m.claimed) {
            ids.push_back(m.mailId);
        }
    }
    for (const std::uint64_t id : ids) {
        const auto one = claim(characterId, id);
        if (one.ok) {
            res.coinClaimed += one.coinClaimed;
            res.itemsClaimed += one.itemsClaimed;
            res.claimedCount += 1;
        }
    }
    res.ok = true;
    return res;
}

MailActionResult MailManager::remove(const std::string& characterId, std::uint64_t mailId, bool force) {
    MailActionResult res;
    if (characterId.empty() || mailId == 0) {
        res.error = "invalid_arguments";
        return res;
    }
    auto& inbox = load_inbox(characterId);
    for (auto it = inbox.begin(); it != inbox.end(); ++it) {
        if (it->mailId != mailId) {
            continue;
        }
        if (it->has_attachment() && !it->claimed && !force) {
            res.error = "unclaimed_attachment";
            return res;
        }
        inbox.erase(it);
        save_inbox(characterId, inbox);
        res.ok = true;
        res.mailId = mailId;
        return res;
    }
    res.error = "mail_not_found";
    return res;
}

nlohmann::json MailManager::snapshot_json(const std::string& characterId) {
    nlohmann::json messages = nlohmann::json::array();
    std::uint32_t unreadCount = 0;
    std::uint32_t unclaimedCount = 0;
    if (!characterId.empty()) {
        const auto& inbox = load_inbox(characterId);
        for (const auto& m : inbox) {
            if (!m.read) {
                unreadCount += 1;
            }
            if (m.has_attachment() && !m.claimed) {
                unclaimedCount += 1;
            }
            messages.push_back(mail_to_json(m));
        }
    }
    return {
        {"enabled", m_world.solo_tuning().mailEnabled},
        {"characterId", characterId},
        {"unreadCount", unreadCount},
        {"unclaimedCount", unclaimedCount},
        {"messages", std::move(messages)},
    };
}

} // namespace soulwarden::backend::world
