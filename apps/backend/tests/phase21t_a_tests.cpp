// Phase 21T-A: 5492 guild refresh resends 3147; Trading Post access for new and existing characters.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/appearance_tables.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/rep/chat_messages.h"
#include "server/rep/company_messages.h"
#include "server/rep/quest_messages.h"
#include "server/rep/states/state_codecs.h"
#include "server/rep/trading_post_messages.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/loot_bag_fixture.h"
#include "support/quest_fixture.h"
#include "support/server_host.h"
#include "support/state_decoder.h"
#include "support/test_players.h"
#include "world/companies.h"
#include "world/ownership.h"
#include "world/trading_post.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

struct ThreeCompanyFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::array<std::unique_ptr<FakeClient>, 3> c;
    std::array<Player, 3> p;
    const gamedata::SliceIds::Component* guildComp{nullptr};
    const gamedata::SliceIds::Component* chatComp{nullptr};

    explicit ThreeCompanyFixture(const std::string& tag, const std::string& dbPath = ":memory:") {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && fromEnv[0] != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        check(slice.load((dir / "slice-ids.json").string()), "P21H: slice-ids.json loads");
        guildComp = slice.find_named(rep::kGuildsComponentName);
        chatComp = slice.find_named(rep::kChatComponentName);
        check(guildComp != nullptr && chatComp != nullptr, "P21H: GuildsComponent & ChatComponent found in slice");

        service::RepServerOptions options;
        options.serverVersion = "test-21h";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options, dbPath);

        const std::array<std::string, 3> names = {"Alice" + tag, "Bob" + tag, "Cara" + tag};
        for (std::size_t i = 0; i < 3; ++i) {
            p[i] = add_player(host->store, "7656119800021800" + std::to_string(i), names[i],
                              "p21h-" + tag + "-" + std::to_string(i), names[i],
                              state::WorldPosition{100.0F + static_cast<float>(i) * 2.0F, 200.0F, 30.0F});
            c[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(28100 + i));
            host->enter(*c[i], p[i].registration());
        }
        step();
    }

    world::Entity& ent(std::size_t i) { return *host->world.find_character(p[i].characterId); }
    std::uint64_t guild_target(std::size_t i) { return slice.target(ent(i).id, *guildComp); }
    std::uint64_t chat_target(std::size_t i) { return slice.target(ent(i).id, *chatComp); }

    void step() {
        host->steps(4, {c[0].get(), c[1].get(), c[2].get()});
    }

    void send_guild(std::size_t i, std::uint32_t type, const Bytes& body) {
        host->datagram(c[i]->peer, c[i]->component_message(type, ent(i).actor.bytes, body));
        step();
    }

    void say(std::size_t i, std::uint32_t channel, const std::string& text) {
        hub::Writer w;
        w.u64(chat_target(i));
        w.u64(ent(i).id);
        w.u32(channel);
        w.string(text);
        w.string("");
        w.size(0U);
        host->datagram(c[i]->peer, c[i]->component_message(rep::kTypeSendChatMessage, ent(i).actor.bytes, w.data()));
        step();
    }

    Bytes make_create(std::size_t i, const std::string& name, std::uint16_t fgImg = 7, std::uint16_t bgImg = 3) {
        hub::Writer w;
        w.u64(guild_target(i));
        w.u64(ent(i).id);
        w.string(name);
        w.u16(fgImg);
        w.f32(1.0F); w.f32(0.5F); w.f32(0.25F); w.f32(1.0F);
        w.u16(bgImg);
        w.f32(0.1F); w.f32(0.2F); w.f32(0.3F); w.f32(1.0F);
        return w.data();
    }
};

using nlohmann::json;


std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

struct ParityHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::QuestData quests;
    std::unique_ptr<world::World> world;
    bool dataLoaded{false};

    ParityHost() {
        (void)store.open(":memory:");
        const std::filesystem::path dir = game_data_dir();
        const bool questsOk = quests.load((dir / "quest-data.json").string());
        const bool progressionOk = progression.load((dir / "progression-tables.json").string());
        const bool catalogOk = catalog.load((dir / "item-catalog.json").string());
        dataLoaded = questsOk && progressionOk && catalogOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.progressionTables = &progression;
        options.questData = &quests;
        world = std::make_unique<world::World>(clock, store, tables, options);
        // The admin routes run their commands on the world thread.
        world->start_thread(std::chrono::milliseconds(1));
    }
};

struct CreatedCharacter {
    int status{0};
    std::string id;
};

