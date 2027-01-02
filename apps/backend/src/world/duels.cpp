#include "world/duels.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

float distance(const state::WorldPosition& a, const state::WorldPosition& b) {
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

} // namespace

bool is_duel_chat_command(std::string_view text) {
    text = trim(text);
    if (text.size() < 5 || lower(text.substr(0, 5)) != "/duel") return false;
    return text.size() == 5 || std::isspace(static_cast<unsigned char>(text[5]));
}

Entity* Duels::online(const std::string& characterId) {
    Entity* e = m_world.find_character(characterId);
    return e != nullptr && e->kind == EntityKind::player && e->owner != 0 ? e : nullptr;
}

Entity* Duels::player(const DuelPlayer& p) {
    Entity* e = online(p.characterId);
    return e != nullptr && e->id == p.entity ? e : nullptr;
}

bool Duels::in_duel(const std::string& characterId) const {
    for (const Duel& d : m_duels) {
        if (d.players[0].characterId == characterId || d.players[1].characterId == characterId) return true;
    }
    return false;
}

void Duels::notice(const std::string& characterId, const std::string& text) {
    if (SessionSink* sink = m_world.sink_for_character(characterId); sink != nullptr) {
        sink->duel_chat_line(text);
    }
}

std::string Duels::unavailable(const Entity& a, const Entity& b) const {
    if (a.life.dead || b.life.dead) return "Both players must be alive to start a duel.";
    if (in_duel(a.characterId) || in_duel(b.characterId)) return "One of you is already in a duel.";
    if (m_world.instances().in_pvp_match(a.characterId) || m_world.instances().in_pvp_match(b.characterId)
        || a.faction.pvpMatchTeam != 0 || b.faction.pvpMatchTeam != 0) {
        return "Duels are not available during a PvP match.";
    }
    if (m_world.store().is_blocked(a.characterId, b.characterId) || m_world.store().is_blocked(b.characterId, a.characterId)) {
        return "You cannot duel this player.";
    }
    const float d = distance(a.position, b.position);
    if (a.space != b.space || !std::isfinite(d) || d > kDuelRadius) {
        return "You must be within 50 m of each other to start a duel.";
    }
    return {};
}

void Duels::command(const std::string& characterId, std::string_view text) {
    if (!is_duel_chat_command(text)) return;
    tick();
    Entity* self = online(characterId);
    if (self == nullptr) return;
    std::string_view rest = trim(trim(text).substr(5));
    std::size_t split = 0;
    while (split < rest.size() && !std::isspace(static_cast<unsigned char>(rest[split]))) ++split;
    const std::string verb = lower(rest.substr(0, split));
    const std::string arg(trim(rest.substr(split)));
    if (verb.empty() || verb == "help") {
        notice(characterId, "Duels: /duel <name>, /duel accept [name], /duel decline [name], /duel cancel, /duel help. "
                            "Requests expire after 30 s. The fight starts after 5 s; stay within 50 m. "
                            "Cancelling a fight in progress forfeits it.");
    } else if (verb == "accept") {
        reply(*self, arg, true);
    } else if (verb == "decline") {
        reply(*self, arg, false);
    } else if (verb == "cancel") {
        if (!arg.empty()) {
            notice(characterId, "Usage: /duel cancel");
        } else {
            cancel(*self);
        }
    } else {
        request(*self, std::string(rest));
    }
}

void Duels::request(Entity& from, const std::string& name) {
    const std::string fromId = from.characterId;
    Entity* to = m_world.find_online_character_by_id_or_name(name);
    if (to == nullptr || to->kind != EntityKind::player || to->owner == 0) {
        notice(fromId, "Player is offline or does not exist: " + name);
        return;
    }
    if (to->characterId == fromId) {
        notice(fromId, "You cannot duel yourself.");
        return;
    }
    const std::string why = unavailable(from, *to);
    if (!why.empty()) {
        notice(fromId, why);
        return;
    }
    for (const DuelRequest& r : m_requests) {
        if (r.from == fromId) {
            notice(fromId, "You already challenged " + r.toName + ". Use /duel cancel to withdraw that request.");
            return;
        }
        if (r.from == to->characterId && r.to == fromId) {
            notice(fromId, r.fromName + " already challenged you. Use /duel accept or /duel decline.");
            return;
        }
    }
    DuelRequest r;
    r.from = fromId;
    r.to = to->characterId;
    r.fromName = from.name;
    r.toName = to->name;
    r.expires = m_world.clock().now() + kDuelRequestTime;
    m_requests.push_back(r);
    notice(fromId, "Duel request sent to " + r.toName + ". It expires in 30 s.");
    notice(r.to, r.fromName + " challenges you to a duel. Type /duel accept or /duel decline within 30 s.");
}

