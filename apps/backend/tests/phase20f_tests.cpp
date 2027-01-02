// Phase 20F-1: public chat (1291 -> 293) and the capture of unhandled social messages.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <unistd.h>

#include "gamedata/game_modes.h"
#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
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

Bytes chat_body(std::uint64_t target, std::uint64_t entity, std::uint32_t channel, const std::string& text,
                const std::string& recipient = "", std::uint32_t links = 0, bool writeLinks = true) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(channel);
    w.string(text);
    w.string(recipient);
    w.size(links);
    if (writeLinks) {
        w.zeros(static_cast<std::size_t>(links) * rep::kChatLinkSize);
    }
    return w.data();
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct CaptureFile {
    std::filesystem::path path;
    CaptureFile() {
        path = std::filesystem::temp_directory_path()
               / ("soulwarden-p20f-" + std::to_string(::getpid()) + "-"
                  + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".log");
        std::filesystem::remove(path);
        rep::configure_social_capture(path);
    }
    ~CaptureFile() {
        rep::configure_social_capture({});
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};

service::RepServerOptions chat_options(gamedata::SliceIds& slice) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    options.playerSlice = &slice;
    return options;
}

struct ChatFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::array<std::unique_ptr<FakeClient>, 4> clients;
    const gamedata::SliceIds::Component* component{nullptr};

    static std::string id(std::size_t i) {
        return "p20f-char-" + std::to_string(i);
    }
    static std::string name(std::size_t i) {
        return "ChatPlayer" + std::to_string(i);
    }

    ChatFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F: slice-ids.json loads");
        component = loaded ? slice.find_named(rep::kChatComponentName) : nullptr;
        check(component != nullptr, "P20F: the player slice has the Chat component");
        host = std::make_unique<ServerHost>(chat_options(slice));

        gamedata::GameMap map;
        map.id = "Test_Dungeon";
        map.mode = "Test_Dungeon";
        map.level = "nw_test_dungeon_00";
        map.terrain = "coatlicue/nw_test_dungeon_00";
        map.starts = {gamedata::ModeStart{state::WorldPosition{100.0F, 200.0F, 30.0F}, 90.0F}};
        map.nameKey = "@Test_Dungeon";
        map.name = "Test_Dungeon";
        map.recommendedLevel = 25;
        map.teamCapacity = 5;
        map.minGroupSize = 3;
        map.dungeon = true;
        map.timeoutSeconds = 600;
        check(host->gameModes.set({map}), "P20F: the test instance map is set");

        for (std::size_t i = 0; i < clients.size(); ++i) {
            const Player player = add_player(host->store, "76561198000206" + std::string(1, static_cast<char>('a' + i)),
                                             "P20F " + std::to_string(i), id(i), name(i), place(static_cast<float>(i)));
            clients[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(27200 + i));
            host->enter(*clients[i], player.registration());
        }
        step();
    }

    static state::WorldPosition place(float dx) {
        return state::WorldPosition{100.0F + dx, 200.0F, 30.0F};
    }

    void step() {
        host->steps(3, {clients[0].get(), clients[1].get(), clients[2].get(), clients[3].get()});
    }

    world::Entity& entity(std::size_t i) {
        return *host->world.find_character(id(i));
    }

    Bytes message(std::size_t from, std::uint32_t channel, const std::string& text, const std::string& recipient = "") {
        world::Entity& own = entity(from);
        return chat_body(component != nullptr ? slice.target(own.id, *component) : 0, own.id, channel, text, recipient);
    }

    void raw(std::size_t from, std::uint32_t type, const Bytes& body) {
        host->datagram(clients[from]->peer, clients[from]->component_message(type, entity(from).actor.bytes, body));
    }

    void say(std::size_t from, std::uint32_t channel, const std::string& text, const std::string& recipient = "") {
        raw(from, rep::kTypeSendChatMessage, message(from, channel, text, recipient));
    }

    std::array<std::size_t, 4> seen{};

    std::vector<Bytes> take(std::size_t i) {
        std::vector<Bytes> out;
        const auto& got = clients[i]->got;
        for (std::size_t n = seen[i]; n < got.size(); ++n) {
            if (got[n].type == rep::kTypeReceiveBatchedChatMessages || got[n].type == 4118) {
                out.push_back(got[n].body);
            }
        }
        seen[i] = got.size();
        return out;
    }

    void clear() {
        step();
        for (std::size_t i = 0; i < clients.size(); ++i) {
            (void)take(i);
        }
    }

    /** Checks one line for each receiver that is named, and nothing for the others. */
    void expect(std::size_t from, std::uint32_t channel, const std::string& text, std::array<bool, 4> receives, const std::string& label) {
        step();
        for (std::size_t i = 0; i < clients.size(); ++i) {
            const auto got = take(i);
            if (!receives[i]) {
                check(got.empty(), label + ": player " + std::to_string(i) + " gets nothing");
                continue;
            }
            const std::size_t expected = 1;
            check(got.size() == expected, label + ": player " + std::to_string(i) + " gets one line (got " + std::to_string(got.size()) + ")");
            if (got.size() != 1) {
                continue;
            }
            hub::Reader r(got[0]);
            const std::uint64_t target = r.u64();
            const std::uint64_t entityId = r.u64();
            const std::uint32_t count = r.size();
            const std::string senderId = r.string();
            const std::string senderName = r.string();
            (void)r.u8();
            const std::string recipient = r.string();
            const std::uint32_t gotChannel = r.u32();
            const std::string body = r.string();
            check(r.ok() && count == 1 && entityId == entity(i).id
                      && component != nullptr && target == slice.target(entity(i).id, *component),
                  label + ": the line names the Chat component of receiver " + std::to_string(i));
            check(senderId == id(from) && senderName == name(from) && recipient.empty() && gotChannel == channel && body == text,
                  label + ": sender id and name come from the sending session");
        }
    }

    void nothing(const std::string& label) {
        expect(0, 0, "", {false, false, false, false}, label);
    }
};