CreatedCharacter create_character(ParityHost& host, server::http::Router& router, const std::string& personaId,
                                  const std::string& name, const std::string& archetype) {
    state::AppearanceNames appearance;
    appearance.fill("none");
    appearance[state::kAppearanceGender] = "Male";
    service::HttpRequest request;
    request.method = "POST";
    request.host = "gateway.test";
    request.path = "/prod/game/worlds/" + state::local_world().worldId + "/characters";
    request.target = request.path;
    request.headers.emplace_back("x-nw-auth", encoding::local_jwt(json{{"personaId", personaId}}.dump()));
    state::MenuDocument document;
    document.name = name;
    document.appearance = appearance;
    document.backstory = archetype;
    document.worldId = state::local_world().worldId;
    request.body = json{{"Name", name}, {"CharacterCreationParams", state::make_menu_document(document)}}.dump();
    std::string route;
    const service::HttpResponse reply = router.dispatch(request, route);
    CreatedCharacter created;
    created.status = reply.status;
    if (reply.status == 200) {
        created.id = json::parse(reply.body)["Character"]["CharacterId"].get<std::string>();
    }
    return created;
}


std::vector<Fragment> wire(const FakeClient& client, std::uint32_t slot, std::uint32_t type, std::size_t from = 0) {
    std::vector<Fragment> found;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type != 8U) continue;
        for (const Record& record : read_bundle(client.got[i].body).records) {
            for (const Fragment& fragment : record.fragments) {
                if (fragment.slot == slot && fragment.type == type) found.push_back(fragment);
            }
        }
    }
    return found;
}

void p21t1_guild_refresh(const Options&) {
    ThreeCompanyFixture fx("P21T1B");
    fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Refresh Company"));
    for (std::size_t i = 0; i < 3; ++i) {
        // The fixture has the real player slice, so 2709 must name the objectives component.
        const auto* objectives = fx.slice.find_named(rep::kObjectivesComponentName);
        check(objectives != nullptr, "P21T1B: objectives component found in slice");
        if (objectives == nullptr) return;
        hub::Writer enable;
        enable.u64(fx.slice.target(fx.ent(i).id, *objectives));
        enable.u64(fx.ent(i).id);
        enable.size(36U);
        for (int k = 0; k < 36; ++k) enable.u8(k == 6 ? 0U : 1U);
        fx.send_guild(i, rep::kTypeObjectiveAutoPinning, enable.data());
    }
    fx.step();
    fx.step();

    for (const std::size_t i : {std::size_t{0}, std::size_t{1}}) { // A company member, then a player without a company.
        const auto initial = wire(*fx.c[i], 56U, 3147U);
        check(!initial.empty(), "P21T1B: the player received its initial 3147 on slot 56");

        std::size_t quiet = fx.c[i]->got.size();
        fx.step();
        check(wire(*fx.c[i], 56U, 3147U, quiet).empty(), "P21T1B: no unsolicited 3147 when nothing changed");

        for (int repeat = 0; repeat < 2; ++repeat) {
            std::array<std::size_t, 3> marks{};
            for (std::size_t j = 0; j < 3; ++j) marks[j] = fx.c[j]->got.size();
            fx.send_guild(i, 5492U, rep::write_guild_header_only(fx.guild_target(i), fx.ent(i).id));
            const auto resent = wire(*fx.c[i], 56U, 3147U, marks[i]);
            check(resent.size() == 1U, "P21T1B: each 5492 sends one full 3147 on slot 56 to the requester, also with no change");
            if (resent.size() == 1U && !initial.empty()) {
                check(resent[0].fields == initial.back().fields, "P21T1B: the resent 3147 has the same full guild snapshot");
                const auto members = field_of(resent[0], 1, 14);
                check(!members.empty(), "P21T1B: the resend includes the member list");
                const auto id = field_of(resent[0], 0, 0);
                const world::Company* company = fx.host->world.companies().find_by_member(fx.p[i].characterId);
                if (i == 0U) {
                    check(company != nullptr && id.size() == 16U && std::equal(id.begin(), id.end(), company->uuid.begin()),
                          "P21T1B: the member receives its company id");
                } else {
                    check(company == nullptr && id.size() == 16U && std::all_of(id.begin(), id.end(), [](std::uint8_t v) { return v == 0U; }),
                          "P21T1B: a player without a company receives the empty guild state");
                }
            }
            for (std::size_t j = 0; j < 3; ++j) {
                if (j != i) {
                    check(wire(*fx.c[j], 56U, 3147U, marks[j]).empty(), "P21T1B: other players do not receive the 3147 resend");
                }
            }
        }
    }

    const std::size_t mark = fx.c[0]->got.size();
    Bytes trailing = rep::write_guild_header_only(fx.guild_target(0), fx.ent(0).id);
    trailing.push_back(1U);
    fx.send_guild(0, 5492U, trailing);
    fx.send_guild(0, 5492U, rep::write_guild_header_only(fx.guild_target(1), fx.ent(1).id));
    fx.send_guild(0, 5492U, rep::write_guild_header_only(12345U, fx.ent(0).id));
    check(wire(*fx.c[0], 56U, 3147U, mark).empty(), "P21T1B: malformed requests and requests for another entity or unknown facet send no 3147");
}

