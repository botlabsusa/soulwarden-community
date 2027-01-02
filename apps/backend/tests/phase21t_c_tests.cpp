// Phase 21T-C: opt-in duels through chat commands.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/combat.h"
#include "world/duels.h"
#include "world/factions.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

struct Line {
    std::string sender;
    std::uint32_t channel{0};
    std::string text;
};

struct DuelFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::array<std::unique_ptr<FakeClient>, 4> clients;
    std::array<Player, 4> players;
    std::array<std::size_t, 4> seen{};
    const gamedata::SliceIds::Component* component{nullptr};
    int left{-1};

    static std::string id(std::size_t i) { return "p21tc-char-" + std::to_string(i); }
    static std::string name(std::size_t i) {
        static const std::array<const char*, 4> names{"DuelAlpha", "Duel Bravo", "DuelCharlie", "DuelDelta"};
        return names.at(i);
    }

    DuelFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "duel test: slice-ids.json loads");
        component = loaded ? slice.find_named(rep::kChatComponentName) : nullptr;
        check(component != nullptr, "duel test: the player slice has the Chat component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        check(host->combat.load((dir / "combat-tables.json").string()), "duel test: combat-tables.json loads");
        for (std::size_t i = 0; i < clients.size(); ++i) {
            players[i] = add_player(host->store, "76561198000230" + std::string(1, static_cast<char>('a' + i)),
                                    "P21TC " + std::to_string(i), id(i), name(i),
                                    state::WorldPosition{5000.0F + static_cast<float>(i), 5000.0F, 50.0F});
            clients[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(27400 + i));
            host->enter(*clients[i], players[i].registration());
        }
        step();
        for (std::size_t i = 0; i < clients.size(); ++i) {
            e(i).position = state::WorldPosition{5000.0F + static_cast<float>(i), 5000.0F, 50.0F};
            e(i).faction.pvpFlag = false;
            e(i).faction.ffaFlag = false;
            e(i).faction.pvpMatchTeam = 0;
        }
        clear();
    }

    void step() {
        if (left == 1) {
            host->steps(3, {clients[0].get(), clients[2].get(), clients[3].get()});
        } else {
            host->steps(3, {clients[0].get(), clients[1].get(), clients[2].get(), clients[3].get()});
        }
    }

    world::Entity& e(std::size_t i) { return *host->world.find_character(id(i)); }
    world::World& w() { return host->world; }

    /** Sends message 1291, as the game client does. */
    void say(std::size_t from, const std::string& text, std::uint32_t channel = rep::kChatChannelGlobal,
             const std::string& recipient = {}) {
        world::Entity& own = e(from);
        hub::Writer writer;
        writer.u64(component != nullptr ? slice.target(own.id, *component) : 0);
        writer.u64(own.id);
        writer.u32(channel);
        writer.string(text);
        writer.string(recipient);
        writer.size(0);
        const Bytes body = writer.data();
        host->datagram(clients[from]->peer, clients[from]->component_message(rep::kTypeSendChatMessage, own.actor.bytes, body));
        step();
    }

    /** Runs a duel command without using the chat rate limit. */
    void cmd(std::size_t from, const std::string& text) {
        w().duels().command(id(from), text);
        step();
    }

    void pass(std::chrono::milliseconds time) {
        host->advance(time);
        step();
    }

    void start(std::size_t a = 0, std::size_t b = 1) {
        cmd(a, "/duel " + name(b));
        cmd(b, "/duel accept");
        pass(std::chrono::seconds(5));
    }

    std::vector<Line> take(std::size_t i) {
        std::vector<Line> out;
        const auto& got = clients[i]->got;
        for (std::size_t n = seen[i]; n < got.size(); ++n) {
            if (got[n].type != rep::kTypeReceiveBatchedChatMessages) continue;
            hub::Reader r(got[n].body);
            (void)r.u64();
            (void)r.u64();
            (void)r.size();
            Line line;
            (void)r.string();
            line.sender = r.string();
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
        for (std::size_t i = 0; i < clients.size(); ++i) (void)take(i);
    }

    bool hostile(std::size_t a, std::size_t b) {
        return world::Factions::are_hostile(e(a), e(b));
    }

    world::HitResult hit(std::size_t a, std::size_t b, float amount) {
        return w().combat().strike_amount(e(a), e(b), amount, "Slash", "duel test");
    }
};

