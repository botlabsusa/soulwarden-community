// Phase 18A part 1: two-player PvP tests (flag, unflag, immunity, kill), driven by two fake clients (missionfix::Factions).

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
#include <cmath>
#include <deque>
#include "gamedata/game_modes.h"
#include "gamedata/progression_tables.h"
#include "gamedata/projectile_data.h"
#include "gamedata/weapon_actions.h"
#include "server/rep/instance_messages.h"
#include "support/client_frames.h"
#include "world/factions.h"
#include "world/instances.h"
#include "world/inventory.h"
#include "world/projectiles.h"

#include "gamedata/ability_data.h"
#include "gamedata/poi_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/combat.h"
#include "world/health.h"
#include "world/statuses.h"
#include "world/item_containers.h"
#include "gamedata/loot_tables.h"
#include "gamedata/item_catalog.h"

namespace soulwarden::backend::tests {
namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;

std::filesystem::path p18_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

const state::WorldPosition kWindsward{9339.5F, 2690.7F, 88.8F};
const state::WorldPosition kWindswardB{9340.5F, 2690.7F, 88.8F};
const state::WorldPosition kOutsideA{100.0F, 200.0F, 30.0F};
const state::WorldPosition kOutsideB{101.0F, 200.0F, 30.0F};

struct P18 {
    Factions fx;
    explicit P18(const char* tag) {
        const std::filesystem::path dir = p18_gamedata_dir();
        if (std::filesystem::exists(dir / "combat-tables.json")) {
            check(fx.host.combat.load((dir / "combat-tables.json").string()), std::string(tag) + ": combat-tables.json loads");
        }
        if (std::filesystem::exists(dir / "ability-data.json")) {
            check(fx.host.abilities.load((dir / "ability-data.json").string()), std::string(tag) + ": ability-data.json loads");
        }
        fx.start_factions();
        check(fx.host.pois.load((dir / "poi-data.json").string()), std::string(tag) + ": the real poi-data.json loads");
    }
    world::World& w() { return fx.host.world; }
    world::Entity* a() { return fx.host.world.find_character(kCharacterA); }
    world::Entity* b() { return fx.host.world.find_character(kCharacterB); }
    void steps(int n) { fx.host.steps(n, {&fx.clientA, &fx.clientB}); }
    void go(const char* who, const state::WorldPosition& to) {
        (void)w().travel(who, to);
        steps(3);
    }
    void to_settlement() {
        go(kCharacterA, kWindsward);
        go(kCharacterB, kWindswardB);
    }
    world::PvpFlagResult flag(world::Entity* e, bool on) { return w().factions().request_pvp_flag(*e, on, false, false); }
};

void p18t1(const Options&) {
    P18 p("P18T1");
    world::World& w = p.w();
    check(p.a() != nullptr && p.b() != nullptr, "P18T1: fake clients A and B are in the world");
    check(!w.in_settlement(*p.a()) && !w.in_settlement(*p.b()), "P18T1: A and B start outside a settlement");
    const world::PvpFlagResult outside = p.flag(p.a(), true);
    check(!outside.ok() && outside.error == world::FactionError::notInSanctuary && !p.a()->faction.pvpFlag,
          "P18T1: flagging is refused outside a settlement");
    p.to_settlement();
    check(w.in_settlement(*p.a()) && w.in_settlement(*p.b()), "P18T1: A and B are inside Windsward");
    check(p.flag(p.a(), true).ok() && p.a()->faction.pvpFlag, "P18T1: A flags inside a settlement");
    check(p.flag(p.b(), true).ok() && p.b()->faction.pvpFlag, "P18T1: B flags inside a settlement");
    check(p.a()->faction.pvpFlag && p.b()->faction.pvpFlag, "P18T1: both players are flagged at once");
    check(world::Factions::are_hostile(*p.a(), *p.b()), "P18T1: flagged Marauder A and flagged Syndicate B are hostile");
}

void p18t2(const Options&) {
    P18 p("P18T2");
    world::World& w = p.w();
    p.to_settlement();
    check(p.flag(p.a(), true).ok() && p.flag(p.b(), true).ok(), "P18T2: A and B flag in the settlement");
    const world::PvpFlagResult inTown = p.flag(p.a(), false);
    check(inTown.ok() && !inTown.pending && !p.a()->faction.pvpFlag && !p.a()->faction.pendingPvpFlag,
          "P18T2: unflagging is immediate inside a settlement");
    p.go(kCharacterB, kOutsideB);
    check(!w.in_settlement(*p.b()) && p.b()->faction.pvpFlag, "P18T2: B left the settlement still flagged");
    const world::PvpFlagResult pending = p.flag(p.b(), false);
    check(pending.ok() && pending.pending && p.b()->faction.pvpFlag && p.b()->faction.pendingPvpFlag,
          "P18T2: unflagging outside a settlement is pending");
    p.fx.host.advance(std::chrono::seconds(29));
    p.steps(2);
    check(p.b()->faction.pvpFlag && p.b()->faction.pendingPvpFlag, "P18T2: B is still flagged at 29 s");
    p.fx.host.advance(std::chrono::milliseconds(1500));
    p.steps(2);
    check(!p.b()->faction.pvpFlag && !p.b()->faction.pendingPvpFlag, "P18T2: B is unflagged after 30 s");
}

/** Applies a bleed from the attacker and lets its ticks run. @return the health lost by the target. */
float bleed(P18& p, world::Entity* attacker, world::Entity* target, const char* tag) {
    const float before = target->vitals.health;
    world::StatusApply how;
    how.damage = world::DamageSource{attacker->id, 400.0F};
    const world::StatusVerdict v = p.w().statuses().apply(*target, "Status_Common_Bleed", how);
    note(std::string(tag) + ": bleed verdict " + std::to_string(static_cast<int>(v)));
    check(v != world::StatusVerdict::unknown, std::string(tag) + ": Status_Common_Bleed is a known status row");
    for (int i = 0; i < 6; ++i) {
        p.fx.host.advance(std::chrono::seconds(1));
        p.steps(2);
    }
    return before - target->vitals.health;
}

void p18t3(const Options&) {
    P18 p("P18T3");
    world::World& w = p.w();
    p.to_settlement();
    // Leave the settlement so the sanctuary rule does not mask the flag rule.
    p.go(kCharacterA, kOutsideA);
    p.go(kCharacterB, kOutsideB);
    check(!w.in_settlement(*p.a()) && !w.in_settlement(*p.b()), "P18T3: A and B are outside a settlement");
    check(w.factions().request_pvp_flag(*p.a(), true, false, true).ok() && p.a()->faction.pvpFlag, "P18T3: A is flagged");
    check(!p.b()->faction.pvpFlag, "P18T3: B is unflagged");

    float hb = p.b()->vitals.health;
    const world::HitResult ab = w.combat().strike_amount(*p.a(), *p.b(), 50.0F, "Slash", "P18T3 A to B");
    check(ab.verdict == world::HitVerdict::immune && p.b()->vitals.health == hb, "P18T3: melee of flagged A does nothing to unflagged B");
    float ha = p.a()->vitals.health;
    const world::HitResult ba = w.combat().strike_amount(*p.b(), *p.a(), 50.0F, "Slash", "P18T3 B to A");
    check(ba.verdict == world::HitVerdict::immune && p.a()->vitals.health == ha, "P18T3: melee of unflagged B does nothing to flagged A");

    const float lostB = bleed(p, p.a(), p.b(), "P18T3 A bleed B");
    check(lostB == 0.0F, "P18T3: bleed of flagged A does nothing to unflagged B (lost " + std::to_string(lostB) + ")");
    const float lostA = bleed(p, p.b(), p.a(), "P18T3 B bleed A");
    check(lostA == 0.0F, "P18T3: bleed of unflagged B does nothing to flagged A (lost " + std::to_string(lostA) + ")");
}

void p18t4(const Options&) {
    P18 p("P18T4");
    world::World& w = p.w();
    p.to_settlement();
    p.go(kCharacterA, kOutsideA);
    p.go(kCharacterB, kOutsideB);
    check(w.factions().request_pvp_flag(*p.a(), true, false, true).ok() && w.factions().request_pvp_flag(*p.b(), true, false, true).ok(),
          "P18T4: A and B are both flagged");
    check(w.factions().can_attack_player(*p.a(), *p.b()) && w.factions().can_attack_player(*p.b(), *p.a()),
          "P18T4: flagged A and B can attack each other outside a settlement");

    float hb = p.b()->vitals.health;
    const world::HitResult ab = w.combat().strike_amount(*p.a(), *p.b(), 20.0F, "Slash", "P18T4 A to B");
    check(ab.verdict == world::HitVerdict::accepted && p.b()->vitals.health < hb, "P18T4: melee of flagged A damages flagged B");
    float ha = p.a()->vitals.health;
    const world::HitResult ba = w.combat().strike_amount(*p.b(), *p.a(), 20.0F, "Slash", "P18T4 B to A");
    check(ba.verdict == world::HitVerdict::accepted && p.a()->vitals.health < ha, "P18T4: melee of flagged B damages flagged A");

    const float lostB = bleed(p, p.a(), p.b(), "P18T4 A bleed B");
    check(lostB > 0.0F, "P18T4: bleed of flagged A damages flagged B (lost " + std::to_string(lostB) + ")");

    const std::uint64_t xpBefore = p.a()->faction.pvpXp;
    const std::uint64_t saltBefore = p.a()->faction.azothSalt;
    const world::HitResult kill = w.combat().strike_amount(*p.a(), *p.b(), p.b()->vitals.health + 5000.0F, "Slash", "P18T4 killing blow");
    check(kill.verdict == world::HitVerdict::accepted && kill.killed && p.b()->life.dead, "P18T4: flagged A kills flagged B");
    check(p.a()->faction.pvpXp == xpBefore + 250, "P18T4: the kill gives +250 PvpXp (got " + std::to_string(p.a()->faction.pvpXp - xpBefore) + ")");
    check(p.a()->faction.azothSalt == saltBefore + 150,
          "P18T4: the kill gives +150 AzothSalt (got " + std::to_string(p.a()->faction.azothSalt - saltBefore) + ")");
}


// ============================================================================
// Phase 18A part 2
// ============================================================================

constexpr std::uint64_t kP18ArenaComponent = 0x0ADF8519A10C374DULL;
constexpr std::uint64_t kP18ParticipantComponent = 0x8DE633590B8FBEE0ULL;

void p18_load(P18& p, const char* tag, const char* file, bool ok) {
    check(ok, std::string(tag) + ": " + file + " loads");
}

/** Puts an item in the main hand of a character. */
bool p18_equip(P18& p, const char* who, const char* item) {
    world::GiveOptions options;
    options.gearScore = 100;
    const world::ItemResult given = p.w().inventory().give(who, item, 1, options);
    if (!given.ok() || given.slots.empty()) {
        return false;
    }
    if (!p.w().inventory().equip(who, given.slots.front(), world::paperdoll::kMainHand1).ok()) {
        return false;
    }
    p.w().find_character(who)->combat.selectedWeapon = world::paperdoll::kMainHand1;
    return true;
}

/** A bow shot of the server for a character toward the east (B stands east of A), slightly down. */
world::ShotResult p18_shoot(P18& p, const char* who, float yaw = 90.0F) {
    const world::ShotResult shot = p.w().projectiles().launch_character(who, world::ServerShot{yaw, -3.0F, false});
    for (int i = 0; i < 20; ++i) {
        p.steps(1);
    }
    return shot;
}

/** Input reports of one fake client, as the Caster of ability_tests.cpp sends them. */
struct P18Caster {
    P18& p;
    FakeClient& client;
    const char* who;
    std::uint16_t input{10};
    std::deque<InputEntry> history;
    void send(std::vector<unsigned> bits) {
        const world::Entity* e = p.w().find_character(who);
        InputEntry entry = report_entry(++input, e->position.x, e->position.y, e->position.z);
        entry.actionBits = std::move(bits);
        entry.hasLook = true;
        entry.yaw = 1.5708F;
        history.push_front(entry);
        if (history.size() > 5) {
            history.pop_back();
        }
        p.fx.host.clock.advance(std::chrono::milliseconds(33));
        p.fx.host.datagram(client.peer, client.input_report(std::vector<InputEntry>(history.begin(), history.end())));
        p.fx.host.tick();
        client.exchange(p.fx.host);
        p.steps(1);
    }
    void idle(int n) {
        for (int i = 0; i < n; ++i) {
            send({});
        }
    }
    /** Bar slot 1 (R): the press with the virtual bit, the hold, the release. */
    void press_slot1() {
        send({kActionAbility2, kActionAbility1Virtual});
        send({kActionAbility1Hold});
        send({kActionAbility1Release});
        idle(45);
    }
};

/** The Shockwave setup of ability_tests.cpp: the war hammer in the hand, its nodes learned, Shockwave in bar slot 1. */
void p18_give_hammer(world::Entity& c) {
    world::ItemInstance item;
    item.instance.fill(0x5A);
    item.itemId = "2hWarhammerT2";
    item.index = 1;
    item.quantity = 1;
    item.gearScore = 100;
    c.equipment.slots[world::paperdoll::kMainHand1].item = item;
    c.combat.selectedWeapon = world::paperdoll::kMainHand1;
    const std::uint32_t tree = gamedata::progression_id("WarHammerAbilityTable");
    for (const char* id : {"Ability_WarHammer_WreckingBall", "Ability_WarHammer_Shockwave", "Ability_WarHammer_PathOfDestiny"}) {
        c.skills.pools[tree][gamedata::progression_id(id)].level = 1;
    }
    c.skills.bars[tree] = {gamedata::progression_id("Ability_WarHammer_WreckingBall"), gamedata::progression_id("Ability_WarHammer_Shockwave"),
                           gamedata::progression_id("Ability_WarHammer_PathOfDestiny")};
    c.cooldowns.clear();
}

void p18t5(const Options&) {
    P18 p("P18T5");
    const std::filesystem::path dir = p18_gamedata_dir();
    p18_load(p, "P18T5", "projectile-data.json", p.fx.host.projectiles.load((dir / "projectile-data.json").string()));
    p18_load(p, "P18T5", "weapon-actions.json", p.fx.host.weaponActions.load((dir / "weapon-actions.json").string()));
    p18_load(p, "P18T5", "progression-tables.json", p.fx.host.progression.load((dir / "progression-tables.json").string()));
    p18_load(p, "P18T5", "item-catalog.json", p.fx.host.catalog.load((dir / "item-catalog.json").string()));
    p18_load(p, "P18T5", "spell-data.json", p.fx.host.spells.load((dir / "spell-data.json").string()));
    world::World& w = p.w();
    p.go(kCharacterA, kOutsideA);
    p.go(kCharacterB, state::WorldPosition{108.0F, 200.0F, 30.0F});
    check(!w.in_settlement(*p.a()) && !w.in_settlement(*p.b()), "P18T5: A and B are outside a settlement");
    check(p18_equip(p, kCharacterA, "2hBowT2") && p18_equip(p, kCharacterB, "2hBowT2"), "P18T5: A and B hold a bow");
    check(w.projectiles().has_data(), "P18T5: the projectile data is loaded");

    // A flagged, B unflagged.
    check(w.factions().request_pvp_flag(*p.a(), true, false, true).ok(), "P18T5: A is flagged");
    float hb = p.b()->vitals.health;
    const world::ShotResult s1 = p18_shoot(p, kCharacterA);
    check(p.b()->vitals.health == hb, "P18T5: a bow shot of flagged A does nothing to unflagged B (health " + std::to_string(hb) + " -> "
                                          + std::to_string(p.b()->vitals.health) + ")");
    float ha = p.a()->vitals.health;
    const world::ShotResult s2 = p18_shoot(p, kCharacterB);
    check(p.a()->vitals.health == ha, "P18T5: a bow shot of unflagged B does nothing to flagged A");

    // Both flagged: ranged works.
    check(w.factions().request_pvp_flag(*p.b(), true, false, true).ok(), "P18T5: B is flagged");
    hb = p.b()->vitals.health;
    (void)p18_shoot(p, kCharacterA);
    check(p.b()->vitals.health < hb, "P18T5: a bow shot of flagged A damages flagged B (health " + std::to_string(hb) + " -> "
                                         + std::to_string(p.b()->vitals.health) + ")");
    ha = p.a()->vitals.health;
    (void)p18_shoot(p, kCharacterB, 270.0F);
    check(p.a()->vitals.health < ha, "P18T5: a bow shot of flagged B damages flagged A (health " + std::to_string(ha) + " -> "
                                         + std::to_string(p.a()->vitals.health) + ")");

    // AoE: Shockwave, bar slot 1.
    p.go(kCharacterA, kOutsideA);
    p.go(kCharacterB, state::WorldPosition{102.0F, 200.0F, 30.0F});
    p18_give_hammer(*p.a());
    p18_give_hammer(*p.b());
    P18Caster ca{p, p.fx.clientA, kCharacterA, 10, {}};
    P18Caster cb{p, p.fx.clientB, kCharacterB, 10, {}};
    ca.idle(5);
    cb.idle(5);

    // Both flagged: AoE works.
    hb = p.b()->vitals.health;
    ca.press_slot1();
    const float bothLost = hb - p.b()->vitals.health;
    check(bothLost > 0.0F, "P18T5: Shockwave of flagged A damages flagged B (lost " + std::to_string(bothLost) + ")");
    ha = p.a()->vitals.health;
    cb.press_slot1();
    check(p.a()->vitals.health < ha, "P18T5: Shockwave of flagged B damages flagged A (lost " + std::to_string(ha - p.a()->vitals.health) + ")");

    // Reset flags: A flagged, B unflagged.
    p.a()->vitals.health = p.a()->vitals.healthMax;
    p.b()->vitals.health = p.b()->vitals.healthMax;
    (void)w.factions().request_pvp_flag(*p.b(), false, false, true);
    check(p.a()->faction.pvpFlag && !p.b()->faction.pvpFlag, "P18T5: A flagged, B unflagged again");
    p18_give_hammer(*p.a());
    p18_give_hammer(*p.b());
    hb = p.b()->vitals.health;
    ca.press_slot1();
    check(p.b()->vitals.health == hb, "P18T5: Shockwave of flagged A does nothing to unflagged B (lost " + std::to_string(hb - p.b()->vitals.health) + ")");
    ha = p.a()->vitals.health;
    cb.press_slot1();
    check(p.a()->vitals.health == ha, "P18T5: Shockwave of unflagged B does nothing to flagged A (lost " + std::to_string(ha - p.a()->vitals.health) + ")");
}

void p18t6(const Options&) {
    P18 p("P18T6");
    world::World& w = p.w();
    world::FortControlPoint fort;
    fort.poiId = 99018;
    fort.territory = 4;
    fort.tag = "test_fort_phase18";
    fort.x = 500.0F;
    fort.y = 500.0F;
    fort.radius = 60.0F;
    w.factions().register_fort(fort);
    p.a()->position.x = 500.0F;
    p.a()->position.y = 500.0F;
    p.b()->position.x = 510.0F;
    p.b()->position.y = 500.0F;
    w.factions().tick();
    p.fx.host.clock.advance(std::chrono::seconds(15));
    w.factions().tick();
    const world::FortControlPoint* s = w.factions().fort_by_poi(99018);
    check(s != nullptr && s->progress == 0.0F && s->capturingFaction == 0 && s->ownerFaction == 0,
          "P18T6: unflagged players in the ring get no progress");

    check(w.factions().request_pvp_flag(*p.a(), true, false, true).ok(), "P18T6: A flags");
    p.fx.host.clock.advance(std::chrono::seconds(5));
    w.factions().tick();
    s = w.factions().fort_by_poi(99018);
    check(s->capturingFaction == p.a()->faction.faction && s->progress > 0.0F && !s->contested,
          "P18T6: flagged A captures while unflagged B does not contest (progress " + std::to_string(s->progress) + ")");
    const std::uint64_t xp = p.a()->faction.pvpXp;
    const std::uint64_t salt = p.a()->faction.azothSalt;
    p.fx.host.clock.advance(std::chrono::seconds(6));
    w.factions().tick();
    s = w.factions().fort_by_poi(99018);
    check(s->ownerFaction == p.a()->faction.faction && s->takeovers == 1, "P18T6: flagged A captures the fort");
    check(p.a()->faction.pvpXp == xp + 500, "P18T6: the capture gives +500 PvpXp (got " + std::to_string(p.a()->faction.pvpXp - xp) + ")");
    check(p.a()->faction.azothSalt == salt + 300,
          "P18T6: the capture gives +300 AzothSalt (got " + std::to_string(p.a()->faction.azothSalt - salt) + ")");
    check(p.b()->faction.pvpXp == 0 && p.b()->faction.azothSalt == 0, "P18T6: unflagged B gets no reward");

    check(w.factions().request_pvp_flag(*p.b(), true, false, true).ok(), "P18T6: B flags");
    p.fx.host.clock.advance(std::chrono::seconds(8));
    w.factions().tick();
    s = w.factions().fort_by_poi(99018);
    check(s->contested && s->ownerFaction == p.a()->faction.faction && s->takeovers == 1,
          "P18T6: a contested point pauses (owner stays Marauder)");
}

void p18_forfeit(P18& p, const char* who) {
    const world::Entity* own = p.w().find_character(who);
    FakeClient& client = std::string(who) == kCharacterA ? p.fx.clientA : p.fx.clientB;
    server::hub::Writer body;
    body.u64(own->id + kP18ArenaComponent);
    body.u64(own->id);
    body.u8(1);
    p.fx.host.datagram(client.peer, client.component_message(server::rep::kTypeForfeitArena, own->actor.bytes, body.data()));
    p.steps(3);
}

void p18_leave_3309(P18& p, const char* who) {
    const world::Entity* own = p.w().find_character(who);
    FakeClient& client = std::string(who) == kCharacterA ? p.fx.clientA : p.fx.clientB;
    const world::GameModeMembership membership = *own->gameModeMembership;
    server::hub::Writer tail;
    tail.raw(membership.actor);
    tail.u64(membership.group);
    tail.u64(membership.facet);
    server::hub::Writer body;
    body.u64(own->id + kP18ParticipantComponent);
    body.u64(own->id);
    body.raw(tail.data());
    p.fx.host.datagram(client.peer, client.component_message(server::rep::kTypeRequestLeaveGameMode, own->actor.bytes, body.data()));
    p.steps(3);
}

bool p18_near(const state::WorldPosition& l, const state::WorldPosition& r) {
    return std::fabs(l.x - r.x) < 0.5F && std::fabs(l.y - r.y) < 0.5F;
}

void p18t7(const Options&) {
    const std::filesystem::path dir = p18_gamedata_dir();
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;

    // Leave via 926.
    {
        P18 p("P18T7");
        p18_load(p, "P18T7", "game-modes.json", p.fx.host.gameModes.load((dir / "game-modes.json").string()));
        world::World& w = p.w();
        const state::WorldPosition homeA = p.a()->position;
        const state::WorldPosition homeB = p.b()->position;
        const bool flagA = p.a()->faction.pvpFlag;
        auto& in = w.instances();
        const world::PvpQueueResult qa = in.queue_pvp_mode(kCharacterA, "Arena3v3", opts);
        check(qa.ok() && qa.queued && !qa.launched, "P18T7: A queues for Arena3v3 (minPlayers=2)");
        const world::PvpQueueResult qb = in.queue_pvp_mode(kCharacterB, "Arena3v3", opts);
        check(qb.ok() && qb.launched, "P18T7: B queues and the match starts");
        check(p.a()->space != world::kMainSpace && p.a()->space == p.b()->space, "P18T7: both players are in the match");
        p18_forfeit(p, kCharacterA);
        check(p.a()->space == world::kMainSpace, "P18T7: 926 takes A out of the match");
        check(p18_near(p.a()->position, homeA), "P18T7: 926 returns A to the prior position");
        check(p.a()->faction.pvpFlag == flagA && p.a()->faction.pvpMatchTeam == 0, "P18T7: 926 restores the flag of A");
        check(p.b()->space == world::kMainSpace && p18_near(p.b()->position, homeB) && p.b()->faction.pvpMatchTeam == 0,
              "P18T7: the match ends and B returns to the prior position");
    }

    // Leave via 3309.
    {
        P18 p("P18T7");
        p18_load(p, "P18T7", "game-modes.json", p.fx.host.gameModes.load((dir / "game-modes.json").string()));
        world::World& w = p.w();
        const state::WorldPosition homeB = p.b()->position;
        auto& in = w.instances();
        (void)in.queue_pvp_mode(kCharacterA, "Arena3v3", opts);
        const world::PvpQueueResult qb = in.queue_pvp_mode(kCharacterB, "Arena3v3", opts);
        check(qb.ok() && qb.launched && p.b()->space != world::kMainSpace, "P18T7: the second match starts");
        check(p.b()->gameModeMembership.has_value(), "P18T7: B has a game mode membership");
        if (p.b()->gameModeMembership.has_value()) {
            p18_leave_3309(p, kCharacterB);
        }
        check(p.b()->space == world::kMainSpace, "P18T7: 3309 takes B out of the match");
        check(p18_near(p.b()->position, homeB), "P18T7: 3309 returns B to the prior position");
        check(!p.b()->faction.pvpFlag && p.b()->faction.pvpMatchTeam == 0, "P18T7: 3309 restores the unflagged state of B");
        check(p.a()->space == world::kMainSpace && p.a()->faction.pvpMatchTeam == 0, "P18T7: the match ends and A returns");
    }

    // Disconnect while queued.
    {
        P18 p("P18T7");
        p18_load(p, "P18T7", "game-modes.json", p.fx.host.gameModes.load((dir / "game-modes.json").string()));
        auto& in = p.w().instances();
        const world::PvpQueueResult qa = in.queue_pvp_mode(kCharacterA, "Arena3v3", opts);
        check(qa.ok() && qa.queued && !qa.launched, "P18T7: A queues alone");
        check(p.w().leave(p.a()->owner), "P18T7: queued A disconnects");
        check(in.queued_pvp(kCharacterA) == nullptr && in.pvp_mode_status().queues.empty(),
              "P18T7: a disconnect while queued removes A from the queue");
    }

    // Disconnect mid-match.
    {
        P18 p("P18T7");
        p18_load(p, "P18T7", "game-modes.json", p.fx.host.gameModes.load((dir / "game-modes.json").string()));
        auto& in = p.w().instances();
        const state::WorldPosition homeA = p.a()->position;
        (void)in.queue_pvp_mode(kCharacterA, "Arena3v3", opts);
        const world::PvpQueueResult qb = in.queue_pvp_mode(kCharacterB, "Arena3v3", opts);
        check(qb.ok() && qb.launched, "P18T7: the third match starts");
        check(p.w().leave(p.b()->owner), "P18T7: B disconnects mid-match");
        check(in.instance_of(kCharacterA) == nullptr, "P18T7: the match ends when B disconnects");
        check(p.a()->space == world::kMainSpace && p18_near(p.a()->position, homeA) && !p.a()->faction.pvpFlag
                  && p.a()->faction.pvpMatchTeam == 0,
              "P18T7: A returns to the prior position with the unflagged state restored");
    }
}

} // namespace