std::size_t unlock_count(state::Store& store, const std::string& id) {
    const auto list = store.list_achievements(id);
    return static_cast<std::size_t>(std::count(list.begin(), list.end(), std::string("S_hearthhome")));
}

bool has_unlock(const world::Entity& e) {
    return std::binary_search(e.achievements.begin(), e.achievements.end(), 2050U);
}

bool sent_unlock(const FakeClient& client, std::size_t from = 0) {
    bool last = false;
    for (const Fragment& f : wire(client, 66U, 3210U, from)) {
        const auto value = field_of(f, 0, 0);
        hub::Reader r(value);
        (void)r.size();
        if (r.u8() != 0U) (void)r.size64();
        const std::uint32_t count = r.size();
        const auto bytes = r.raw(count);
        if (r.ok()) {
            last = bytes.size() > (2050U >> 3U) && (bytes[2050U >> 3U] & (1U << (2050U & 7U))) != 0U;
        }
    }
    return last;
}

void p21t2_creation(const Options&) {
    ParityHost host;
    check(host.dataLoaded, "P21T2: game data loads");
    check(host.world->ownership().achievement_bit("S_hearthhome") == std::optional<std::uint32_t>(2050U),
          "P21T2: S_hearthhome is achievement 2050");
    const std::filesystem::path dir = game_data_dir();
    gamedata::InteractionData interactions;
    check(interactions.load((dir / "interaction-data.json").string()), "P21T2: interaction data loads");
    bool gated = false;
    for (const auto& option : interactions.options()) {
        if (option.name == "OpenTradingPostOption" && option.action == 21 && option.requiredAchievement >= 0) {
            const auto& a = interactions.achievements()[static_cast<std::size_t>(option.requiredAchievement)];
            gated = a.id == "S_hearthhome" && a.index == 2050U && option.requiredLevel == 0U;
        }
    }
    check(gated, "P21T2: the real Trading Post interaction requires achievement 2050 and no level");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::register_gateway_routes(router, services);
    int n = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        (void)attempt;
        state::AccountOrigin origin{};
        const auto account = host.store.login_account("7656119800021900" + std::to_string(n), "New Trader", false, origin);
        check(account.has_value(), "P21T2: account");
        if (!account) return;
        const CreatedCharacter created = create_character(host, router, account->personaId, "FreshTrader" + std::to_string(n++), "Backstory1");
        check(created.status == 200, "P21T2: character creation through the gateway: " + std::to_string(created.status));
        check(unlock_count(host.store, created.id) == 1U, "P21T2: creation stores S_hearthhome once, before the first login");
    }
    host.world->stop_thread();
}

using namespace bags;
constexpr std::uint8_t kTradingPostTag = 1;
constexpr std::uint8_t kStoragePostTag = 2;
constexpr std::uint8_t kOpenTpRow = 1;
constexpr std::uint8_t kGatedStorageRow = 2;

struct TpShop : BagShop {
    TpShop() : BagShop(":memory:", false, true) {
        gamedata::InteractionOption takeAll = option_row("TakeAllOption", 28, true);
        gamedata::InteractionOption openTp = option_row("OpenTradingPostOption", 21, true);
        openTp.requiredAchievement = 0; // S_hearthhome
        gamedata::InteractionOption gatedStorage = option_row("OpenStorageOption", 26, true);
        gatedStorage.requiredAchievement = 1; // OtherAchievement (must stay enforced)

        gamedata::InteractionObject tp =
            object_of(kTradingPostTag, gamedata::InteractionKind::tradingPost, {101.0F, 200.0F, 30.0F}, {kOpenTpRow});
        tp.region = "Windsward";
        gamedata::InteractionObject shed =
            object_of(kStoragePostTag, gamedata::InteractionKind::storage, {102.0F, 200.0F, 30.0F}, {kOpenTpRow, kGatedStorageRow});
        shed.region = "Windsward";

        std::vector<gamedata::InteractionAchievement> achs{
            {"S_hearthhome", 2050},
            {"OtherAchievement", 2051},
        };
        if (!host.interactions.set({takeAll, openTp, gatedStorage}, achs, {tp, shed}, {bag_template()})) {
            throw std::runtime_error("P20M: failed to set interactions: " + host.interactions.error());
        }
        if (!host.interactions.set_loot_containers({{"personal", bag_container()}})) {
            throw std::runtime_error("P20M: failed to set loot containers");
        }
        host.catalog.set(bag_items());
    }
};