void p20f_parse(const Options&) {
    const Bytes good = chat_body(1, 2, rep::kChatChannelGlobal, "hello", "", 2);
    const auto parsed = rep::read_chat_send(good);
    check(parsed && parsed->target == 1 && parsed->entity == 2 && parsed->channel == rep::kChatChannelGlobal && parsed->body == "hello"
              && parsed->recipient.empty() && parsed->links.size() == 2,
          "P20FP: a valid 1291 with item links parses");
    bool allRejected = true;
    for (std::size_t n = 0; n < good.size(); ++n) {
        allRejected = allRejected && !rep::read_chat_send(std::span<const std::uint8_t>(good.data(), n));
    }
    check(allRejected, "P20FP: every truncation is rejected");
    Bytes trailing = good;
    trailing.push_back(0);
    check(!rep::read_chat_send(trailing), "P20FP: trailing bytes are rejected");
    check(rep::read_chat_send(chat_body(1, 2, 2, std::string(320, 'a'))).has_value(), "P20FP: 320 bytes are accepted");
    check(!rep::read_chat_send(chat_body(1, 2, 2, std::string(321, 'a'))), "P20FP: 321 bytes are rejected");
    check(!rep::read_chat_send(chat_body(1, 2, 2, "")), "P20FP: an empty line is rejected");
    check(!rep::read_chat_send(chat_body(1, 2, 11, "hi", std::string(17, 'b'))), "P20FP: a recipient over 16 bytes is rejected");
    check(!rep::read_chat_send(chat_body(1, 2, 2, "hi", "", 21)), "P20FP: 21 item links are rejected");
    check(!rep::read_chat_send(chat_body(1, 2, 2, "hi", "", 0xFFFFFFFFU, false)), "P20FP: a huge item link count is rejected");

    hub::Writer huge;
    huge.u64(1);
    huge.u64(2);
    huge.u32(2);
    huge.size(0xFFFFFFFFU);
    check(!rep::read_chat_send(huge.data()), "P20FP: a string length beyond the message is rejected");

    const Bytes out = rep::write_chat_batch(3, 4, "id", "Name", 2, "hi");
    Bytes expected;
    // Independent byte layout of one 293 line.
    const auto be = [&](std::uint64_t value, int count) {
        for (int i = count - 1; i >= 0; --i) {
            expected.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
        }
    };
    const auto str = [&](const std::string& s) {
        expected.push_back(static_cast<std::uint8_t>(s.size()));
        expected.insert(expected.end(), s.begin(), s.end());
    };
    be(3, 8);
    be(4, 8);
    expected.push_back(1);
    str("id");
    str("Name");
    expected.push_back(2);
    str("");
    be(2, 4);
    str("hi");
    str("");
    expected.insert(expected.end(), 5, 0);
    expected.push_back(0);
    be(0xFFFFFFFFU, 4);
    str("");
    expected.push_back(1);
    expected.push_back(3);
    check(out == expected, "P20FP: 293 has the expected wire layout");
}