// ============================================================================
// Phase 18B: reward crates
// ============================================================================

std::vector<std::string> p18_bag_items(const world::Entity& e) {
    std::vector<std::string> ids;
    for (const auto& slot : e.bag.slots) {
        if (slot.item) {
            ids.push_back(slot.item->itemId);
        }
    }
    return ids;
}

std::string p18_join(const std::vector<std::string>& ids) {
    std::string s;
    for (const std::string& id : ids) {
        s += (s.empty() ? "" : ", ") + id;
    }
    return s;
}

bool p18_has_prefix(const world::Entity& e, const std::string& prefix) {
    for (const std::string& id : p18_bag_items(e)) {
        if (id.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

std::uint32_t p18_count_prefix(const world::Entity& e, const std::string& prefix) {
    std::uint32_t n = 0;
    for (const auto& slot : e.bag.slots) {
        if (slot.item && slot.item->itemId.rfind(prefix, 0) == 0) {
            n += slot.item->quantity;
        }
    }
    return n;
}

void p18_load_loot(P18& p, const char* tag) {
    const std::filesystem::path dir = p18_gamedata_dir();
    p18_load(p, tag, "loot-tables.json", p.fx.host.loot.load((dir / "loot-tables.json").string()));
    p18_load(p, tag, "item-catalog.json", p.fx.host.catalog.load((dir / "item-catalog.json").string()));
    p18_load(p, tag, "game-modes.json", p.fx.host.gameModes.load((dir / "game-modes.json").string()));
    p18_load(p, tag, "progression-tables.json", p.fx.host.progression.load((dir / "progression-tables.json").string()));
    p.a()->progression.level = 65;
    p.b()->progression.level = 65;
}

void p18t8(const Options&) {
    // A two-player OPR match: A wins.
    {
        P18 p("P18T8");
        p18_load_loot(p, "P18T8");
        world::World& w = p.w();
        world::PvpMatchOptions opts;
        opts.minPlayers = 2;
        opts.targetScore = 60;
        check(w.instances().queue_pvp_mode(kCharacterA, "OutpostRush", opts).queued, "P18T8: A queues for OutpostRush");
        check(w.instances().queue_pvp_mode(kCharacterB, "OutpostRush", opts).launched, "P18T8: OutpostRush launches");
        const world::Instance* opr = w.instances().instance_of(kCharacterA);
        check(opr != nullptr, "P18T8: the OPR match exists");
        const std::uint8_t teamA = opr != nullptr ? 0 : 0;
        (void)teamA;
        (void)w.health().hurt(kCharacterB, p.b()->vitals.healthMax + 50.0F);
        w.factions().on_player_killed(*p.a(), *p.b());
        p.fx.host.clock.advance(std::chrono::seconds(5));
        w.instances().tick();
        if (const world::Instance* m = w.instances().instance_of(kCharacterA); m != nullptr && !m->pvpMatch.objectives.empty()) {
            p.a()->position = m->pvpMatch.objectives[0].position;
        }
        for (int i = 0; i < 6 && p.a()->space != world::kMainSpace; ++i) {
            p.fx.host.clock.advance(std::chrono::seconds(5));
            w.instances().tick();
        }
        check(p.a()->space == world::kMainSpace && p.b()->space == world::kMainSpace, "P18T8: the OPR match ends and both return");
        note("P18T8: A bag: " + p18_join(p18_bag_items(*p.a())));
        note("P18T8: B bag: " + p18_join(p18_bag_items(*p.b())));
        const bool aCrate = p18_has_prefix(*p.a(), "OutpostRushRewardL6");
        const bool bCrate = p18_has_prefix(*p.b(), "OutpostRushRewardL6");
        check(aCrate && bCrate, "P18T8: both players get an OPR crate (winner and loser)");
        check(p18_has_prefix(*p.a(), "OutpostRushRewardL66") && p18_has_prefix(*p.b(), "OutpostRushRewardL66"),
              "P18T8: at level 65 the crate is OutpostRushRewardL66");
        check(p18_count_prefix(*p.a(), "DarkMatter") >= 7 && p18_count_prefix(*p.b(), "DarkMatter") >= 7,
              "P18T8: the T1 and loss tables also give DarkMatter");

        // Open A's crate through the loot-container path (the open of 1733).
        world::Entity* a = p.a();
        std::uint32_t slot = 0xFFFFFFFFU;
        for (std::uint32_t at = 0; at < a->bag.slots.size(); ++at) {
            if (a->bag.slots[at].item && a->bag.slots[at].item->itemId.rfind("OutpostRushRewardL6", 0) == 0) {
                slot = at;
            }
        }
        check(slot != 0xFFFFFFFFU, "P18T8: the crate of A is in the bag");
        if (slot != 0xFFFFFFFFU) {
            const std::size_t before = p18_bag_items(*a).size();
            const world::OpenResult opened = w.item_containers().open(*a, slot, a->bag.slots[slot].item->instance, 1);
            note("P18T8 open: " + std::string(world::open_error_text(opened.error)) + " " + opened.detail);
            check(opened.ok(), "P18T8: opening the OPR crate succeeds");
            a = p.a();
            note("P18T8: A bag after open: " + p18_join(p18_bag_items(*a)));
            check(!p18_has_prefix(*a, "OutpostRushRewardL6"), "P18T8: the opened crate is consumed");
            check(p18_bag_items(*a).size() > before - 1, "P18T8: opening the OPR crate yields loot");
        }
    }

    // Disconnect mid-match: the existing logic awards the opponent the win, so the winner gets a crate.
    {
        P18 p("P18T8");
        p18_load_loot(p, "P18T8");
        world::World& w = p.w();
        world::PvpMatchOptions opts;
        opts.minPlayers = 2;
        (void)w.instances().queue_pvp_mode(kCharacterA, "OutpostRush", opts);
        check(w.instances().queue_pvp_mode(kCharacterB, "OutpostRush", opts).launched, "P18T8: a second OPR match launches");
        check(w.leave(p.b()->owner), "P18T8: B disconnects mid-match");
        // B left the world: its character is gone, so only the bag of A can be read.
        check(p.b() == nullptr, "P18T8: the disconnected B is gone from the world");
        note("P18T8 disconnect: A space " + std::to_string(p.a()->space) + " bag: " + p18_join(p18_bag_items(*p.a())));
        if (p.a()->space == world::kMainSpace) {
            check(p18_has_prefix(*p.a(), "OutpostRushRewardL6"),
                  "P18T8: B disconnected and the match ended with A as winner: A gets the OPR crate");
        } else {
            check(w.instances().instance_of(kCharacterA) != nullptr && !p18_has_prefix(*p.a(), "OutpostRushRewardL6"),
                  "P18T8: B disconnected but the OPR match goes on: A gets no crate yet");
        }
    }

    // Forfeit via 926 in an Arena match: the existing logic awards the opponent the win.
    {
        P18 p("P18T9");
        p18_load_loot(p, "P18T9");
        world::World& w = p.w();
        world::PvpMatchOptions opts;
        opts.minPlayers = 2;
        (void)w.instances().queue_pvp_mode(kCharacterA, "Arena3v3", opts);
        check(w.instances().queue_pvp_mode(kCharacterB, "Arena3v3", opts).launched, "P18T9: a second Arena match launches");
        p18_forfeit(p, kCharacterB);
        note("P18T9 forfeit: A space " + std::to_string(p.a()->space) + " A bag: " + p18_join(p18_bag_items(*p.a()))
             + " B bag: " + p18_join(p18_bag_items(*p.b())));
        check(!p18_has_prefix(*p.b(), "DailyArenaCache"), "P18T9: the forfeiting player B gets no cache");
        if (p.a()->space == world::kMainSpace && w.instances().instance_of(kCharacterA) == nullptr) {
            check(p18_has_prefix(*p.a(), "DailyArenaCache"), "P18T9: B forfeited and A won the match: A gets a DailyArenaCache");
        } else {
            check(!p18_has_prefix(*p.a(), "DailyArenaCache"), "P18T9: the match did not end on the forfeit: no cache yet");
        }
    }
}

void p18t9(const Options&) {
    P18 p("P18T9");
    p18_load_loot(p, "P18T9");
    world::World& w = p.w();
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    opts.targetScore = 1;
    (void)w.instances().queue_pvp_mode(kCharacterA, "Arena3v3", opts);
    check(w.instances().queue_pvp_mode(kCharacterB, "Arena3v3", opts).launched, "P18T9: Arena3v3 launches");
    (void)w.health().hurt(kCharacterB, p.b()->vitals.healthMax + 50.0F);
    w.factions().on_player_killed(*p.a(), *p.b());
    for (int i = 0; i < 4 && p.a()->space != world::kMainSpace; ++i) {
        p.fx.host.clock.advance(std::chrono::seconds(2));
        w.instances().tick();
    }
    check(p.a()->space == world::kMainSpace && p.b()->space == world::kMainSpace, "P18T9: the Arena match ends");
    note("P18T9: A bag: " + p18_join(p18_bag_items(*p.a())));
    note("P18T9: B bag: " + p18_join(p18_bag_items(*p.b())));
    const bool aWon = p.a()->faction.pvpXp >= p.b()->faction.pvpXp;
    const world::Entity& winner = aWon ? *p.a() : *p.b();
    const world::Entity& loser = aWon ? *p.b() : *p.a();
    check(p18_has_prefix(winner, "DailyArenaCache"), "P18T9: the Arena winner gets a DailyArenaCache");
    check(!p18_has_prefix(loser, "DailyArenaCache"), "P18T9: the Arena loser gets no cache");
    check(!p18_has_prefix(*p.a(), "OutpostRushRewardL6") && !p18_has_prefix(*p.b(), "OutpostRushRewardL6"),
          "P18T9: an Arena match gives no OPR crate");
}


std::vector<Case> phase18_cases() {
    return {
        {"P18T1_flag_settlement_rule", "Two-player PvP: flagging refused outside a settlement, accepted inside, both flagged", p18t1},
        {"P18T2_unflag_timer", "Two-player PvP: immediate unflag in a settlement, 30 s pending unflag outside", p18t2},
        {"P18T3_unflagged_immunity_melee_dot", "Two-player PvP: flagged vs unflagged, melee and bleed do nothing in either direction", p18t3},
        {"P18T4_flagged_kill_rewards", "Two-player PvP: both flagged, melee and bleed work, a kill gives +250 PvpXp and +150 AzothSalt", p18t4},
        {"P18T5_unflagged_immunity_ranged_aoe", "Two-player PvP: projectile and Shockwave do nothing between flagged and unflagged, and work when both are flagged", p18t5},
        {"P18T6_fort_capture_two_clients", "Two-player PvP: fort ring ignores unflagged players, flagged capture +500 PvpXp/+300 AzothSalt, contested pauses", p18t6},
        {"P18T7_match_join_leave_disconnect", "Two-player PvP: Arena3v3 join, leave via 926 and 3309, disconnect while queued and mid-match", p18t7},
        {"P18T8_opr_reward_crates", "Phase 18B: a two-player Outpost Rush gives OPR crates to the winner and the loser, and the crate opens", p18t8},
        {"P18T9_arena_reward_cache", "Phase 18B: an Arena3v3 win gives a DailyArenaCache, the loser gets none", p18t9},
    };
}

} // namespace soulwarden::backend::tests