void p21t3_login_and_open(const Options&) {
    TpShop shop;
    check(unlock_count(shop.host.store, bags::kCharacterA) == 0U, "P21T3: existing character has no Trading Post unlock before login");
    check(shop.host.store.grant_achievements(bags::kCharacterA, {"OtherAchievement"}), "P21T3: give an unrelated achievement");
    shop.enter(false);
    world::Entity* a = shop.host.world.find_character(bags::kCharacterA);
    check(a != nullptr && has_unlock(*a), "P21T3: login grants achievement 2050");
    check(unlock_count(shop.host.store, bags::kCharacterA) == 1U, "P21T3: login persists the unlock");
    check(sent_unlock(shop.clientA), "P21T3: the client receives achievement bit 2050 in state 3210");
    if (a == nullptr) return;

    const auto before = shop.host.store.list_achievements(bags::kCharacterA);
    check(std::find(before.begin(), before.end(), "OtherAchievement") != before.end(), "P21T3: existing achievements are kept");

    std::size_t from = shop.clientA.got.size();
    shop.request(shop.clientA, bags::block_for(shop.host.interactions, kTradingPostTag, kOpenTpRow));
    shop.pass(100);
    check(bags::replies(shop.clientA, from) == std::vector<std::pair<unsigned, unsigned>>{{21U, 1U}},
          "P21T3: the character opens the Trading Post");
    check(shop.host.world.trading_post().has_open_post(bags::kCharacterA), "P21T3: Trading Post session is open");

    from = shop.clientA.got.size();
    hub::Writer search;
    search.u64(0x5750C0A700000001ULL);
    search.u64(a->id);
    search.u32(0U);
    const std::array<std::uint8_t, 16> lookup{9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2, 3, 4, 5, 6};
    search.raw(lookup);
    shop.send(shop.clientA, rep::kTypeSearchContracts, search.data());
    shop.pass(100);
    bool replied = false;
    for (std::size_t i = from; i < shop.clientA.got.size(); ++i) {
        replied = replied || shop.clientA.got[i].type == rep::kTypeOnSearchContracts;
    }
    check(replied, "P21T3: Trading Post search is answered");
    shop.end_block(shop.clientA);
    shop.pass(100);

    // Reconnect: the same character logs in again.
    shop.host.disconnect(shop.clientA.peer);
    shop.host.steps(4, {&shop.clientA});
    check(shop.host.world.find_character(bags::kCharacterA) == nullptr, "P21T3: disconnected character left the world");
    FakeClient again(27010);
    shop.host.enter(again, shop.a.registration());
    shop.host.steps(4, {&again});
    a = shop.host.world.find_character(bags::kCharacterA);
    check(a != nullptr && has_unlock(*a), "P21T3: the unlock is present after another login");
    check(shop.host.store.list_achievements(bags::kCharacterA) == before, "P21T3: repeated login changes no achievement");
    check(sent_unlock(again), "P21T3: the repeated login also sends achievement bit 2050");

    shop.host.disconnect(again.peer);
    shop.host.steps(4, {&again});
    // An older spelling is the same achievement and is not duplicated.
    check(shop.host.store.remove_achievements(bags::kCharacterA, {"S_hearthhome"}), "P21T3: remove the unlock");
    check(shop.host.store.grant_achievements(bags::kCharacterA, {"s_hearthhome"}), "P21T3: store a differently cased unlock");
    FakeClient third(27011);
    shop.host.enter(third, shop.a.registration());
    shop.host.steps(4, {&third});
    const auto thirdList = shop.host.store.list_achievements(bags::kCharacterA);
    check(unlock_count(shop.host.store, bags::kCharacterA) == 0U
              && std::count(thirdList.begin(), thirdList.end(), std::string("s_hearthhome")) == 1,
          "P21T3: a differently cased existing unlock is not duplicated");
}

} // namespace

std::vector<Case> phase21t_cases() {
    return {
        {"P21T1B", "Phase 21T-A: 5492 guild refresh resends 3147 to the requester", p21t1_guild_refresh},
        {"P21T2", "Phase 21T-A: character creation grants the Trading Post unlock 2050", p21t2_creation},
        {"P21T3", "Phase 21T-A: login grants the Trading Post unlock idempotently and the Trading Post opens", p21t3_login_and_open},
    };
}

} // namespace soulwarden::backend::tests