void Duels::reply(Entity& who, const std::string& name, bool accept) {
    const std::string whoId = who.characterId;
    std::size_t index = m_requests.size();
    for (std::size_t i = m_requests.size(); i-- > 0;) {
        const DuelRequest& r = m_requests[i];
        if (r.to == whoId && (name.empty() || lower(name) == lower(r.fromName))) {
            index = i;
            break;
        }
    }
    if (index == m_requests.size()) {
        notice(whoId, "You have no pending duel request.");
        return;
    }
    const DuelRequest r = m_requests[index];
    m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(index));
    if (!accept) {
        notice(whoId, "You declined the duel with " + r.fromName + ".");
        notice(r.from, r.toName + " declined your duel request.");
        return;
    }
    Entity* a = online(r.from);
    Entity* b = online(r.to);
    if (a == nullptr || b == nullptr) {
        notice(whoId, "That player is no longer online.");
        return;
    }
    const std::string why = unavailable(*a, *b);
    if (!why.empty()) {
        notice(b->characterId, "The duel cannot start. " + why);
        notice(a->characterId, "The duel cannot start. " + why);
        return;
    }
    Duel d;
    d.id = m_nextId++;
    d.players = {DuelPlayer{a->characterId, a->name, a->id}, DuelPlayer{b->characterId, b->name, b->id}};
    d.center = state::WorldPosition{(a->position.x + b->position.x) * 0.5F, (a->position.y + b->position.y) * 0.5F,
                                    (a->position.z + b->position.z) * 0.5F};
    d.space = a->space;
    d.startsAt = m_world.clock().now() + kDuelCountdown;
    d.endsAt = d.startsAt + kDuelDuration;
    a->duelId = d.id;
    b->duelId = d.id;
    a->duelOpponent = b->id;
    b->duelOpponent = a->id;
    a->duelActive = false;
    b->duelActive = false;
    m_duels.push_back(d);

    std::vector<DuelRequest> dropped;
    std::vector<DuelRequest> kept;
    for (const DuelRequest& other : m_requests) {
        if (other.from == a->characterId || other.to == a->characterId || other.from == b->characterId || other.to == b->characterId) {
            dropped.push_back(other);
        } else {
            kept.push_back(other);
        }
    }
    m_requests = std::move(kept);
    for (const DuelRequest& other : dropped) {
        notice(other.from, "Your duel request to " + other.toName + " was cancelled because another duel started.");
        notice(other.to, other.fromName + "'s duel request was cancelled because another duel started.");
    }
    for (std::size_t i = 0; i < 2; ++i) {
        notice(d.players[i].characterId, "Duel against " + d.players[1 - i].name
                                             + " starts in 5 s. Stay within 50 m of the starting point.");
    }
}

void Duels::cancel(Entity& who) {
    const std::string id = who.characterId;
    for (std::size_t i = 0; i < m_duels.size(); ++i) {
        for (std::size_t p = 0; p < 2; ++p) {
            if (m_duels[i].players[p].characterId == id) {
                const std::string name = m_duels[i].players[p].name;
                if (m_duels[i].active) {
                    end(i, static_cast<int>(1 - p), name + " forfeited");
                } else {
                    end(i, -1, name + " cancelled the duel during the countdown");
                }
                return;
            }
        }
    }
    for (std::size_t i = 0; i < m_requests.size(); ++i) {
        if (m_requests[i].from == id) {
            const DuelRequest r = m_requests[i];
            m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
            notice(id, "You cancelled your duel request to " + r.toName + ".");
            notice(r.to, r.fromName + " cancelled the duel request.");
            return;
        }
    }
    for (const DuelRequest& r : m_requests) {
        if (r.to == id) {
            reply(who, {}, false);
            return;
        }
    }
    notice(id, "You have no duel or duel request to cancel.");
}

bool Duels::outside(const Duel& duel, const Entity& e) const {
    const float d = distance(duel.center, e.position);
    return e.space != duel.space || !std::isfinite(d) || d > kDuelRadius;
}