bool duel_notice(const std::vector<Line>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const Line& l) {
        return l.sender == "Duel" && l.channel == 12 && l.text.find(part) != std::string::npos;
    });
}

bool any_text(const std::vector<Line>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const Line& l) { return l.text.find(part) != std::string::npos; });
}

bool has_duel(const std::vector<Line>& lines) {
    return std::any_of(lines.begin(), lines.end(), [](const Line& l) { return l.sender == "Duel"; });
}

void p21t10_commands(const Options&) {
    DuelFixture f;
    check(world::is_duel_chat_command("/duel") && world::is_duel_chat_command("  /DUEL help ")
              && world::is_duel_chat_command("/Duel accept"),
          "P21T10: /duel is recognized in any case");
    check(!world::is_duel_chat_command("/duelist") && !world::is_duel_chat_command("hello /duel")
              && !world::is_duel_chat_command("/mail"),
          "P21T10: other text is not a /duel command");

    f.say(0, "/duel help");
    auto a = f.take(0);
    check(duel_notice(a, "/duel <name>") && duel_notice(a, "/duel accept") && duel_notice(a, "/duel cancel"),
          "P21T10: help comes as 293 on channel 12 from Duel");

    f.say(0, "/duel DuelAlpha");
    check(duel_notice(f.take(0), "cannot duel yourself"), "P21T10: self challenge is refused");
    f.say(0, "/duel Nobody");
    check(duel_notice(f.take(0), "offline or does not exist"), "P21T10: unknown player is refused");
    f.say(0, "/duel duel bravo");
    check(f.w().duels().requests().size() == 1, "P21T10: challenge accepts a name with spaces, in any case");
    check(duel_notice(f.take(1), "DuelAlpha challenges you"), "P21T10: the challenged player gets the request");
    f.say(0, "/duel cancel");
    check(f.w().duels().requests().empty() && duel_notice(f.take(1), "cancelled"), "P21T10: /duel cancel withdraws the request");

    f.say(1, "/duel help", rep::kChatChannelWhisper, f.name(0));
    check(duel_notice(f.take(1), "Duels:"), "P21T10: a whispered /duel command is intercepted");
    check(!any_text(f.take(0), "/duel"), "P21T10: the whisper recipient gets no command");
    const auto c = f.take(2);
    check(!any_text(c, "/duel") && !has_duel(c), "P21T10: commands and private notices do not reach other players");
    check(!world::kEnableDuelClientReplication, "P21T10: unconfirmed client duel replication is off");
    for (std::size_t i = 0; i < 4; ++i) {
        check(!f.e(i).faction.pvpFlag, "P21T10: commands do not change the PvP flag");
    }
}

void p21t11_request_accept_decline(const Options&) {
    DuelFixture f;
    f.say(0, "/duel Duel Bravo");
    f.say(1, "/duel decline");
    check(f.w().duels().requests().empty() && f.w().duels().active().empty(), "P21T11: decline removes the request");
    check(duel_notice(f.take(0), "declined"), "P21T11: the challenger learns of the decline");

    f.say(1, "/duel accept");
    check(duel_notice(f.take(1), "no pending duel request") && f.w().duels().active().empty(),
          "P21T11: a declined request cannot be accepted");

    f.say(0, "/duel Duel Bravo");
    f.say(2, "/duel accept");
    check(f.w().duels().active().empty() && f.w().duels().requests().size() == 1,
          "P21T11: another player cannot accept the request");
    f.clear();
    f.say(1, "/DUEL ACCEPT");
    check(f.w().duels().active().size() == 1 && f.w().duels().requests().empty(), "P21T11: accept creates the duel");
    check(duel_notice(f.take(0), "starts in 5") && duel_notice(f.take(1), "starts in 5"),
          "P21T11: both players get the 5 s countdown");
    f.pass(std::chrono::seconds(1));
    check(duel_notice(f.take(0), "Duel starts in"), "P21T11: countdown continues");
    f.pass(std::chrono::seconds(3));
    check(!f.hostile(0, 1) && !f.hostile(1, 0), "P21T11: no hostility before 5 s");
    f.pass(std::chrono::seconds(1));
    check(f.hostile(0, 1) && f.hostile(1, 0), "P21T11: the fight starts after 5 s");
    check(duel_notice(f.take(0), "Fight!") && duel_notice(f.take(1), "Fight!"), "P21T11: both players are told the fight began");

    f.cmd(0, "/duel DuelCharlie");
    check(f.w().duels().requests().empty(), "P21T11: a player in a duel cannot challenge someone else");
    f.cmd(1, "/duel cancel");
    check(f.w().duels().active().empty() && !f.hostile(0, 1), "P21T11: cancelling an active duel ends it");
    check(duel_notice(f.take(0), "DuelAlpha wins"), "P21T11: cancelling an active duel forfeits it");

    f.cmd(0, "/duel Duel Bravo");
    f.cmd(1, "/duel accept");
    f.cmd(0, "/duel cancel");
    check(f.w().duels().active().empty() && f.e(0).duelId == 0 && f.e(1).duelId == 0,
          "P21T11: cancelling during the countdown ends it");
}

