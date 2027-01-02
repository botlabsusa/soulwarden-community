#include "server/rep/chat_messages.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

#include "server/hub/wire.h"

namespace soulwarden::backend::server::rep {

std::optional<ChatSend> read_chat_send(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    ChatSend send;
    send.target = reader.u64();
    send.entity = reader.u64();
    send.channel = reader.u32();
    send.body = reader.string();
    send.recipient = reader.string();
    const std::uint32_t links = reader.size();
    if (!reader.ok() || links > kChatLinkLimit || send.body.size() > kChatBodyLimit || send.recipient.size() > kChatRecipientLimit) {
        return std::nullopt;
    }
    for (std::uint32_t i = 0; i < links; ++i) {
        const std::span<const std::uint8_t> link = reader.raw(kChatLinkSize);
        if (!reader.ok()) {
            return std::nullopt;
        }
        send.links.emplace_back(link.begin(), link.end());
    }
    if (!reader.ok() || reader.left() != 0 || send.body.empty()) {
        return std::nullopt;
    }
    return send;
}

bool chat_channel_is_public(std::uint32_t channel) {
    return channel == kChatChannelArea || channel == kChatChannelGlobal || channel == kChatChannelCompany
           || channel == kChatChannelGroup || channel == kChatChannelRecruitment || channel == kChatChannelFaction;
}

std::vector<std::uint8_t> write_chat_batch(std::uint64_t target, std::uint64_t entity, const std::string& senderId,
                                          const std::string& senderName, std::uint32_t channel, const std::string& text,
                                          const std::string& recipientName) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    out.size(1);
    out.string(senderId);
    out.string(senderName);
    out.u8(kChatSenderKind);
    out.string(recipientName);
    out.u32(channel);
    out.string(text);
    out.string("");
    out.zeros(5);
    out.size(0);
    out.u32(0xFFFFFFFFU); // No platform.
    out.string("");
    out.boolean(true);
    out.u8(kChatTrailer);
    return out.data();
}

std::vector<std::uint8_t> write_localized_system_chat(std::uint64_t target, std::uint64_t entity, const std::string& body,
                                                      std::uint32_t channel, const std::string& senderName,
                                                      const std::string& recipientName,
                                                      std::span<const std::pair<std::uint32_t, std::string>> params) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    writer.string(senderName);
    writer.string(recipientName);
    writer.u32(channel);
    writer.string(body);
    writer.size(static_cast<std::uint32_t>(params.size()));
    for (const auto& [key, val] : params) {
        writer.u32(key);
        writer.string(val);
    }
    return writer.data();
}

bool ChatRateLimit::allow(std::chrono::steady_clock::time_point now) {
    while (!m_sent.empty() && now - m_sent.front() >= kChatRateWindow) {
        m_sent.pop_front();
    }
    if (m_sent.size() >= kChatRateCount) {
        return false;
    }
    m_sent.push_back(now);
    return true;
}

