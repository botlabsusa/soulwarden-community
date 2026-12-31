// Phase 20B-3: the client settings of a character (PlayerSettingsComponent 2515, TraversalComponent 4272) stored per character
// and the PlayerSettings payload sent again after the first local player record of the next login. Schema v35.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "gamedata/slice_ids.h"
#include "server/rep/replication.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

std::string p20b3_scalar(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr;
    std::string out;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK) {
        sqlite3_close(db);
        return out;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* text = sqlite3_column_text(stmt, 0);
        out = text != nullptr ? reinterpret_cast<const char*>(text) : "";
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return out;
}

bool p20b3_exec(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    const bool ok = sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

void p20b3_put64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

std::vector<std::uint8_t> p20b3_settings(std::uint64_t target, std::uint64_t entity, std::initializer_list<std::uint8_t> rest) {
    std::vector<std::uint8_t> body;
    p20b3_put64(body, target);
    p20b3_put64(body, entity);
    body.insert(body.end(), rest.begin(), rest.end());
    return body;
}

std::vector<std::vector<std::uint8_t>> p20b3_messages(const FakeClient& client, std::uint32_t type, std::size_t from) {
    std::vector<std::vector<std::uint8_t>> out;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            out.push_back(client.got[i].body);
        }
    }
    return out;
}

void p20b3_migration(const Options&) {
    const std::filesystem::path db = std::filesystem::temp_directory_path() / "soulwarden-p20b3-migration.sqlite";
    std::filesystem::remove(db);
    {
        state::Store s;
        check(s.open(db.string()), "P20B3M: a fresh store opens");
        check(s.schema_version() == 35, "P20B3M: a fresh database has schema 35");
    }
    check(p20b3_exec(db, "DROP TABLE character_client_settings; PRAGMA user_version=34;"), "P20B3M: a schema v34 database is prepared");
    check(p20b3_scalar(db, "PRAGMA user_version;") == "34", "P20B3M: user_version is 34 before the migration");
    {
        state::Store s;
        check(s.open(db.string()), "P20B3M: the v34 database opens and migrates");
        check(s.schema_version() == 35, "P20B3M: the migrated database has schema 35");
        const std::vector<std::uint8_t> payload = p20b3_settings(1, 2, {9, 8, 7, 6});
        check(s.set_client_settings("c1", 2515, payload, 1), "P20B3M: the new table takes a row");
        const auto read = s.client_settings("c1", 2515);
        check(read && *read == payload, "P20B3M: the stored payload reads back");
        check(!s.client_settings("c1", 4272), "P20B3M: another type of the same character has no row");
    }
    check(p20b3_scalar(db, "PRAGMA integrity_check;") == "ok", "P20B3M: integrity_check = ok");
    std::filesystem::remove(db);
}

void p20b3_store_per_character(const Options&) {
    const std::filesystem::path db = std::filesystem::temp_directory_path() / "soulwarden-p20b3-store.sqlite";
    std::filesystem::remove(db);
    const std::vector<std::uint8_t> a1 = p20b3_settings(1, 2, {1, 1, 1, 1});
    const std::vector<std::uint8_t> a2 = p20b3_settings(1, 2, {2, 2, 2, 2});
    const std::vector<std::uint8_t> b1 = p20b3_settings(3, 4, {3, 3, 3, 3});
    {
        state::Store s;
        check(s.open(db.string()), "P20B3S: store opens");
        check(s.set_client_settings("char-a", 2515, a1, 1) && s.set_client_settings("char-a", 2515, a2, 2),
              "P20B3S: two writes of A keep the latest");
        check(s.set_client_settings("char-b", 2515, b1, 3), "P20B3S: B stores its payload");
    }
    {
        state::Store s;
        check(s.open(db.string()), "P20B3S: store opens again");
        const auto a = s.client_settings("char-a", 2515);
        const auto b = s.client_settings("char-b", 2515);
        check(a && *a == a2, "P20B3S: A gets its latest payload after a reopen");
        check(b && *b == b1, "P20B3S: B gets its own payload");
        check(!s.client_settings("char-c", 2515), "P20B3S: a character with no payload has none");
    }
    std::filesystem::remove(db);
}