void p21t12_request_expiry(const Options&) {
    DuelFixture f;
    f.cmd(0, "/duel Duel Bravo");
    f.clear();
    f.pass(std::chrono::seconds(29));
    check(f.w().duels().requests().size() == 1, "P21T12: request remains before 30 s");
    f.pass(std::chrono::seconds(1));
    check(f.w().duels().requests().empty(), "P21T12: request expires after 30 s");
    check(duel_notice(f.take(0), "expired") && duel_notice(f.take(1), "expired"), "P21T12: both players learn of the expiry");
    f.say(1, "/duel accept");
    check(f.w().duels().active().empty() && !f.hostile(0, 1), "P21T12: an expired request cannot start a duel");

    f.cmd(0, "/duel Duel Bravo");
    f.host->advance(std::chrono::seconds(31));
    f.w().duels().command(f.id(1), "/duel accept");
    check(f.w().duels().active().empty(), "P21T12: late acceptance before a tick is refused");
}

void p21t13_hostility(const Options&) {
    DuelFixture f;
    f.e(2).faction.pvpFlag = true;
    f.e(2).faction.ffaFlag = true;
    f.e(0).faction.faction = 1;
    f.e(2).faction.faction = 2;
    f.e(3).faction.faction = 1;

    f.cmd(0, "/duel Duel Bravo");
    check(!f.hostile(0, 1), "P21T13: a request alone does not make players hostile");
    f.cmd(1, "/duel accept");
    f.pass(std::chrono::seconds(5));
    check(f.hostile(0, 1) && f.hostile(1, 0) && f.w().factions().can_attack_player(f.e(0), f.e(1))
              && f.w().factions().can_attack_player(f.e(1), f.e(0)),
          "P21T13: the duel pair is hostile without PvP flags");
    check(!f.e(0).faction.pvpFlag && !f.e(1).faction.pvpFlag, "P21T13: the duel does not set PvP flags");

    const float before = f.e(1).vitals.health;
    const auto first = f.hit(0, 1, 40.0F);
    check(first.verdict == world::HitVerdict::accepted && f.e(1).vitals.health < before, "P21T13: duel hit does damage");

    for (std::size_t duelist = 0; duelist < 2; ++duelist) {
        for (std::size_t third = 2; third < 4; ++third) {
            const std::string pair = std::to_string(duelist) + "/" + std::to_string(third);
            check(!f.hostile(duelist, third) && !f.hostile(third, duelist), "P21T13: third party is not hostile " + pair);
            const float hpThird = f.e(third).vitals.health;
            const float hpDuelist = f.e(duelist).vitals.health;
            check(f.hit(duelist, third, 100000.0F).verdict == world::HitVerdict::immune
                      && f.hit(third, duelist, 100000.0F).verdict == world::HitVerdict::immune
                      && f.e(third).vitals.health == hpThird && f.e(duelist).vitals.health == hpDuelist,
                  "P21T13: third party and duelist cannot damage each other " + pair);
        }
    }
    check(!f.hostile(2, 3) && !f.hostile(3, 2), "P21T13: unflagged bystander stays immune to a flagged player");

    // Existing open-world rules still apply between a duelist and a third party.
    f.e(0).faction.pvpFlag = true;
    check(f.hostile(0, 2) && f.hostile(2, 0), "P21T13: flagged duelist keeps normal PvP with a flagged third party");
    check(!f.hostile(0, 3) && !f.hostile(3, 0) && !f.hostile(1, 2), "P21T13: other unflagged players remain immune");
    f.e(0).faction.pvpFlag = false;

    // Two flagged opponents stop fighting when the countdown is running.
    f.cmd(1, "/duel cancel");
    check(!f.hostile(0, 1) && !f.hostile(1, 0), "P21T13: the pair is immune again after the duel");
    const float after = f.e(1).vitals.health;
    check(f.hit(0, 1, 40.0F).verdict == world::HitVerdict::immune && f.e(1).vitals.health == after,
          "P21T13: after the duel the former opponent cannot deal damage");

    f.e(0).faction.pvpFlag = true;
    f.e(2).faction.pvpFlag = true;
    f.cmd(0, "/duel DuelCharlie");
    f.cmd(2, "/duel accept");
    check(!f.hostile(0, 2), "P21T13: flagged opponents wait for the countdown");
    f.cmd(0, "/duel cancel");
    check(f.hostile(0, 2) && f.e(0).faction.pvpFlag && f.e(2).faction.pvpFlag,
          "P21T13: ending the duel restores the previous flagged relationship");

    f.e(3).space = f.e(0).space + 1;
    f.start(0, 1);
    check(!f.hostile(0, 3) && !f.hostile(0, 0), "P21T13: different spaces and self remain non-hostile");
}

