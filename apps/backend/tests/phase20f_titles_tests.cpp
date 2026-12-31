// Phase 20F-2: native titles (2474, 20-byte 1600 fallback, 4143 -> 4147, 4144, 4146, SocialReplicatedState 4176).

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/states/state_codecs.h"
#include "server/rep/titles_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/titles.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

Bytes title_header(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

Bytes set_title_body(std::uint64_t target, std::uint64_t entity, std::uint32_t titleCrc) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(titleCrc);
    return w.data();
}

struct Decoded4147 {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::vector<std::uint32_t> firstList;
    std::vector<std::uint32_t> secondList;
};

Decoded4147 decode_4147(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    Decoded4147 out;
    out.target = r.u64();
    out.entity = r.u64();
    const std::uint32_t n1 = r.size();
    for (std::uint32_t i = 0; i < n1; ++i) {
        out.firstList.push_back(r.u32());
    }
    const std::uint32_t n2 = r.size();
    for (std::uint32_t i = 0; i < n2; ++i) {
        out.secondList.push_back(r.u32());
    }
    check(r.ok() && r.left() == 0, "P20F-2: 4147 decodes cleanly with no trailing bytes");
    return out;
}

const Sent* find_reply(const FakeClient& client, std::uint32_t type, std::size_t from = 0) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

struct TitlesFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> client;
    const gamedata::SliceIds::Component* socialComp{nullptr};
    Player player;

    TitlesFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F-2: slice-ids.json loads");
        socialComp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(socialComp != nullptr, "P20F-2: player slice has Social component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        player = add_player(host->store, "76561198000206901", "Titles Tester", "p20f-titles-char", "TitleHero",
                            state::WorldPosition{100.0F, 200.0F, 30.0F});
        client = std::make_unique<FakeClient>(27310);
        host->enter(*client, player.registration());
        step();
    }

    world::Entity& own() {
        return *host->world.find_character(player.characterId);
    }

    std::uint64_t target() {
        return slice.target(own().id, *socialComp);
    }

    void step() {
        host->steps(3, {client.get()});
    }

    void send(std::uint32_t type, const Bytes& body) {
        host->datagram(client->peer, client->component_message(type, own().actor.bytes, body));
        step();
    }
};

void p20f_titles_wire_and_crc(const Options&) {
    const std::uint32_t crc02 = world::title_id_crc("TerritoryPermanentOwner02");
    check(crc02 != 0U, "P20F-2: title CRC is non-zero");
    check(world::title_id_from_crc(crc02) == std::optional<std::string_view>("TerritoryPermanentOwner02"),
          "P20F-2: title_id_from_crc round-trips TerritoryPermanentOwner02");
    check(!world::title_id_from_crc(0U).has_value(), "P20F-2: crc 0 maps to nullopt");
    check(world::is_title_achievement("TerritoryPermanentOwner17"), "P20F-2: TerritoryPermanentOwner17 is a title achievement");
    check(!world::is_title_achievement("S_getoffbeach"), "P20F-2: non-title achievement returns false");

    const Bytes hdr = title_header(0x1122334455667788ULL, 0xAABBCCDDEEFF0011ULL);
    const auto parsedHdr = rep::read_title_header_only(hdr);
    check(parsedHdr && parsedHdr->target == 0x1122334455667788ULL && parsedHdr->entity == 0xAABBCCDDEEFF0011ULL,
          "P20F-2: header-only reader parses 16 bytes");
    check(!rep::read_title_header_only(Bytes(20, 0)).has_value(), "P20F-2: header-only reader rejects 20 bytes");

    const Bytes setBody = set_title_body(0x11ULL, 0x22ULL, crc02);
    const auto parsedSet = rep::read_set_title_request(setBody);
    check(parsedSet && parsedSet->call.target == 0x11ULL && parsedSet->call.entity == 0x22ULL && parsedSet->titleCrc == crc02,
          "P20F-2: set-title reader parses 20 bytes");
    check(!rep::read_set_title_request(Bytes(24, 0)).has_value(), "P20F-2: set-title reader rejects 24 bytes");

    const std::vector<std::uint32_t> avail{0x11111111U, 0x22222222U};
    const std::vector<std::uint32_t> newly{0x33333333U};
    const Bytes encoded4147 = rep::write_available_titles(0x11ULL, 0x22ULL, avail, newly);
    const Decoded4147 dec = decode_4147(encoded4147);
    if constexpr (rep::kTitles4147NewListFirst) {
        check(dec.firstList == newly && dec.secondList == avail, "P20F-2: 4147 writes new list first (+0x40), available second (+0x20)");
    } else {
        check(dec.firstList == avail && dec.secondList == newly, "P20F-2: 4147 writes available first (+0x40), new second (+0x20)");
    }
}