void p20f_relay(const Options&) {
    ChatFixture f;
    f.clear();
    f.say(0, rep::kChatChannelGlobal, "global hello");
    f.expect(0, rep::kChatChannelGlobal, "global hello", {true, true, true, true}, "P20FR global");

    check(f.host->world.set_position(f.entity(1).id, ChatFixture::place(100.0F), false), "P20FR: player 1 moves to 100 m");
    check(f.host->world.set_position(f.entity(2).id, ChatFixture::place(101.0F), false), "P20FR: player 2 moves to 101 m");
    const auto entered = f.host->world.instances().enter(ChatFixture::id(3), "Test_Dungeon");
    check(entered.error == world::InstanceError::none && entered.instance.has_value(), "P20FR: player 3 enters an instance");
    f.clear();

    f.say(0, rep::kChatChannelArea, "area hello");
    f.expect(0, rep::kChatChannelArea, "area hello", {true, true, false, false}, "P20FR area in the main world");

    f.say(0, rep::kChatChannelGlobal, std::string(320, 'g'));
    f.expect(0, rep::kChatChannelGlobal, std::string(320, 'g'), {true, true, true, true}, "P20FR global across spaces");

    if (entered.instance) {
        const auto joined = f.host->world.instances().enter(ChatFixture::id(2), "Test_Dungeon", entered.instance->id);
        check(joined.error == world::InstanceError::none, "P20FR: player 2 joins the instance");
        const auto other = f.host->world.instances().enter(ChatFixture::id(1), "Test_Dungeon");
        check(other.error == world::InstanceError::none, "P20FR: player 1 enters another instance");
        f.clear();
        f.say(3, rep::kChatChannelArea, "inside");
        f.expect(3, rep::kChatChannelArea, "inside", {false, false, true, true}, "P20FR area inside one instance");
    }

    f.host->disconnect(f.clients[0]->peer);
    f.step();
    for (std::size_t i = 0; i < f.clients.size(); ++i) {
        (void)f.take(i);
    }
    f.say(3, rep::kChatChannelGlobal, "after leave");
    f.step();
    check(f.take(3).size() == 1 && f.take(2).size() == 1 && f.take(1).size() == 1, "P20FR: global chat still reaches the online players");
}

void p20f_dropped(const Options&) {
    CaptureFile capture;
    ChatFixture f;
    f.clear();

    // Phase 21A: addressed whispers are relayed (tested in P21A1/P21A2); an unaddressed whisper is dropped.
    f.say(0, rep::kChatChannelWhisper, "secret whisper");
    f.nothing("P20FD unaddressed whisper");

    for (std::uint32_t channel = 0; channel <= 22; ++channel) {
        if (!rep::chat_channel_is_public(channel)) {
            f.say(0, channel, "unsupported");
        }
    }
    f.say(0, 0xFFFFFFFFU, "unknown channel");
    f.say(0, rep::kChatChannelGlobal, "addressed", ChatFixture::name(1));
    f.nothing("P20FD other channels");

    const Bytes good = f.message(0, rep::kChatChannelGlobal, "valid");
    for (std::size_t n = 0; n < good.size(); ++n) {
        f.raw(0, rep::kTypeSendChatMessage, Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)));
    }
    Bytes extra = good;
    extra.push_back('x');
    f.raw(0, rep::kTypeSendChatMessage, extra);
    f.say(0, rep::kChatChannelGlobal, std::string(321, 'x'));
    f.say(0, rep::kChatChannelGlobal, "");
    f.say(0, rep::kChatChannelGlobal, std::string("bad\0text", 8));
    f.nothing("P20FD malformed and overlong lines");

    // A payload that claims the facet of another player.
    f.raw(0, rep::kTypeSendChatMessage, f.message(1, rep::kChatChannelGlobal, "forged"));
    f.nothing("P20FD forged sender facet");

    // The same route, with the chat of the sender's entity but another component.
    Bytes wrongComponent = good;
    wrongComponent[7] ^= 1;
    f.raw(0, rep::kTypeSendChatMessage, wrongComponent);
    f.nothing("P20FD wrong component");

    f.raw(1, 5235, Bytes(16, 0x5A)); // WhisperPlayerComponentServerFacet_RequestStartWhisper
    f.step();
    check(!std::filesystem::exists(capture.path), "P20FD: whispers, dropped channels and malformed chat are not captured");

    f.say(0, rep::kChatChannelGlobal, "still works");
    f.expect(0, rep::kChatChannelGlobal, "still works", {true, true, true, true}, "P20FD public line after dropped ones");
}