void p21t14_lethal(const Options&) {
    DuelFixture f;
    f.start();
    const auto deaths = f.e(1).life.deaths;
    const auto xp = f.e(0).faction.pvpXp;
    const auto salt = f.e(0).faction.azothSalt;
    f.clear();
    const auto result = f.hit(0, 1, f.e(1).vitals.health + 100000.0F);
    f.step();
    check(result.verdict == world::HitVerdict::accepted && !result.killed, "P21T14: the lethal hit is accepted but does not kill");
    check(!f.e(1).life.dead && f.e(1).vitals.health == 1.0F && f.e(1).life.deaths == deaths,
          "P21T14: the loser lives with 1 HP");
    check(f.w().duels().active().empty() && !f.hostile(0, 1) && !f.hostile(1, 0), "P21T14: the lethal hit ends the duel");
    check(duel_notice(f.take(0), "DuelAlpha wins the duel against Duel Bravo")
              && duel_notice(f.take(1), "DuelAlpha wins the duel against Duel Bravo"),
          "P21T14: both players learn the winner");
    check(!has_duel(f.take(2)), "P21T14: the result is private to the participants");
    check(f.e(0).faction.pvpXp == xp && f.e(0).faction.azothSalt == salt, "P21T14: no PvP kill credit");

    // Damage over time from the opponent also ends a duel without death.
    f.e(0).vitals.health = f.e(0).vitals.healthMax;
    f.e(1).vitals.health = f.e(1).vitals.healthMax;
    f.start();
    gamedata::StatusRow row;
    world::DamageSource source;
    source.attacker = f.e(0).id;
    f.w().health().status_damage(f.e(1), 5.0F, row, source);
    f.w().health().status_damage(f.e(1), f.e(1).vitals.health + 1000.0F, row, source);
    check(f.w().duels().active().empty() && !f.e(1).life.dead && f.e(1).vitals.health > 0.0F,
          "P21T14: lethal damage over time ends the duel without death");

    // Outside a duel, existing death behavior remains.
    const auto normal = f.w().health().hurt(f.id(3), f.e(3).vitals.health + 1000.0F);
    check(normal.died && f.e(3).life.dead, "P21T14: outside a duel, lethal damage still causes death");
}

void p21t15_radius(const Options&) {
    DuelFixture f;
    f.e(2).position.x = 5200.0F;
    f.cmd(0, "/duel DuelCharlie");
    check(f.w().duels().requests().empty(), "P21T15: a distant player cannot be challenged");

    f.start();
    check(f.w().duels().active().size() == 1, "P21T15: duel started");
    if (f.w().duels().active().empty()) return;
    const auto center = f.w().duels().active().front().center;
    f.e(1).position = center;
    f.e(1).position.x += 49.0F;
    f.step();
    check(f.w().duels().active().size() == 1, "P21T15: 49 m from the start is still inside");
    f.clear();
    f.e(1).position.x = center.x + 51.0F;
    f.step();
    check(f.w().duels().active().empty() && !f.hostile(0, 1), "P21T15: leaving 50 m ends the duel");
    check(duel_notice(f.take(0), "DuelAlpha wins") && duel_notice(f.take(1), "left the duel area"),
          "P21T15: both players learn that leaving loses");

    f.e(1).position = f.e(0).position;
    f.start();
    f.e(0).space += 1;
    f.step();
    check(f.w().duels().active().empty(), "P21T15: changing space ends the duel");
}

