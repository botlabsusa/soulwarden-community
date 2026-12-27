#include "server/rep/mount_messages.h"

namespace soulwarden::backend::server::rep {

std::optional<MountWireRequest> read_mount_request(std::span<const std::uint8_t> body, std::uint32_t type) {
    hub::Reader reader(body);
    MountWireRequest req;
    req.target = reader.u64();
    req.entity = reader.u64();
    if (!reader.ok()) {
        return std::nullopt;
    }
    if (body.size() >= 17) {
        const std::uint8_t actionByte = reader.u8();
        if (reader.ok()) {
            req.hasActionByte = true;
            switch (actionByte) {
            case 0:
                req.action = MountWireAction::dismount;
                break;
            case 1:
                req.action = MountWireAction::summon;
                break;
            case 2:
                req.action = MountWireAction::sprint;
                break;
            case 3:
                req.action = MountWireAction::feed;
                break;
            default:
                req.action = MountWireAction::toggle;
                break;
            }
        }
        if (body.size() >= 18) {
            req.extraArg = reader.u8();
        }
    } else {
        // Default semantic when client sends only the 16-byte header:
        // 6268 toggles summon/dismount; 6271 dismounts when mounted or summons when on foot.
        req.action = (type == kTypeMountAction) ? MountWireAction::dismount : MountWireAction::toggle;
    }
    return req;
}

hub::Bytes mount_request_body(std::uint64_t target, std::uint64_t entity, MountWireAction action, std::uint8_t extraArg) {
    hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    if (action != MountWireAction::toggle) {
        writer.u8(static_cast<std::uint8_t>(action));
        if (extraArg != 0) {
            writer.u8(extraArg);
        }
    }
    return writer.data();
}

} // namespace soulwarden::backend::server::rep
