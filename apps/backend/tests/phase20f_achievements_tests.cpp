// Phase 20F-3: native MetaAchievements (843 -> 3802, 3092 -> 1679, 3794 -> 3800, 3227 clear, 3801 unlock).

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/achievement_messages.h"
#include "server/rep/titles_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

Bytes ach_header(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

Bytes ach_progress_req(std::uint64_t target, std::uint64_t entity, std::uint32_t categoryId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(categoryId);
    return w.data();
}

Bytes ach_clear_req(std::uint64_t target, std::uint64_t entity, bool clearAll) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.boolean(clearAll);
    return w.data();
}

const Sent* find_reply(const FakeClient& client, std::uint32_t type, std::size_t from = 0) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

std::vector<std::uint32_t> read_u32_list(hub::Reader& r) {
    const std::uint32_t n = r.size();
    std::vector<std::uint32_t> out;
    out.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        out.push_back(r.u32());
    }
    return out;
}

struct AchievementsFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> client;
    const gamedata::SliceIds::Component* comp{nullptr};
    Player player;

    AchievementsFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F-3: slice-ids.json loads");
        comp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(comp != nullptr, "P20F-3: player slice has component for facet check");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        player = add_player(host->store, "76561198000206902", "Ach Tester", "p20f-ach-char", "AchHero",
                            state::WorldPosition{100.0F, 200.0F, 30.0F});
        client = std::make_unique<FakeClient>(27320);
        host->enter(*client, player.registration());
        step();
    }

    world::Entity& own() {
        return *host->world.find_character(player.characterId);
    }

    std::uint64_t target() {
        return slice.target(own().id, *comp);
    }

    void step() {
        host->steps(3, {client.get()});
    }

    void send(std::uint32_t type, const Bytes& body) {
        host->datagram(client->peer, client->component_message(type, own().actor.bytes, body));
        step();
    }
};

void p20f_ach_codecs(const Options&) {
    const std::uint32_t crc = rep::achievement_id_crc("S_getoffbeach");
    check(crc != 0U, "P20F-3: achievement CRC is non-zero");
    check(rep::achievement_id_crc("") == 0U, "P20F-3: empty achievement id hashes to 0");

    const auto hdr = rep::read_achievement_header_only(ach_header(0x11ULL, 0x22ULL));
    check(hdr && hdr->target == 0x11ULL && hdr->entity == 0x22ULL, "P20F-3: header-only reader works");
    check(!rep::read_achievement_header_only(Bytes(17, 0)).has_value(), "P20F-3: header-only rejects 17 bytes");

    const auto prog = rep::read_achievement_progress_request(ach_progress_req(0x11ULL, 0x22ULL, 0xCAFEBABEU));
    check(prog && prog->categoryId == 0xCAFEBABEU, "P20F-3: 3794 reader parses categoryId");
    check(!rep::read_achievement_progress_request(Bytes(16, 0)).has_value(), "P20F-3: 3794 rejects 16 bytes");

    const auto clr = rep::read_achievement_clear_pending(ach_clear_req(0x11ULL, 0x22ULL, true));
    check(clr && clr->clearAll, "P20F-3: 3227 reader parses bool");
    check(!rep::read_achievement_clear_pending(Bytes(16, 0)).has_value(), "P20F-3: 3227 rejects 16 bytes");

    const std::vector<std::uint32_t> unlocked{crc};
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs{{0x1234U, 5U}};
    const Bytes sBytes = rep::write_meta_achievements_summary(0x11ULL, 0x22ULL, unlocked, pairs);
    hub::Reader sr(sBytes);
    check(sr.u64() == 0x11ULL && sr.u64() == 0x22ULL, "P20F-3: 1679 header matches");
    const auto listA = read_u32_list(sr);
    const std::uint32_t pairCount = sr.size();
    for (std::uint32_t i = 0; i < pairCount; ++i) {
        (void)sr.u32();
        (void)sr.u32();
    }
    const auto listB = read_u32_list(sr);
    check(sr.ok() && sr.left() == 0, "P20F-3: 1679 decodes cleanly");
    if constexpr (!rep::kAchievementsSummaryMinimalEmpty) {
        check(pairCount == 1U, "P20F-3: 1679 encodes category pairs");
        if constexpr (rep::kAchievementsSummaryUnlockedInFirstList) {
            check(listA == unlocked && listB.empty(), "P20F-3: 1679 puts unlocked in first list");
        } else {
            check(listA.empty() && listB == unlocked, "P20F-3: 1679 puts unlocked in second list");
        }
    }
}

