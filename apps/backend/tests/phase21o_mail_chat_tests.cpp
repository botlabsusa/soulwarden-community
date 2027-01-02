// Phase 21O: in-game mail through chat (/mail commands, private replies on 293 channel 12, login and arrival notices).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/slice_ids.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/mail.h"
#include "world/mail_chat.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;
using world::MailChatKind;

Bytes chat_body(std::uint64_t target, std::uint64_t entity, std::uint32_t channel, const std::string& text) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(channel);
    w.string(text);
    w.string("");
    w.size(0);
    return w.data();
}

struct Line {
    std::uint32_t type{0};
    std::string senderId;
    std::string senderName;
    std::uint32_t channel{0};
    std::string text;
};

/** Two players in the world. Mail can be put in an inbox before its player enters. */
struct MailChatFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::array<std::unique_ptr<FakeClient>, 2> clients;
    std::array<Player, 2> players;
    std::array<std::size_t, 2> seen{};
    const gamedata::SliceIds::Component* component{nullptr};
    int chatSent{0};

    static std::string id(std::size_t i) { return "p21o-char-" + std::to_string(i); }
    static std::string name(std::size_t i) { return "MailPlayer" + std::to_string(i); }

    MailChatFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P21O: slice-ids.json loads");
        component = loaded ? slice.find_named(rep::kChatComponentName) : nullptr;
        check(component != nullptr, "P21O: the player slice has the Chat component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        for (std::size_t i = 0; i < clients.size(); ++i) {
            players[i] = add_player(host->store, "76561198000210" + std::string(1, static_cast<char>('a' + i)),
                                    "P21O " + std::to_string(i), id(i), name(i),
                                    state::WorldPosition{100.0F + static_cast<float>(i), 200.0F, 30.0F});
            clients[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(27300 + i));
        }
    }

    void enter(std::size_t i) {
        host->enter(*clients[i], players[i].registration());
        step();
    }

    void step() {
        host->steps(3, {clients[0].get(), clients[1].get()});
    }

    world::Entity& entity(std::size_t i) {
        return *host->world.find_character(id(i));
    }

    /** The chat rate limit is 5 lines per 5 s of wall time: wait for a new window after every 4 lines. */
    void pace() {
        if (chatSent > 0 && chatSent % 4 == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5200));
        }
        ++chatSent;
        host->advance(std::chrono::seconds(6));
    }

    void say(std::size_t from, const std::string& text, std::uint32_t channel = rep::kChatChannelGlobal) {
        pace();
        world::Entity& own = entity(from);
        const Bytes body = chat_body(component != nullptr ? slice.target(own.id, *component) : 0, own.id, channel, text);
        host->datagram(clients[from]->peer, clients[from]->component_message(rep::kTypeSendChatMessage, own.actor.bytes, body));
        step();
    }

    /** The chat lines (293) that player i got since the last call. */
    std::vector<Line> take(std::size_t i) {
        std::vector<Line> out;
        const auto& got = clients[i]->got;
        for (std::size_t n = seen[i]; n < got.size(); ++n) {
            if (got[n].type != rep::kTypeReceiveBatchedChatMessages) {
                continue;
            }
            hub::Reader r(got[n].body);
            (void)r.u64();
            (void)r.u64();
            (void)r.size();
            Line line;
            line.type = got[n].type;
            line.senderId = r.string();
            line.senderName = r.string();
            (void)r.u8();
            (void)r.string();
            line.channel = r.u32();
            line.text = r.string();
            out.push_back(line);
        }
        seen[i] = got.size();
        return out;
    }

    void clear() {
        step();
        (void)take(0);
        (void)take(1);
    }

    world::MailManager& mail() { return host->world.mail(); }
};

bool contains(const std::vector<Line>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const Line& l) { return l.text.find(part) != std::string::npos; });
}