void Duels::end(std::size_t index, int winner, const std::string& reason) {
    const Duel d = m_duels[index];
    m_duels.erase(m_duels.begin() + static_cast<std::ptrdiff_t>(index));
    for (const DuelPlayer& p : d.players) {
        Entity* e = m_world.find(p.entity);
        if (e != nullptr && e->duelId == d.id) {
            e->duelId = 0;
            e->duelOpponent = 0;
            e->duelActive = false;
        }
    }
    std::string text;
    if (winner == 0 || winner == 1) {
        const auto w = static_cast<std::size_t>(winner);
        text = d.players[w].name + " wins the duel against " + d.players[1 - w].name + ": " + reason + ".";
    } else {
        text = "The duel between " + d.players[0].name + " and " + d.players[1].name + " ended with no winner: " + reason + ".";
    }
    for (const DuelPlayer& p : d.players) notice(p.characterId, text);
}

void Duels::tick() {
    if (m_requests.empty() && m_duels.empty()) return;
    const WorldClock::time_point now = m_world.clock().now();
    for (std::size_t i = 0; i < m_requests.size();) {
        if (now >= m_requests[i].expires) {
            const DuelRequest r = m_requests[i];
            m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
            const std::string text = "The duel request from " + r.fromName + " to " + r.toName + " expired.";
            notice(r.from, text);
            notice(r.to, text);
        } else {
            ++i;
        }
    }
    for (std::size_t i = 0; i < m_duels.size();) {
        const Duel d = m_duels[i];
        Entity* a = player(d.players[0]);
        Entity* b = player(d.players[1]);
        if (a == nullptr || b == nullptr) {
            if (a == nullptr && b == nullptr) {
                end(i, -1, "both players left");
            } else {
                end(i, a == nullptr ? 1 : 0, d.players[a == nullptr ? 0 : 1].name + " logged out");
            }
            continue;
        }
        const bool outA = outside(d, *a);
        const bool outB = outside(d, *b);
        if (outA || outB) {
            if (outA && outB) {
                end(i, -1, "both players left the duel area");
            } else {
                end(i, outA ? 1 : 0, d.players[outA ? 0 : 1].name + " left the duel area");
            }
            continue;
        }
        Duel& current = m_duels[i];
        if (!current.active) {
            if (now >= current.startsAt) {
                current.active = true;
                a->duelActive = true;
                b->duelActive = true;
                notice(d.players[0].characterId, "Fight! Your duel against " + d.players[1].name + " has begun.");
                notice(d.players[1].characterId, "Fight! Your duel against " + d.players[0].name + " has begun.");
            } else {
                const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(current.startsAt - now).count();
                const int left = static_cast<int>((leftMs + 999) / 1000);
                if (left < m_duels[i].countdownLeft) {
                    m_duels[i].countdownLeft = left;
                    const std::string text = "Duel starts in " + std::to_string(left) + "...";
                    notice(d.players[0].characterId, text);
                    notice(d.players[1].characterId, text);
                }
            }
        }
        if (i < m_duels.size() && m_duels[i].active && now >= m_duels[i].endsAt) {
            end(i, -1, "the 3 minute time limit was reached (draw)");
            continue;
        }
        ++i;
    }
}

void Duels::on_disconnect(const Entity& entity) {
    if (m_requests.empty() && m_duels.empty()) return;
    const std::string id = entity.characterId;
    for (std::size_t i = 0; i < m_requests.size();) {
        if (m_requests[i].from == id || m_requests[i].to == id) {
            const DuelRequest r = m_requests[i];
            m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
            if (r.from == id) {
                notice(r.to, r.fromName + " logged out; the duel request was cancelled.");
            } else {
                notice(r.from, r.toName + " logged out; the duel request was cancelled.");
            }
        } else {
            ++i;
        }
    }
    for (std::size_t i = 0; i < m_duels.size(); ++i) {
        for (std::size_t p = 0; p < 2; ++p) {
            if (m_duels[i].players[p].entity == entity.id) {
                const Duel d = m_duels[i];
                if (m_world.clock().now() >= d.endsAt) {
                    end(i, -1, "the 3 minute time limit was reached (draw)");
                } else {
                    end(i, static_cast<int>(1 - p), d.players[p].name + " logged out");
                }
                return;
            }
        }
    }
}

void Duels::defeated(const Entity& loser) {
    for (std::size_t i = 0; i < m_duels.size(); ++i) {
        for (std::size_t p = 0; p < 2; ++p) {
            if (m_duels[i].players[p].entity == loser.id) {
                end(i, static_cast<int>(1 - p), m_duels[i].players[p].name + " was defeated");
                return;
            }
        }
    }
}

} // namespace soulwarden::backend::world