void p20f_ach_summary_and_progress(const Options&) {
    AchievementsFixture f;
    check(f.host->world.ownership().unlock_achievement(f.own(), "S_getoffbeach", 100), "P20F-3: unlock S_getoffbeach");
    check(f.host->world.ownership().unlock_achievement(f.own(), "Lore_Unlock_1", 200), "P20F-3: unlock Lore_Unlock_1");
    f.step();

    const std::uint32_t crc1 = rep::achievement_id_crc("S_getoffbeach");
    const std::uint32_t crc2 = rep::achievement_id_crc("Lore_Unlock_1");

    // 3092 -> 1679
    const std::size_t beforeSum = f.client->got.size();
    f.send(rep::kTypeGetMetaAchievementsSummary, ach_header(f.target(), f.own().id));
    const Sent* sum = find_reply(*f.client, rep::kTypeMetaAchievementsSummary, beforeSum);
    check(sum != nullptr, "P20F-3: 3092 replies with 1679");
    hub::Reader sr(sum->body);
    check(sr.u64() == f.target() && sr.u64() == f.own().id, "P20F-3: 1679 header matches");
    const auto listA = read_u32_list(sr);
    const std::uint32_t pCount = sr.size();
    for (std::uint32_t i = 0; i < pCount; ++i) { (void)sr.u32(); (void)sr.u32(); }
    const auto listB = read_u32_list(sr);
    check(sr.ok() && sr.left() == 0, "P20F-3: 1679 body valid");
    const auto& activeList = rep::kAchievementsSummaryUnlockedInFirstList ? listA : listB;
    if constexpr (!rep::kAchievementsSummaryMinimalEmpty) {
        check(activeList.size() >= 2, "P20F-3: 1679 includes unlocked achievements");
    }

    // 3794 -> 3800
    const std::size_t beforeProg = f.client->got.size();
    f.send(rep::kTypeGetMetaAchievementsProgress, ach_progress_req(f.target(), f.own().id, 0x11223344U));
    const Sent* prog = find_reply(*f.client, rep::kTypeMetaAchievementsProgress, beforeProg);
    check(prog != nullptr, "P20F-3: 3794 replies with 3800");
    hub::Reader pr(prog->body);
    check(pr.u64() == f.target() && pr.u64() == f.own().id, "P20F-3: 3800 header matches");
    const std::uint32_t mapN = pr.size();
    bool sawMap1 = false;
    for (std::uint32_t i = 0; i < mapN; ++i) {
        const std::uint32_t k = pr.u32();
        const std::uint32_t v = pr.u32();
        if (k == crc1 && v == 1U) { sawMap1 = true; }
    }
    const auto unlocked = read_u32_list(pr);
    check(pr.ok() && pr.left() == 0, "P20F-3: 3800 body valid");
    if constexpr (rep::kAchievementsProgressIncludeMapEntries) {
        check(sawMap1, "P20F-3: 3800 map includes (S_getoffbeach crc, 1)");
    }
    bool saw1 = false, saw2 = false;
    for (const std::uint32_t c : unlocked) {
        if (c == crc1) saw1 = true;
        if (c == crc2) saw2 = true;
    }
    check(saw1 && saw2, "P20F-3: 3800 unlocked list includes both achievements");
}

