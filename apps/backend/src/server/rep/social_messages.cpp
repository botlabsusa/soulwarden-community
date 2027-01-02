#include "server/rep/social_messages.h"

namespace soulwarden::backend::server::rep {
namespace {

bool valid_character_id(const std::string& id) {
    if (id.empty() || id.size() > kSocialCharacterIdLimit) {
        return false;
    }
    for (const unsigned char c : id) {
        if (c < 0x20 || c == 0x7F) {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<FriendStatusChangeRequest> read_friend_status_change(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    FriendStatusChangeRequest out;
    out.call.target = reader.u64();
    out.call.entity = reader.u64();
    out.statusChange = reader.u32();
    out.targetCharacterId = reader.string();
    if (!reader.ok() || reader.left() != 0 || out.statusChange > kFriendStatusMax || !valid_character_id(out.targetCharacterId)) {
        return std::nullopt;
    }
    return out;
}

std::optional<SocialBlockRequest> read_social_block_request(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    SocialBlockRequest out;
    out.call.target = reader.u64();
    out.call.entity = reader.u64();
    out.targetCharacterId = reader.string();
    if (!reader.ok() || reader.left() != 0 || !valid_character_id(out.targetCharacterId)) {
        return std::nullopt;
    }
    return out;
}

std::optional<ComponentCall> read_social_header_only(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    ComponentCall out;
    out.target = reader.u64();
    out.entity = reader.u64();
    if (!reader.ok() || reader.left() != 0) {
        return std::nullopt;
    }
    return out;
}

std::optional<SocialRemoveAllRequest> read_social_remove_all(std::span<const std::uint8_t> body) {
    hub::Reader reader(body);
    SocialRemoveAllRequest out;
    out.call.target = reader.u64();
    out.call.entity = reader.u64();
    out.flag = reader.u8() != 0;
    if (!reader.ok() || reader.left() != 0) {
        return std::nullopt;
    }
    return out;
}

hub::Bytes write_social_error_message(std::uint64_t target, std::uint64_t entity, std::uint32_t errorCode,
                                      const std::string& message, std::uint64_t param) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    writer.u32(errorCode);
    writer.string(message);
    writer.u64(param);
    return writer.data();
}

hub::Bytes write_social_string_set(std::span<const std::string> entries) {
    hub::Writer writer;
    writer.u8(0x00); // 0 change entries -> full snapshot (vtable slot 15, 0x17B4550)
    writer.u8(0x01); // revision stamp (0x61ACCA0)
    writer.u8(0x01);
    writer.size(static_cast<std::uint32_t>(entries.size()));
    for (const std::string& entry : entries) {
        writer.string(entry);
    }
    return writer.data();
}

} // namespace soulwarden::backend::server::rep