void p21t16_logout(const Options&) {
    DuelFixture f;
    f.start();
    f.clear();
    const auto owner = f.e(1).owner;
    check(f.w().leave(owner), "P21T16: player leaves the world");
    f.left = 1;
    f.step();
    check(f.w().duels().active().empty() && f.e(0).duelId == 0, "P21T16: logout ends the duel");
    check(duel_notice(f.take(0), "DuelAlpha wins the duel against Duel Bravo: Duel Bravo logged out"),
          "P21T16: the remaining player wins");

    f.cmd(2, "/duel DuelDelta");
    check(f.w().duels().requests().size() == 1, "P21T16: another request is pending");
    f.host->disconnect(f.clients[2]->peer);
    f.host->steps(3, {f.clients[0].get(), f.clients[3].get()});
    check(f.w().duels().requests().empty(), "P21T16: disconnect removes pending requests");
}

void p21t17_timeout(const Options&) {
    DuelFixture f;
    f.start();
    f.clear();
    for (int i = 0; i < 17; ++i) f.pass(std::chrono::seconds(10));
    check(f.w().duels().active().size() == 1, "P21T17: duel continues before 3 minutes");
    f.pass(std::chrono::seconds(11));
    check(f.w().duels().active().empty() && !f.hostile(0, 1) && !f.hostile(1, 0), "P21T17: duel ends after 3 minutes");
    const auto a = f.take(0);
    const auto b = f.take(1);
    check(duel_notice(a, "3 minute") && duel_notice(b, "3 minute"), "P21T17: both players learn of the timeout");
    for (const auto* lines : {&a, &b}) {
        for (const Line& l : *lines) note(l.sender + ": " + l.text);
    }
}

void p21t18_normal_chat(const Options&) {
    DuelFixture f;
    f.say(0, "hello everyone");
    auto b = f.take(1);
    check(std::any_of(b.begin(), b.end(), [](const Line& l) { return l.text == "hello everyone" && l.sender == "DuelAlpha"; }),
          "P21T18: normal chat is relayed");
    f.say(0, "/duel help");
    check(!any_text(f.take(1), "/duel"), "P21T18: /duel is not relayed");
    f.say(0, "the word /duel in a sentence");
    check(any_text(f.take(1), "the word /duel in a sentence"), "P21T18: mentioning /duel in chat is relayed");

    f.start();
    f.clear();
    f.say(1, "good fight");
    check(any_text(f.take(0), "good fight") && any_text(f.take(2), "good fight"), "P21T18: chat during a duel is relayed");
    f.say(2, "private hello", rep::kChatChannelWhisper, f.name(0));
    check(any_text(f.take(0), "private hello"), "P21T18: normal whispers are relayed");
}

} // namespace

std::vector<Case> phase21t_duel_cases() {
    return {
        {"P21T10", "Phase 21T-C: duel chat commands are private and never relayed", p21t10_commands},
        {"P21T11", "Phase 21T-C: duel request, decline, accept, countdown and cancel", p21t11_request_accept_decline},
        {"P21T12", "Phase 21T-C: duel requests expire after 30 seconds", p21t12_request_expiry},
        {"P21T13", "Phase 21T-C: duel hostility is limited to the pair", p21t13_hostility},
        {"P21T14", "Phase 21T-C: a lethal duel hit ends the duel without death", p21t14_lethal},
        {"P21T15", "Phase 21T-C: leaving the duel radius ends the duel", p21t15_radius},
        {"P21T16", "Phase 21T-C: logout ends duels and pending requests", p21t16_logout},
        {"P21T17", "Phase 21T-C: duel ends after three minutes", p21t17_timeout},
        {"P21T18", "Phase 21T-C: normal chat is relayed with duel commands", p21t18_normal_chat},
    };
}

} // namespace soulwarden::backend::tests