void p20f_rate(const Options&) {
    rep::ChatRateLimit limit;
    const auto start = std::chrono::steady_clock::time_point{} + std::chrono::seconds(10);
    bool first = true;
    for (std::size_t i = 0; i < rep::kChatRateCount; ++i) {
        first = limit.allow(start) && first;
    }
    check(first, "P20FL: five lines in one window are allowed");
    check(!limit.allow(start + std::chrono::milliseconds(4999)), "P20FL: the sixth line is refused");
    check(limit.allow(start + std::chrono::seconds(5)), "P20FL: a line is allowed after the window");

    ChatFixture f;
    f.clear();
    for (int i = 0; i < 6; ++i) {
        f.say(0, rep::kChatChannelGlobal, "line " + std::to_string(i));
        f.step();
    }
    f.say(1, rep::kChatChannelGlobal, "other player");
    f.step();
    for (std::size_t i = 0; i < f.clients.size(); ++i) {
        check(f.take(i).size() == 6, "P20FL: player " + std::to_string(i) + " gets five lines of player 0 and one of player 1");
    }
}

void p20f_capture(const Options&) {
    CaptureFile capture;
    ChatFixture f;
    f.clear();
    f.raw(0, 227, Bytes{1, 2, 3, 0xAB});
    f.raw(0, 2340, Bytes{4, 5});
    f.raw(0, 3404, Bytes(16, 0));
    f.raw(0, 3406, Bytes{6});
    f.raw(0, 3407, Bytes(600, 7));
    f.raw(0, 60000, Bytes{8, 8, 8});
    f.raw(0, 5235, Bytes{9, 9});
    f.step();
    const std::string text = read_file(capture.path);
    std::size_t lines = 0;
    for (const char c : text) {
        lines += c == '\n' ? 1 : 0;
    }
    check(lines == 3, "P20FC: three remaining unhandled social messages are captured (3404/3406 handled in Phase 21E; got " + std::to_string(lines) + ")");
    check(text.find("type 227 bytes 4 hex 010203ab\n") != std::string::npos, "P20FC: the captured line has the type, size and bytes");
    check(text.find("type 60000") == std::string::npos && text.find("type 5235") == std::string::npos,
          "P20FC: unknown types and whispers are not captured");
    check(text.find("...") != std::string::npos && text.size() < 1500, "P20FC: each captured payload is limited to 256 bytes");
    std::error_code error;
    const auto perms = std::filesystem::status(capture.path, error).permissions();
    check(!error && perms == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write),
          "P20FC: the capture file is readable and writable by its owner only");

    rep::capture_social_message(1291, f.message(0, rep::kChatChannelWhisper, "secret", "ChatPlayer1"));
    for (const std::uint32_t login : {1U, 19U, 20U}) {
        check(!rep::social_capture_type(login), "P20FC: registration type " + std::to_string(login) + " is not a capture type");
    }
    check(read_file(capture.path) == text, "P20FC: the capture writer itself refuses a whisper");

    rep::configure_social_capture({});
    f.raw(0, 227, Bytes{1});
    f.step();
    check(read_file(capture.path) == text, "P20FC: disabled capture writes nothing");

    rep::configure_social_capture(capture.path);
    std::filesystem::resize_file(capture.path, rep::kSocialCaptureFileLimit);
    f.raw(0, 227, Bytes{1});
    f.step();
    check(std::filesystem::file_size(capture.path) == rep::kSocialCaptureFileLimit, "P20FC: the capture file stops at its size limit");

    const char* before = std::getenv("SOULWARDEN_SOCIAL_CAPTURE");
    const bool had = before != nullptr;
    const std::string saved = had ? before : "";
    ::unsetenv("SOULWARDEN_SOCIAL_CAPTURE");
    check(rep::social_capture_enabled_by_env(), "P20FC: capture is on by default for the backend");
    ::setenv("SOULWARDEN_SOCIAL_CAPTURE", "0", 1);
    check(!rep::social_capture_enabled_by_env(), "P20FC: SOULWARDEN_SOCIAL_CAPTURE=0 turns capture off");
    if (had) {
        ::setenv("SOULWARDEN_SOCIAL_CAPTURE", saved.c_str(), 1);
    } else {
        ::unsetenv("SOULWARDEN_SOCIAL_CAPTURE");
    }
}

} // namespace

std::vector<Case> phase20f_cases() {
    return {
        {"P20FP", "Phase 20F-1: chat 1291 parser, malformed input, and the 293 layout", p20f_parse},
        {"P20FR", "Phase 20F-1: global and area chat relay, range and instances", p20f_relay},
        {"P20FD", "Phase 20F-1: whispers, other channels, malformed and forged chat are dropped", p20f_dropped},
        {"P20FL", "Phase 20F-1: per-session chat rate limit", p20f_rate},
        {"P20FC", "Phase 20F-1: capture of unhandled social messages only", p20f_capture},
    };
}

} // namespace soulwarden::backend::tests