bool contains_text(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

std::string join(const std::vector<Line>& lines) {
    std::string out;
    for (const Line& l : lines) {
        out += "[" + l.senderName + "/" + std::to_string(l.channel) + "] " + l.text + " | ";
    }
    return out;
}

std::vector<std::string> run(world::World& w, const std::string& character, const std::string& text) {
    return world::run_mail_chat(w, character, world::parse_mail_chat(text));
}

std::size_t inbox_size(world::MailManager& mail, const std::string& character) {
    return mail.snapshot_json(character).at("messages").size();
}

void p21o_parser(const Options&) {
    using world::parse_mail_chat;
    check(world::is_mail_chat_command("/mail") && world::is_mail_chat_command("  /MAIL list ") && world::is_mail_chat_command("/Mail 3"),
          "P21OP: /mail is recognized in any case, with leading spaces");
    check(!world::is_mail_chat_command("/mailbox") && !world::is_mail_chat_command("hello /mail") && !world::is_mail_chat_command("/dance"),
          "P21OP: /mailbox, plain text and emotes are not /mail commands");
    check(parse_mail_chat("hello").kind == MailChatKind::none && parse_mail_chat("/mailbox").kind == MailChatKind::none,
          "P21OP: a line that is not /mail parses as none");
    check(parse_mail_chat("/mail").kind == MailChatKind::list && parse_mail_chat(" /mail  ").kind == MailChatKind::list,
          "P21OP: /mail lists the mail");
    const auto read = parse_mail_chat("/mail 42");
    check(read.kind == MailChatKind::read && read.mailId == 42, "P21OP: /mail <id> reads a message");
    const auto claim = parse_mail_chat("/mail claim 7");
    check(claim.kind == MailChatKind::claim && claim.mailId == 7, "P21OP: /mail claim <id>");
    check(parse_mail_chat("/mail claimall").kind == MailChatKind::claimAll && parse_mail_chat("/mail claim all").kind == MailChatKind::claimAll
              && parse_mail_chat("/mail CLAIM ALL").kind == MailChatKind::claimAll,
          "P21OP: claimall and claim all");
    const auto send = parse_mail_chat("/mail send MailPlayer1 Hello there | Body text | with a bar");
    check(send.kind == MailChatKind::send && send.recipientName == "MailPlayer1" && send.subject == "Hello there"
              && send.body == "Body text | with a bar",
          "P21OP: /mail send <name> <subject> | <body>");
    const auto sendNoBody = parse_mail_chat("/mail send MailPlayer1 Only subject");
    check(sendNoBody.kind == MailChatKind::send && sendNoBody.subject == "Only subject" && sendNoBody.body.empty(),
          "P21OP: a send without a body is allowed");
    const auto del = parse_mail_chat("/mail delete 9");
    check(del.kind == MailChatKind::remove && del.mailId == 9, "P21OP: /mail delete <id>");
    check(parse_mail_chat("/mail help").kind == MailChatKind::help, "P21OP: /mail help");
    for (const char* bad : {"/mail claim", "/mail claim x", "/mail claim 0", "/mail delete", "/mail delete -3", "/mail send",
                            "/mail send MailPlayer1", "/mail send MailPlayer1 | body", "/mail 12 extra", "/mail 0", "/mail help me",
                            "/mail claimall now", "/mail frobnicate", "/mail 99999999999999999999999"}) {
        const auto cmd = parse_mail_chat(bad);
        check(cmd.kind == MailChatKind::invalid && !cmd.error.empty(), std::string("P21OP: bad input is invalid: ") + bad);
        check(world::is_mail_chat_command(bad), std::string("P21OP: bad /mail input is still a /mail command (never relayed): ") + bad);
    }
}

void p21o_not_relayed(const Options&) {
    MailChatFixture f;
    f.enter(0);
    f.enter(1);
    f.clear();

    f.say(0, "/mail");
    auto mine = f.take(0);
    auto other = f.take(1);
    check(!mine.empty() && contains(mine, "mailbox is empty"), "P21O: /mail answers the sender: " + join(mine));
    check(other.empty(), "P21O: /mail is not relayed to other players: " + join(other));
    bool allMail = !mine.empty();
    for (const Line& l : mine) {
        allMail = allMail && l.type == rep::kTypeReceiveBatchedChatMessages && l.channel == rep::kChatChannelSystem && l.senderName == "Mail";
    }
    check(allMail, "P21O: /mail replies go out as message 293 on channel 12 from Mail: " + join(mine));

    f.say(0, "/mail frobnicate");
    mine = f.take(0);
    other = f.take(1);
    check(!mine.empty() && other.empty(), "P21O: a bad /mail command is answered privately and not relayed: " + join(other));

    f.say(0, "hello everyone");
    mine = f.take(0);
    other = f.take(1);
    check(contains(mine, "hello everyone") && contains(other, "hello everyone"), "P21O: normal chat still relays");

    f.say(0, "/dance");
    mine = f.take(0);
    other = f.take(1);
    check(contains(other, "/dance"), "P21O: emotes still relay: " + join(other));

    f.say(0, "/mailbox");
    other = f.take(1);
    check(contains(other, "/mailbox"), "P21O: /mailbox is not a mail command and relays");
}

void p21o_claim_delete_rules(const Options&) {
    MailChatFixture f;
    f.enter(0);
    f.enter(1);
    world::World& w = f.host->world;
    auto& mail = f.mail();
    const auto gift = mail.send_system(MailChatFixture::id(0), "Soulwarden Post", "Gift", "Coins for you", 1500);
    const auto plain = mail.send_system(MailChatFixture::id(0), "Soulwarden Post", "Note", "No attachments");
    check(gift.ok && plain.ok, "P21O: setup mail delivered");

    auto lines = run(w, MailChatFixture::id(0), "/mail");
    check(contains_text(lines, "#" + std::to_string(gift.mailId)) && contains_text(lines, "[attachment]"), "P21O: /mail lists the messages");
    lines = run(w, MailChatFixture::id(0), "/mail " + std::to_string(gift.mailId));
    check(contains_text(lines, "Coins for you") && contains_text(lines, "unclaimed"), "P21O: /mail <id> reads the body and attachments");
    check(mail.snapshot_json(MailChatFixture::id(0)).at("unreadCount").get<int>() == 1, "P21O: reading marks the message read");

    lines = run(w, MailChatFixture::id(0), "/mail delete " + std::to_string(gift.mailId));
    check(contains_text(lines, "unclaimed attachments"), "P21O: delete is refused while attachments are unclaimed");
    check(inbox_size(mail, MailChatFixture::id(0)) == 2, "P21O: the refused delete keeps the message");

    lines = run(w, MailChatFixture::id(0), "/mail claim " + std::to_string(gift.mailId));
    check(contains_text(lines, "Claimed") && contains_text(lines, "15.00 coin"), "P21O: /mail claim <id> takes the attachments");
    lines = run(w, MailChatFixture::id(0), "/mail claim " + std::to_string(gift.mailId));
    check(contains_text(lines, "already claimed"), "P21O: a second claim is refused");
    lines = run(w, MailChatFixture::id(0), "/mail delete " + std::to_string(gift.mailId));
    check(contains_text(lines, "Deleted mail #" + std::to_string(gift.mailId)), "P21O: claimed mail deletes");
    lines = run(w, MailChatFixture::id(0), "/mail delete " + std::to_string(plain.mailId));
    check(contains_text(lines, "Deleted"), "P21O: mail without attachments deletes");
    check(inbox_size(mail, MailChatFixture::id(0)) == 0, "P21O: the inbox is empty after the deletes");
    lines = run(w, MailChatFixture::id(0), "/mail delete 999999");
    check(contains_text(lines, "No mail with that id"), "P21O: deleting an unknown id says so");

    check(mail.send_system(MailChatFixture::id(0), "Post", "A", "a", 100).ok && mail.send_system(MailChatFixture::id(0), "Post", "B", "b", 200).ok,
          "P21O: two mails with coin");
    lines = run(w, MailChatFixture::id(0), "/mail claim all");
    check(contains_text(lines, "Claimed attachments from 2 message(s)"), "P21O: /mail claim all takes every attachment");
    lines = run(w, MailChatFixture::id(0), "/mail claimall");
    check(contains_text(lines, "No attachments to claim"), "P21O: claimall with nothing left");

    lines = run(w, MailChatFixture::id(0), "/mail send " + MailChatFixture::name(1) + " Greetings | See you at the forge");
    check(contains_text(lines, "sent to " + MailChatFixture::name(1)), "P21O: /mail send delivers to a character by name");
    const auto snap = mail.snapshot_json(MailChatFixture::id(1));
    check(snap.at("messages").size() == 1 && snap.at("messages").at(0).at("subject") == "Greetings"
              && snap.at("messages").at(0).at("body") == "See you at the forge",
          "P21O: the recipient has the sent mail");
    lines = run(w, MailChatFixture::id(0), "/mail send NobodyHere Hi | x");
    check(contains_text(lines, "No character named NobodyHere"), "P21O: send to an unknown name fails");
    lines = run(w, MailChatFixture::id(0), "/mail send " + MailChatFixture::name(0) + " Self | x");
    check(contains_text(lines, "cannot send mail to yourself"), "P21O: send to yourself fails");
    lines = run(w, MailChatFixture::id(0), "/mail help");
    check(contains_text(lines, "/mail claimall") && contains_text(lines, "/mail delete <id>"), "P21O: /mail help lists the commands");
    lines = run(w, MailChatFixture::id(0), "/mail bogus");
    check(contains_text(lines, "Unknown mail command"), "P21O: bad input gets the usage hint");
}

void p21o_inbox_cap(const Options&) {
    MailChatFixture f;
    f.enter(0);
    f.enter(1);
    auto& mail = f.mail();
    for (int i = 0; i < 200; ++i) {
        check(mail.send_system(MailChatFixture::id(1), "Post", "Fill " + std::to_string(i), "x").ok, "P21O: fill the inbox");
    }
    check(inbox_size(mail, MailChatFixture::id(1)) == 200, "P21O: the inbox holds 200 messages");
    const auto lines = run(f.host->world, MailChatFixture::id(0), "/mail send " + MailChatFixture::name(1) + " One more | x");
    check(contains_text(lines, "mailbox is full"), "P21O: /mail send to a full inbox (200) is refused");
    check(inbox_size(mail, MailChatFixture::id(1)) == 200, "P21O: the full inbox stays at 200");
    const auto listed = run(f.host->world, MailChatFixture::id(1), "/mail");
    check(!listed.empty() && listed.front().find("200 message(s)") != std::string::npos, "P21O: /mail lists 200 messages");
}

void p21o_long_lines(const Options&) {
    std::string body;
    for (int i = 0; i < 160; ++i) {
        body += "word" + std::to_string(i) + " ";
    }
    body += "caf\xC3\xA9 ";
    for (int i = 0; i < 120; ++i) {
        body += "\xC3\xA9";
    }
    const auto split = world::split_mail_chat_lines({body, "short"});
    bool fits = split.size() > 3;
    std::string joined;
    for (const std::string& part : split) {
        fits = fits && part.size() <= 300;
        // No piece starts inside a UTF-8 sequence.
        fits = fits && (part.empty() || (static_cast<unsigned char>(part.front()) & 0xC0) != 0x80);
        joined += part;
    }
    check(fits, "P21O: long lines split into pieces of at most 300 bytes, never inside UTF-8");
    std::string squeezed = body;
    squeezed.erase(std::remove(squeezed.begin(), squeezed.end(), ' '), squeezed.end());
    joined.erase(std::remove(joined.begin(), joined.end(), ' '), joined.end());
    check(joined == squeezed + "short", "P21O: the split pieces keep all the text");

    MailChatFixture f;
    f.enter(0);
    const auto sent = f.mail().send_system(MailChatFixture::id(0), "Post", "Long", body);
    check(sent.ok, "P21O: long mail delivered");
    f.clear();
    f.say(0, "/mail " + std::to_string(sent.mailId));
    const auto got = f.take(0);
    bool eachFits = got.size() >= 4;
    for (const Line& l : got) {
        eachFits = eachFits && l.text.size() <= 300 && l.channel == rep::kChatChannelSystem;
    }
    check(eachFits, "P21O: reading a long mail sends several chat lines, each at most 300 bytes: " + std::to_string(got.size()));
    check(contains(got, "word159") && contains(got, "\xC3\xA9\xC3\xA9"), "P21O: the end of the long body arrives");
}

void p21o_login_notice(const Options&) {
    MailChatFixture f;
    check(f.mail().send_system(MailChatFixture::id(0), "Post", "Before login", "x").ok, "P21O: mail before login");
    check(f.mail().send_system(MailChatFixture::id(0), "Post", "Gift before login", "x", 500).ok, "P21O: mail with coin before login");
    f.enter(0);
    const auto got = f.take(0);
    check(contains(got, "You have 2 unread mail message(s) and 1 with unclaimed attachments. Type /mail to read your mail."),
          "P21O: login shows the unread mail count: " + join(got));
    for (const Line& l : got) {
        if (l.text.find("unread mail") != std::string::npos) {
            check(l.channel == rep::kChatChannelSystem && l.senderName == "Mail", "P21O: the login notice is 293 channel 12 from Mail");
        }
    }
    f.enter(1);
    const auto none = f.take(1);
    check(!contains(none, "unread mail"), "P21O: no login notice without unread mail: " + join(none));
    check(world::mail_login_notice(f.host->world, MailChatFixture::id(1)).empty(), "P21O: the login notice is empty for an empty inbox");
}

void p21o_arrival_notice(const Options&) {
    MailChatFixture f;
    f.enter(0);
    f.enter(1);
    f.clear();

    // Mail sent through the admin route.
    server::http::AdminAccess access;
    check(access.add("token-of-the-p21o-test-0123456789abcdef", "76561198000009001"), "P21O: admin token set");
    server::http::Services services{f.host->store, "127.0.0.1:32210", "test-version", "", f.host->tables, f.host->world};
    server::http::Router router;
    server::http::register_admin_routes(router, services, access);
    f.host->tick();
    service::HttpRequest request;
    request.method = "POST";
    request.path = "/admin/v1/mail";
    request.target = request.path;
    request.body = nlohmann::json{{"action", "send_system"}, {"recipientId", MailChatFixture::id(1)}, {"senderName", "Soulwarden Post"},
                                  {"subject", "Route gift"}, {"body", "From the route"}}
                       .dump();
    request.headers.emplace_back(server::http::kAdminTokenHeader, "token-of-the-p21o-test-0123456789abcdef");
    const service::HttpResponse response = server::http::handle_request(router, request);
    check(response.status == 200, "P21O: admin route mail send returns 200 (got " + std::to_string(response.status) + ")");
    f.step();
    const auto routed = f.take(1);
    check(contains(routed, "New mail #") && contains(routed, "from Soulwarden Post: Route gift"),
          "P21O: mail sent through the admin route sends the arrival notice: " + join(routed));
    for (const Line& l : routed) {
        if (l.text.find("New mail #") != std::string::npos) {
            check(l.channel == rep::kChatChannelSystem && l.senderName == "Mail" && l.type == rep::kTypeReceiveBatchedChatMessages,
                  "P21O: the arrival notice is message 293 on channel 12 from Mail");
        }
    }
    check(!contains(f.take(0), "New mail #"), "P21O: the arrival notice goes only to the recipient");

    // Mail sent by another player through /mail send.
    f.clear();
    f.say(0, "/mail send " + MailChatFixture::name(1) + " Hi | there");
    const auto sender = f.take(0);
    const auto recipient = f.take(1);
    check(contains(sender, "sent to " + MailChatFixture::name(1)), "P21O: the sender gets the confirmation: " + join(sender));
    check(contains(recipient, "New mail #") && contains(recipient, "from " + MailChatFixture::name(0) + ": Hi"),
          "P21O: the online recipient gets the arrival notice: " + join(recipient));
    check(!contains(recipient, "/mail send"), "P21O: the /mail send line is not relayed");
}

} // namespace

std::vector<Case> phase21o_mail_chat_cases() {
    return {
        {"P21OP", "Phase 21O: /mail chat command parser", p21o_parser},
        {"P21OR", "Phase 21O: /mail is never relayed, chat and emotes still relay, replies are 293 channel 12", p21o_not_relayed},
        {"P21OC", "Phase 21O: /mail read, claim, claimall, send, delete rules", p21o_claim_delete_rules},
        {"P21OL", "Phase 21O: the 200-message inbox cap through /mail", p21o_inbox_cap},
        {"P21OS", "Phase 21O: long mail bodies split across chat lines", p21o_long_lines},
        {"P21ON", "Phase 21O: unread mail notice at login", p21o_login_notice},
        {"P21OA", "Phase 21O: arrival notice for admin route and player mail", p21o_arrival_notice},
    };
}

} // namespace soulwarden::backend::tests