void p20f_titles_list_unlock_and_clear(const Options&) {
    TitlesFixture f;
    const std::size_t before0 = f.client->got.size();
    f.send(rep::kTypeSendAvailableTitlesToClient, title_header(f.target(), f.own().id));
    const Sent* r0 = find_reply(*f.client, rep::kTypeReceiveAvailableTitles, before0);
    check(r0 != nullptr, "P20F-2: 4143 replies with 4147");
    const Decoded4147 d0 = decode_4147(r0->body);
    check(d0.firstList.empty() && d0.secondList.empty(), "P20F-2: initial 4147 has empty available and new lists");

    // Non-title achievement unlock must not send 4146.
    const std::size_t beforeNonTitle = f.client->got.size();
    check(f.host->world.ownership().unlock_achievement(f.own(), "S_getoffbeach", 100), "P20F-2: non-title achievement unlocks");
    f.step();
    check(find_reply(*f.client, rep::kTypeOnTitleUnlock, beforeNonTitle) == nullptr,
          "P20F-2: non-title achievement does not send 4146");

    // Title achievement unlock sends 4146 and adds to newTitleCrcs.
    const std::uint32_t crc02 = world::title_id_crc("TerritoryPermanentOwner02");
    const std::size_t beforeUnlock = f.client->got.size();
    check(f.host->world.ownership().unlock_achievement(f.own(), "TerritoryPermanentOwner02", 3213),
          "P20F-2: title achievement unlocks");
    f.step();
    const Sent* u = find_reply(*f.client, rep::kTypeOnTitleUnlock, beforeUnlock);
    check(u != nullptr, "P20F-2: title unlock sends 4146 OnTitleUnlock");
    const auto parsedUnlock = rep::read_set_title_request(u->body);
    check(parsedUnlock && parsedUnlock->titleCrc == crc02 && parsedUnlock->call.entity == f.own().id,
          "P20F-2: 4146 carries unlocked title CRC and own entity");

    // 4143 now returns both available and new lists containing crc02.
    const std::size_t before1 = f.client->got.size();
    f.send(rep::kTypeSendAvailableTitlesToClient, title_header(f.target(), f.own().id));
    const Sent* r1 = find_reply(*f.client, rep::kTypeReceiveAvailableTitles, before1);
    check(r1 != nullptr, "P20F-2: second 4143 replies with 4147");
    const Decoded4147 d1 = decode_4147(r1->body);
    const auto& newList1 = rep::kTitles4147NewListFirst ? d1.firstList : d1.secondList;
    const auto& availList1 = rep::kTitles4147NewListFirst ? d1.secondList : d1.firstList;
    check(availList1.size() == 1 && availList1[0] == crc02, "P20F-2: available list has TerritoryPermanentOwner02");
    check(newList1.size() == 1 && newList1[0] == crc02, "P20F-2: new list has TerritoryPermanentOwner02");

    // 4144 ClearNewTitles empties the new list while preserving available titles.
    f.send(rep::kTypeClearNewTitles, title_header(f.target(), f.own().id));
    const std::size_t before2 = f.client->got.size();
    f.send(rep::kTypeSendAvailableTitlesToClient, title_header(f.target(), f.own().id));
    const Sent* r2 = find_reply(*f.client, rep::kTypeReceiveAvailableTitles, before2);
    check(r2 != nullptr, "P20F-2: 4143 after 4144 replies with 4147");
    const Decoded4147 d2 = decode_4147(r2->body);
    const auto& newList2 = rep::kTitles4147NewListFirst ? d2.firstList : d2.secondList;
    const auto& availList2 = rep::kTitles4147NewListFirst ? d2.secondList : d2.firstList;
    check(availList2.size() == 1 && availList2[0] == crc02, "P20F-2: available list unchanged after 4144");
    check(newList2.empty(), "P20F-2: new list cleared after 4144");
}