void p20b3_login_replay(const Options&) {
    const std::filesystem::path dir = [] {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        if (fromEnv != nullptr && *fromEnv != '\0') {
            return std::filesystem::path(fromEnv);
        }
        const char* home = std::getenv("HOME");
        return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
    }();
    gamedata::SliceIds slice;
    const bool sliceLoaded = slice.load((dir / "slice-ids.json").string());
    check(sliceLoaded, "P20B3L: slice-ids.json loads");

    service::RepServerOptions options;
    options.serverVersion = "test-version";
    if (sliceLoaded) {
        options.playerSlice = &slice;
    }
    ServerHost host(options);
    const Player alpha = add_player(host.store, "76561198000203a", "P20B3 A", "p20b3-alpha", "P20B3Alpha", state::WorldPosition{100.0F, 200.0F, 30.0F});
    const Player beta = add_player(host.store, "76561198000203b", "P20B3 B", "p20b3-beta", "P20B3Beta", state::WorldPosition{101.0F, 200.0F, 30.0F});

    const std::vector<std::uint8_t> settingsA = p20b3_settings(0x1111, 0x2222, {0xA1, 0xA2, 0xA3, 0xA4});
    const std::vector<std::uint8_t> traversalA = p20b3_settings(0x3333, 0x4444, {0x01});
    const std::vector<std::uint8_t> badA = p20b3_settings(0x1111, 0x2222, {0xB1, 0xB2, 0xB3});

    // First login of A: it sends its settings, a bad size, and a traversal payload.
    {
        FakeClient a(27100);
        host.enter(a, alpha.registration());
        const world::Entity* own = host.world.find_character("p20b3-alpha");
        check(own != nullptr, "P20B3L: A is in the world");
        if (own == nullptr) {
            return;
        }
        check(p20b3_messages(a, 2515, 0).empty(), "P20B3L: with nothing stored, no settings go to A");
        host.datagram(a.peer, a.component_message(2515, own->actor.bytes, settingsA));
        host.datagram(a.peer, a.component_message(2515, own->actor.bytes, badA));
        host.datagram(a.peer, a.component_message(4272, own->actor.bytes, traversalA));
        host.steps(3, {&a});
        const auto stored = host.store.client_settings("p20b3-alpha", 2515);
        check(stored && *stored == settingsA, "P20B3L: the 20-byte settings of A are stored, the bad size did not replace them");
        const auto traversal = host.store.client_settings("p20b3-alpha", 4272);
        check(traversal && *traversal == traversalA, "P20B3L: the 17-byte traversal payload of A is stored");
        check(!host.store.client_settings("p20b3-beta", 2515), "P20B3L: B has no stored settings");
        host.disconnect(a.peer);
        host.steps(3, {});
    }

    // Next login of A: the stored settings come back with the facet of this session.
    {
        FakeClient a(27101);
        host.enter(a, alpha.registration());
        host.steps(3, {&a});
        const auto got = p20b3_messages(a, 2515, 0);
        check(got.size() == 1, "P20B3L: the next login of A gets the stored settings once (got " + std::to_string(got.size()) + ")");
        if (got.size() == 1) {
            check(got[0].size() == 20 && std::vector<std::uint8_t>(got[0].begin() + 16, got[0].end()) == std::vector<std::uint8_t>{0xA1, 0xA2, 0xA3, 0xA4},
                  "P20B3L: the settings bytes of A come back");
            const world::Entity* own = host.world.find_character("p20b3-alpha");
            const gamedata::SliceIds::Component* component = slice.find_named("RootPlayer/0167e3e7-5fbc-42c8-b832-94bcfd82bac6");
            if (own != nullptr && component != nullptr) {
                std::vector<std::uint8_t> head;
                p20b3_put64(head, slice.target(own->id, *component));
                p20b3_put64(head, own->id);
                check(std::vector<std::uint8_t>(got[0].begin(), got[0].begin() + 16) == head,
                      "P20B3L: the replay names the PlayerSettings facet and the entity of this session");
            }
        }
        check(p20b3_messages(a, 4272, 0).empty(), "P20B3L: the stored traversal payload is not replayed");
        host.disconnect(a.peer);
        host.steps(3, {});
    }

    // B has no stored settings: nothing is sent.
    {
        FakeClient b(27102);
        host.enter(b, beta.registration());
        host.steps(3, {&b});
        check(p20b3_messages(b, 2515, 0).empty(), "P20B3L: B, with no stored settings, gets none");
    }
}

} // namespace

std::vector<Case> phase20b3_cases() {
    return {
        {"P20B3M", "Phase 20B-3: schema v35 migration of the client settings table on a v34 database", p20b3_migration},
        {"P20B3S", "Phase 20B-3: client settings stored per character, the latest payload kept", p20b3_store_per_character},
        {"P20B3L", "Phase 20B-3: stored settings come back on the next login, per character, a bad size is ignored", p20b3_login_replay},
    };
}

} // namespace soulwarden::backend::tests