std::vector<std::pair<std::uint32_t, const char*>> social_capture_types() {
    static const std::vector<std::pair<std::uint32_t, const char*>> types = {
        {227, "PlayerGenericInviteComponentServerFacet_SyncDisabledOptions"},
        {1151, "GroupsComponentServerFacet_RequestWithdrawInvites"},
        {1383, "GroupsComponentServerFacet_RequestRejectGroupFinderApplication"},
        {1553, "GroupsComponentServerFacet_RequestRemoveAllGroupFinderApplications"},
        {1600, "SocialComponentServerFacet_RequestReportPlayer"},
        {2340, "GroupsComponentServerFacet_RequestBatchGroupInvites"},
        {2422, "GroupsComponentServerFacet_RequestSetRaidMemberPermission"},
        {3404, "PlayerGenericInviteComponentServerFacet_RequestSendNewInvite"},
        {3406, "PlayerGenericInviteComponentServerFacet_RequestReplyToInvite"},
        {3407, "PlayerGenericInviteComponentServerFacet_OnOptionChanged"},
        {3463, "GroupsComponentServerFacet_RequestConfirmGroupFinderApplicationInvite"},
        {3497, "GroupsComponentServerFacet_RequestRemoveGroupFinderGroup"},
        {3498, "GroupsComponentServerFacet_RequestInitiateKickVotePlayer"},
        {3499, "GroupsComponentServerFacet_RequestKickVotePlayer"},
        {3501, "GroupsComponentServerFacet_RequestMoveRaidMember"},
        {3510, "GroupsComponentServerFacet_RequestSubmitGroupFinderApplication"},
        {3513, "GroupsComponentServerFacet_RequestRemoveGroupFinderApplication"},
        {3518, "GroupsComponentServerFacet_RequestUpdateMemberInGroupFinderGroup"},
        {4723, "GroupsComponentServerFacet_RequestConvertGroupFinderGroupToGroup"},
        {4739, "GroupsComponentServerFacet_RequestConfirmConvertGroupFinderGroupToGroup"},
        {4744, "GroupsComponentServerFacet_RequestDeclineConvertGroupFinderGroupToGroup"},
        {5317, "GroupsComponentServerFacet_RequestInitiateConvertToRaid"},
        {5355, "GroupsComponentServerFacet_RequestModifyGroupFinderApplicationSubscription"},
        {6291, "GroupsComponentServerFacet_RequestCastAbandonVote"},
        {6494, "GroupsComponentServerFacet_PlatformGameInviteJoinGroupBypassFlow"},
    };
    return types;
}

bool social_capture_type(std::uint32_t type) {
    for (const auto& entry : social_capture_types()) {
        if (entry.first == type) {
            return true;
        }
    }
    return false;
}

namespace {
std::mutex g_captureMutex;
std::filesystem::path g_captureFile;
}

void configure_social_capture(const std::filesystem::path& file) {
    const std::lock_guard<std::mutex> lock(g_captureMutex);
    g_captureFile = file;
}

bool social_capture_enabled_by_env() {
    const char* flag = std::getenv("SOULWARDEN_SOCIAL_CAPTURE");
    if (flag == nullptr || *flag == '\0') {
        return true;
    }
    const std::string value(flag);
    return !(value == "0" || value == "off" || value == "false" || value == "no");
}

void capture_social_message(std::uint32_t type, std::span<const std::uint8_t> body) {
    if (!social_capture_type(type)) {
        return;
    }
    if (type == kTypeSendChatMessage) {
        const std::optional<ChatSend> chat = read_chat_send(body);
        if (!chat || !chat_channel_is_public(chat->channel) || !chat->recipient.empty()) {
            return;
        }
    }
    const std::lock_guard<std::mutex> lock(g_captureMutex);
    if (g_captureFile.empty()) {
        return;
    }
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::string line = std::to_string(now) + " type " + std::to_string(type) + " bytes " + std::to_string(body.size()) + " hex ";
    static constexpr char digits[] = "0123456789abcdef";
    const std::size_t cap = std::min(body.size(), kSocialCapturePayloadLimit);
    for (std::size_t i = 0; i < cap; ++i) {
        line += digits[body[i] >> 4];
        line += digits[body[i] & 15];
    }
    if (cap < body.size()) {
        line += "...";
    }
    line += '\n';

    std::error_code error;
    const auto status = std::filesystem::symlink_status(g_captureFile, error);
    if (std::filesystem::exists(status)) {
        if (!std::filesystem::is_regular_file(status)) {
            return;
        }
        const auto size = std::filesystem::file_size(g_captureFile, error);
        if (error || size + line.size() > kSocialCaptureFileLimit) {
            return;
        }
        std::filesystem::permissions(g_captureFile, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace, error);
        if (error) {
            return;
        }
    } else {
#ifndef _WIN32
        const int fd = ::open(g_captureFile.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) {
            return;
        }
        ::close(fd);
#endif
    }
    std::ofstream out(g_captureFile, std::ios::app | std::ios::binary);
    out << line;
}

} // namespace soulwarden::backend::server::rep