void p20f_ach_pending_unlock_clear_and_facet(const Options&) {
    AchievementsFixture f;
    // Initial 843 -> empty 3802
    const std::size_t b0 = f.client->got.size();
    f.send(rep::kTypeGetPendingMetaAchievements, ach_header(f.target(), f.own().id));
    const Sent* p0 = find_reply(*f.client, rep::kTypeRewardPendingMetaAchievements, b0);
    check(p0 != nullptr, "P20F-3: 843 replies with 3802");
    hub::Reader r0(p0->body);
    check(r0.u64() == f.target() && r0.u64() == f.own().id && read_u32_list(r0).empty() && r0.ok() && r0.left() == 0,
          "P20F-3: initial 3802 pending list is empty");

    // Unlock sends 3801 and adds to pending list
    const std::size_t b1 = f.client->got.size();
    check(f.host->world.ownership().unlock_achievement(f.own(), "S_campandtools", 101), "P20F-3: unlock S_campandtools");
    f.step();
    const Sent* u = find_reply(*f.client, rep::kTypeMetaAchievementsUnlocked, b1);
    check(u != nullptr, "P20F-3: achievement unlock sends 3801");
    hub::Reader ur(u->body);
    const std::uint64_t ut = ur.u64();
    const std::uint64_t ue = ur.u64();
    const auto uList = read_u32_list(ur);
    check(ut == f.target() && ue == f.own().id && uList.size() == 1 && uList[0] == rep::achievement_id_crc("S_campandtools")
          && ur.ok() && ur.left() == 0,
          "P20F-3: 3801 carries unlocked CRC");

    // 843 now returns 1 pending CRC
    const std::size_t b2 = f.client->got.size();
    f.send(rep::kTypeGetPendingMetaAchievements, ach_header(f.target(), f.own().id));
    const Sent* p1 = find_reply(*f.client, rep::kTypeRewardPendingMetaAchievements, b2);
    check(p1 != nullptr, "P20F-3: 843 after unlock replies with 3802");
    hub::Reader r1(p1->body);
    (void)r1.u64(); (void)r1.u64();
    const auto pend1 = read_u32_list(r1);
    check(pend1.size() == 1 && pend1[0] == rep::achievement_id_crc("S_campandtools"), "P20F-3: 3802 has pending CRC");

    // Wrong facet target rejected
    const std::size_t bBad = f.client->got.size();
    f.send(rep::kTypeClearPendingMetaAchievements, ach_clear_req(f.target() ^ 1ULL, f.own().id, true));
    check(f.own().pendingAchievementCrcs.size() == 1 && f.client->got.size() == bBad,
          "P20F-3: wrong facet target does not clear pending");

    // Valid 3227 clears pending
    f.send(rep::kTypeClearPendingMetaAchievements, ach_clear_req(f.target(), f.own().id, true));
    const std::size_t b3 = f.client->got.size();
    f.send(rep::kTypeGetPendingMetaAchievements, ach_header(f.target(), f.own().id));
    const Sent* p2 = find_reply(*f.client, rep::kTypeRewardPendingMetaAchievements, b3);
    check(p2 != nullptr, "P20F-3: 843 after 3227 replies with 3802");
    hub::Reader r2(p2->body);
    (void)r2.u64(); (void)r2.u64();
    check(read_u32_list(r2).empty() && r2.ok() && r2.left() == 0, "P20F-3: 3802 empty after 3227");
}

} // namespace

std::vector<Case> phase20f_achievements_cases() {
    return {
        {"P20FA1", "Phase 20F-3: MetaAchievements wire codecs and 1679/3800/3801/3802 layout", p20f_ach_codecs},
        {"P20FA2", "Phase 20F-3: 3092 -> 1679 summary and 3794 -> 3800 progress from store", p20f_ach_summary_and_progress},
        {"P20FA3", "Phase 20F-3: 843 -> 3802 pending, 3801 unlock push, 3227 clear, facet check", p20f_ach_pending_unlock_clear_and_facet},
    };
}

} // namespace soulwarden::backend::tests