void p20f_titles_equip_validation_1600_and_state(const Options&) {
    TitlesFixture f;
    const std::uint32_t crc02 = world::title_id_crc("TerritoryPermanentOwner02");
    const std::uint32_t crc04 = world::title_id_crc("TerritoryPermanentOwner04");

    // Locked title is refused.
    f.send(rep::kTypeRequestSetTitle, set_title_body(f.target(), f.own().id, crc02));
    check(f.own().equippedTitleCrc == 0U && f.host->store.equipped_title(f.player.characterId).empty(),
          "P20F-2: 2474 refuses locked title");

    // Unlock crc02 and crc04.
    check(f.host->world.ownership().unlock_achievement(f.own(), "TerritoryPermanentOwner02", 3213), "P20F-2: unlock 02");
    check(f.host->world.ownership().unlock_achievement(f.own(), "TerritoryPermanentOwner04", 3214), "P20F-2: unlock 04");
    f.step();

    // 2474 equips unlocked title and updates SocialReplicatedState (4176) group 0 field 0.
    f.send(rep::kTypeRequestSetTitle, set_title_body(f.target(), f.own().id, crc02));
    check(f.own().equippedTitleCrc == crc02, "P20F-2: 2474 sets entity.equippedTitleCrc");
    check(f.host->store.equipped_title(f.player.characterId) == "TerritoryPermanentOwner02",
          "P20F-2: 2474 persists equipped title to store");

    const Bytes socialBytes = rep::encode_social_state(f.own(), rep::View::owner, f.host->clock);
    hub::Reader sr(socialBytes);
    const std::uint8_t groupMask = sr.u8();
    const std::uint8_t fieldMask0 = sr.u8();
    const std::uint32_t stateTitleCrc = sr.u32();
    check(sr.ok() && groupMask == 0x03U && fieldMask0 == 0x07U && stateTitleCrc == crc02,
          "P20F-2: SocialReplicatedState group 0 field 0 carries equipped title CRC");

    // Non-20-byte 1600 (ReportPlayer) must NOT alter equipped title.
    Bytes fakeReport(32, 0x55);
    hub::Writer rw;
    rw.u64(f.target());
    rw.u64(f.own().id);
    rw.u32(crc04);
    rw.zeros(12);
    fakeReport = rw.data();
    f.send(rep::kTypeLegacyRequestSetTitle, fakeReport);
    check(f.own().equippedTitleCrc == crc02 && f.host->store.equipped_title(f.player.characterId) == "TerritoryPermanentOwner02",
          "P20F-2: non-20-byte 1600 is ignored and does not change title");

    // Exact 20-byte 1600 fallback equips unlocked crc04.
    f.send(rep::kTypeLegacyRequestSetTitle, set_title_body(f.target(), f.own().id, crc04));
    check(f.own().equippedTitleCrc == crc04 && f.host->store.equipped_title(f.player.characterId) == "TerritoryPermanentOwner04",
          "P20F-2: exact 20-byte 1600 equips unlocked title");

    // Wrong facet target is refused.
    f.send(rep::kTypeRequestSetTitle, set_title_body(f.target() ^ 1ULL, f.own().id, 0U));
    check(f.own().equippedTitleCrc == crc04, "P20F-2: wrong target does not clear title");

    // 2474 with crc 0 clears equipped title.
    f.send(rep::kTypeRequestSetTitle, set_title_body(f.target(), f.own().id, 0U));
    check(f.own().equippedTitleCrc == 0U && f.host->store.equipped_title(f.player.characterId).empty(),
          "P20F-2: 2474 with crc 0 clears equipped title");
}

} // namespace

std::vector<Case> phase20f_titles_cases() {
    return {
        {"P20FT1", "Phase 20F-2: titles wire codecs, CRC mapping, and 4147 list order", p20f_titles_wire_and_crc},
        {"P20FT2", "Phase 20F-2: 4143 -> 4147 list, 4146 unlock notification, and 4144 clear new", p20f_titles_list_unlock_and_clear},
        {"P20FT3", "Phase 20F-2: 2474/1600 set title, validation, facet check, and 4176 social state", p20f_titles_equip_validation_1600_and_state},
    };
}

} // namespace soulwarden::backend::tests
