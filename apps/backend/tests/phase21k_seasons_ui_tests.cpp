
// Phase 21K-UI: native Season Pass, Journey, and Activity Card state and RPC codecs (client 22469132).

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "gamedata/season10_tables.h"
#include "server/hub/wire.h"
#include "server/rep/seasons_messages.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/mission_qg6b_fixture.h"
#include "world/entity.h"
#include "world/seasons.h"

namespace soulwarden::backend::tests {
namespace {

using server::hub::Bytes;
using server::hub::Reader;

struct TailReader {
    std::span<const std::uint8_t> data;
    std::size_t pos{0};
    bool ok{true};

    std::uint8_t u8() {
        if (!ok || pos >= data.size()) {
            ok = false;
            return 0;
        }
        return data[pos++];
    }
    std::uint16_t u16() {
        const std::uint16_t hi = u8();
        const std::uint16_t lo = u8();
        return static_cast<std::uint16_t>((hi << 8) | lo);
    }
    std::uint32_t u32() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            value = (value << 8) | u8();
        }
        return value;
    }
    std::uint64_t u64() {
        std::uint64_t value = 0;
        for (int i = 0; i < 8; ++i) {
            value = (value << 8) | u8();
        }
        return value;
    }
    std::uint64_t size_code() {
        const std::uint8_t first = u8();
        if (!ok) {
            return 0;
        }
        const unsigned extra = first >= 0xF0U ? 4U : first >= 0xE0U ? 3U : first >= 0xC0U ? 2U : first >= 0x80U ? 1U : 0U;
        const unsigned shift = first >= 0xF0U ? 3U : first >= 0xE0U ? 4U : first >= 0xC0U ? 5U : 6U;
        std::uint64_t value = extra == 0U ? first : (first & ((1U << shift) - 1U));
        for (unsigned i = 0; i < extra; ++i) {
            value |= static_cast<std::uint64_t>(u8()) << (shift + 8U * i);
        }
        return value;
    }
};

bool rep_header(TailReader& r, std::uint64_t& count) {
    if (r.size_code() != 0U || r.u8() != 1U) {
        return false;
    }
    (void)r.size_code();
    count = r.size_code();
    return r.ok && count <= 4096U;
}

bool rep_u16(TailReader& r, std::vector<std::uint16_t>& out) {
    std::uint64_t count = 0;
    if (!rep_header(r, count)) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        out.push_back(r.u16());
    }
    return r.ok;
}

bool rep_u32(TailReader& r, std::vector<std::uint32_t>& out) {
    std::uint64_t count = 0;
    if (!rep_header(r, count)) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        out.push_back(r.u32());
    }
    return r.ok;
}

bool rep_u64(TailReader& r, std::vector<std::uint64_t>& out) {
    std::uint64_t count = 0;
    if (!rep_header(r, count)) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        out.push_back(r.u64());
    }
    return r.ok;
}

bool rep_u8(TailReader& r, std::vector<std::uint8_t>& out) {
    std::uint64_t count = 0;
    if (!rep_header(r, count)) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        out.push_back(r.u8());
    }
    return r.ok;
}

struct Decoded5485 {
    bool ok{false};
    std::uint8_t cardTemplate{0};
    std::vector<std::uint16_t> claimedTasks;
    std::vector<std::uint16_t> stamped;
    std::vector<std::uint16_t> wild;
    bool rewardClaimed{false};
    std::uint8_t rerollCount{0};
    std::vector<std::uint32_t> activitiesTasks;
    std::uint16_t cardCount{0};
    std::uint16_t wildStampCount{0};
    bool initialized{false};
    std::vector<std::uint32_t> seasonIds;
    std::vector<std::uint8_t> bitmaskCount;
    std::vector<std::uint64_t> seasonXp;
    std::vector<std::uint64_t> redeem;
    std::vector<std::uint64_t> escrow;
    std::vector<std::uint64_t> foreignEscrow;
    unsigned fields{0};
};

Decoded5485 decode_5485(std::span<const std::uint8_t> state) {
    Decoded5485 out;
    TailReader r{state};
    if (r.u8() != 1U) {
        return out;
    }
    unsigned maskIndex = 0;
    for (;;) {
        const std::uint8_t mask = r.u8();
        if (!r.ok) {
            return out;
        }
        for (unsigned bit = 0; bit < 7U; ++bit) {
            if ((mask & static_cast<std::uint8_t>(1U << bit)) == 0U) {
                continue;
            }
            const unsigned field = maskIndex * 7U + bit;
            ++out.fields;
            switch (field) {
            case 0:
                out.cardTemplate = r.u8();
                break;
            case 1:
                if (!rep_u16(r, out.claimedTasks)) {
                    return out;
                }
                break;
            case 2:
                if (!rep_u16(r, out.stamped)) {
                    return out;
                }
                break;
            case 3:
                if (!rep_u16(r, out.wild)) {
                    return out;
                }
                break;
            case 4:
                out.rewardClaimed = r.u8() != 0U;
                break;
            case 5:
                out.rerollCount = r.u8();
                break;
            case 6: {
                const std::uint64_t count = r.size_code();
                if (!r.ok || count > 256U) {
                    return out;
                }
                for (std::uint64_t i = 0; i < count; ++i) {
                    out.activitiesTasks.push_back(r.u32());
                }
                break;
            }
            case 7:
                out.cardCount = r.u16();
                break;
            case 8:
                out.wildStampCount = r.u16();
                break;
            case 9:
                (void)r.u64();
                break;
            case 10:
                (void)r.u8();
                break;
            case 11:
                (void)r.u16();
                break;
            case 12:
                out.initialized = r.u8() != 0U;
                break;
            case 13:
                if (!rep_u32(r, out.seasonIds)) {
                    return out;
                }
                break;
            case 14:
                if (!rep_u8(r, out.bitmaskCount)) {
                    return out;
                }
                break;
            case 15:
                if (!rep_u64(r, out.seasonXp)) {
                    return out;
                }
                break;
            case 16:
                if (!rep_u64(r, out.redeem)) {
                    return out;
                }
                break;
            case 17:
                if (!rep_u64(r, out.escrow)) {
                    return out;
                }
                break;
            case 18:
                if (!rep_u64(r, out.foreignEscrow)) {
                    return out;
                }
                break;
            case 19:
                (void)r.u64();
                break;
            default:
                return out;
            }
            if (!r.ok) {
                return out;
            }
        }
        if ((mask & 0x80U) == 0U) {
            break;
        }
        ++maskIndex;
        if (maskIndex > 8U) {
            return out;
        }
    }
    out.ok = r.ok && r.pos == state.size() && out.fields == 20U;
    return out;
}

struct Decoded5606 {
    bool ok{false};
    bool initialized{false};
    std::vector<std::uint32_t> groups;
    std::vector<std::uint16_t> counts;
    std::vector<std::uint16_t> indexes;
    std::vector<std::uint32_t> values;
    unsigned fields{0};
};

Decoded5606 decode_5606(std::span<const std::uint8_t> state) {
    Decoded5606 out;
    TailReader r{state};
    if (r.u8() != 1U) {
        return out;
    }
    unsigned maskIndex = 0;
    for (;;) {
        const std::uint8_t mask = r.u8();
        if (!r.ok) {
            return out;
        }
        for (unsigned bit = 0; bit < 7U; ++bit) {
            if ((mask & static_cast<std::uint8_t>(1U << bit)) == 0U) {
                continue;
            }
            const unsigned field = maskIndex * 7U + bit;
            ++out.fields;
            switch (field) {
            case 0:
                out.initialized = r.u8() != 0U;
                break;
            case 1:
                if (!rep_u32(r, out.groups)) {
                    return out;
                }
                break;
            case 2:
                if (!rep_u16(r, out.counts)) {
                    return out;
                }
                break;
            case 3:
                if (!rep_u16(r, out.indexes)) {
                    return out;
                }
                break;
            case 4:
                if (!rep_u32(r, out.values)) {
                    return out;
                }
                break;
            default:
                return out;
            }
            if (!r.ok) {
                return out;
            }
        }
        if ((mask & 0x80U) == 0U) {
            break;
        }
        ++maskIndex;
    }
    out.ok = r.ok && r.pos == state.size();
    return out;
}

struct Decoded911 {
    bool ok{false};
    std::vector<std::uint32_t> ids;
    std::vector<std::uint16_t> ranks;
    std::vector<std::uint64_t> points;
};

Decoded911 decode_911(std::span<const std::uint8_t> state) {
    Decoded911 out;
    TailReader r{state};
    if (r.u8() != 1U) {
        return out;
    }
    unsigned maskIndex = 0;
    for (;;) {
        const std::uint8_t mask = r.u8();
        if (!r.ok) {
            return out;
        }
        for (unsigned bit = 0; bit < 7U; ++bit) {
            if ((mask & static_cast<std::uint8_t>(1U << bit)) == 0U) {
                continue;
            }
            const unsigned field = maskIndex * 7U + bit;
            if (field == 0U) {
                if (!rep_u32(r, out.ids)) {
                    return out;
                }
            } else if (field == 1U) {
                if (!rep_u16(r, out.ranks)) {
                    return out;
                }
            } else if (field == 2U) {
                if (!rep_u64(r, out.points)) {
                    return out;
                }
            } else {
                return out;
            }
        }
        if ((mask & 0x80U) == 0U) {
            break;
        }
        ++maskIndex;
    }
    out.ok = r.ok && r.pos == state.size() && out.ids.size() == out.ranks.size() && out.ids.size() == out.points.size();
    return out;
}

world::Entity* entered_character(missionfix::Factions& fx) {
    fx.start_factions();
    world::Entity* character = fx.entity(missionfix::kCharacterA);
    if (character != nullptr) {
        fx.host.world.seasons().entered(*character);
    }
    return character;
}

void p21k_ui_slot72(const Options&) {
    missionfix::Factions fx;
    world::Entity* character = entered_character(fx);
    check(character != nullptr && character->seasonSnapshot.initialized, "P21K-UI1: the entered character has a season snapshot");
    if (character == nullptr) {
        return;
    }
    ManualClock clock;
    const Bytes state = server::rep::encode_seasons_rewards_state(*character, server::rep::View::owner, clock);
    const Decoded5485 decoded = decode_5485(state);
    const auto& snap = character->seasonSnapshot;
    check(decoded.ok, "P21K-UI1: slot 72 type 5485 decodes with 20 fields and no unread byte");
    check(decoded.initialized && decoded.cardTemplate == snap.cardTemplate,
          "P21K-UI1: 5485 is initialized and carries the card template");
    check(decoded.claimedTasks.size() == snap.claimedTasksMask.size(), "P21K-UI1: 5485 claimedTasks has the snapshot words");
    check(decoded.stamped.size() == 1U && decoded.stamped[0] == snap.stampedMask,
          "P21K-UI1: 5485 stampedSquares matches the snapshot");
    check(decoded.wild.size() == 1U && decoded.wild[0] == snap.wildStampedMask,
          "P21K-UI1: 5485 wildStampedSquares matches the snapshot");
    check(decoded.activitiesTasks == snap.activitiesTasks && decoded.activitiesTasks.size() == gamedata::kSeason10TasksPerList,
          "P21K-UI1: 5485 activitiesTasks is the plain list of 21 task ids");
    check(decoded.seasonIds.size() == 1U && decoded.seasonIds[0] == gamedata::kSeason10IdCrc,
          "P21K-UI1: 5485 SeasonIds is season10");
    check(decoded.bitmaskCount.size() == 1U && decoded.bitmaskCount[0] == gamedata::kSeason10BitmaskWords,
          "P21K-UI1: 5485 SeasonBitmaskCount is 5");
    check(decoded.seasonXp.size() == 1U && decoded.seasonXp[0] == snap.seasonXp,
          "P21K-UI1: 5485 SeasonXpBySeason matches the snapshot");
    check(decoded.redeem.size() == gamedata::kSeason10BitmaskWords && decoded.escrow.size() == gamedata::kSeason10BitmaskWords
              && decoded.foreignEscrow.size() == gamedata::kSeason10BitmaskWords,
          "P21K-UI1: 5485 redeem and escrow bitmasks have 5 words");
    check(decoded.rerollCount == snap.rerollCount && decoded.cardCount == snap.cardCount
              && decoded.rewardClaimed == snap.rewardClaimed,
          "P21K-UI1: 5485 card count, reroll count, and reward flag match the snapshot");
}

void p21k_ui_slot73(const Options&) {
    missionfix::Factions fx;
    world::Entity* character = entered_character(fx);
    check(character != nullptr && character->seasonSnapshot.initialized, "P21K-UI2: the entered character has a season snapshot");
    if (character == nullptr) {
        return;
    }
    ManualClock clock;
    const Bytes state = server::rep::encode_seasons_state(*character, server::rep::View::owner, clock);
    const Decoded5606 decoded = decode_5606(state);
    const auto& snap = character->seasonSnapshot;
    check(decoded.ok && decoded.initialized && decoded.fields == 5U, "P21K-UI2: slot 73 type 5606 decodes all 5 fields");
    check(decoded.groups.size() == 2U && decoded.groups[0] == gamedata::kSeason10IdCrc
              && decoded.groups[1] == gamedata::kActivitiesCurrentTasksGroupCrc,
          "P21K-UI2: 5606 groupList is season10 and activitiescurrenttasks");
    check(decoded.counts.size() == 2U && decoded.counts[0] == snap.journeyStats.size()
              && decoded.counts[1] == snap.activityStats.size(),
          "P21K-UI2: 5606 groupCountList matches the journey and activity stat counts");
    check(decoded.indexes.size() == snap.journeyStats.size() + snap.activityStats.size()
              && decoded.values.size() == decoded.indexes.size(),
          "P21K-UI2: 5606 stat index and value lists cover both groups");
    bool same = decoded.indexes.size() == snap.journeyStats.size() + snap.activityStats.size();
    std::size_t at = 0;
    for (const auto& stat : snap.journeyStats) {
        same = same && at < decoded.indexes.size() && decoded.indexes[at] == stat.statIndex && decoded.values[at] == stat.value;
        ++at;
    }
    for (const auto& stat : snap.activityStats) {
        same = same && at < decoded.indexes.size() && decoded.indexes[at] == stat.statIndex && decoded.values[at] == stat.value;
        ++at;
    }
    check(same, "P21K-UI2: 5606 stat indexes and values match the snapshot");
}

void p21k_ui_season_pass(const Options&) {
    missionfix::Factions fx;
    world::Entity* character = entered_character(fx);
    check(character != nullptr && character->seasonSnapshot.initialized, "P21K-UI3: the entered character has a season snapshot");
    if (character == nullptr) {
        return;
    }
    (void)fx.host.world.seasons().award_xp(missionfix::kCharacterA, 2750, "p21k-ui");
    fx.host.world.seasons().sync_entity_snapshot(*character);
    ManualClock clock;
    const Bytes state = server::rep::encode_categorical_state(*character, server::rep::View::owner, clock);
    const Decoded911 decoded = decode_911(state);
    check(decoded.ok, "P21K-UI3: slot 65 type 911 decodes its three lists");
    std::size_t found = decoded.ids.size();
    unsigned copies = 0;
    for (std::size_t i = 0; i < decoded.ids.size(); ++i) {
        if (decoded.ids[i] == gamedata::kSeasonPassProgressionCrc) {
            found = i;
            ++copies;
        }
    }
    check(copies == 1U && found < decoded.ids.size(), "P21K-UI3: 911 contains SeasonPass (0x1955870E) once");
    if (found < decoded.ids.size()) {
        check(decoded.ranks[found] == character->seasonSnapshot.seasonLevel
                  && decoded.points[found] == character->seasonSnapshot.seasonXp,
              "P21K-UI3: SeasonPass rank is the season level and points are the season XP");
        check(character->seasonSnapshot.seasonLevel >= 1U && character->seasonSnapshot.seasonXp >= 2750ULL,
              "P21K-UI3: 2750 XP is season level 1");
    }
    bool bit = false;
    for (const std::uint32_t index : character->entitlements) {
        bit = bit || index == gamedata::kEntitlementSeasonPassPurchaseSeason10Bit;
    }
    check(bit, "P21K-UI3: the owner entitlements contain premium bit 3318");
}

Bytes header(std::uint64_t target, std::uint64_t entity) {
    server::hub::Writer writer;
    writer.u64(target);
    writer.u64(entity);
    return writer.data();
}

void p21k_ui_rpc_codecs(const Options&) {
    constexpr std::uint64_t target = 0x1122334455667788ULL;
    constexpr std::uint64_t entity = 0x0102030405060708ULL;
    const gamedata::Season10RewardEntry* reward = gamedata::find_season10_pass_reward(0, false);
    check(reward != nullptr, "P21K-UI4: Season 10 has a free level 0 reward");
    const std::uint32_t rewardCrc = reward != nullptr ? reward->rewardCrc : 0U;

    server::hub::Writer redeem;
    redeem.u64(target);
    redeem.u64(entity);
    redeem.u32(gamedata::kSeason10IdCrc);
    redeem.u32(rewardCrc);
    const auto redeemReq = server::rep::read_redeem_seasons_reward_request(redeem.data());
    check(redeemReq && redeem.data().size() == 24U && redeemReq->call.target == target && redeemReq->call.entity == entity
              && redeemReq->seasonCrc == gamedata::kSeason10IdCrc && redeemReq->rewardCrc == rewardCrc,
          "P21K-UI4: 5611 round-trips season crc and reward crc");
    const Bytes redeemReply = server::rep::write_redeem_seasons_reward_response(
        target, entity, gamedata::kSeason10IdCrc, rewardCrc, server::rep::kSeasonsResultSuccess);
    Reader rr(redeemReply);
    const std::uint64_t rt = rr.u64();
    const std::uint64_t re = rr.u64();
    const std::uint32_t rs = rr.u32();
    const std::uint32_t rw = rr.u32();
    const std::uint32_t result = rr.u32();
    check(redeemReply.size() == 28U && rr.ok() && rr.left() == 0 && rt == target && re == entity
              && rs == gamedata::kSeason10IdCrc && rw == rewardCrc && result == server::rep::kSeasonsResultSuccess,
          "P21K-UI4: 5629 is 28 bytes and round-trips three u32s (season, reward, result)");

    server::hub::Writer stamp;
    stamp.u64(target);
    stamp.u64(entity);
    stamp.u32(0x01020304U);
    stamp.u8(3);
    stamp.u8(2);
    stamp.u8(1);
    stamp.u8(1);
    const auto stampReq = server::rep::read_activities_stamp_square_request(stamp.data());
    check(stampReq && stamp.data().size() == 24U && stampReq->taskCrc == 0x01020304U && stampReq->taskIndex == 3U
              && stampReq->col == 2U && stampReq->row == 1U && stampReq->useWildStamp,
          "P21K-UI4: 5645 round-trips task crc, task index, col, row, and wild flag");
    const Bytes stampReply = server::rep::write_activities_result_response(target, entity, server::rep::kSeasonsResultSuccess);
    Reader sr(stampReply);
    check(stampReply.size() == 20U && sr.u64() == target && sr.u64() == entity && sr.u32() == 1U && sr.left() == 0,
          "P21K-UI4: 5686 round-trips the result u32");

    const Bytes only = header(target, entity);
    const auto newCard = server::rep::read_seasons_header_only(only);
    const auto reroll = server::rep::read_seasons_header_only(only);
    check(only.size() == 16U && newCard && reroll && newCard->target == target && reroll->entity == entity,
          "P21K-UI4: 5647 and 5648 round-trip the 16-byte component call");
    const Bytes cardReply = server::rep::write_activities_result_response(target, entity, server::rep::kSeasonsResultFailure);
    Reader cr(cardReply);
    check(cardReply.size() == 20U && cr.u64() == target && cr.u64() == entity && cr.u32() == 0U && cr.left() == 0,
          "P21K-UI4: 5687 and 5688 round-trip the result u32");
}

const Sent* find_sent(const FakeClient& client, std::uint32_t type) {
    for (const Sent& sent : client.got) {
        if (sent.type == type) {
            return &sent;
        }
    }
    return nullptr;
}

void send_rpc(missionfix::Factions& fx, const world::Entity& ent, std::uint32_t type, const Bytes& body) {
    fx.clientA.got.clear();
    fx.host.datagram(fx.clientA.peer, fx.clientA.component_message(type, ent.actor.bytes, body));
    fx.host.steps(3, {&fx.clientA, &fx.clientB});
}

void p21k_ui_rpc_session(const Options&) {
    missionfix::Factions fx;
    world::Entity* character = entered_character(fx);
    check(character != nullptr, "P21K-UI5: character A is in the world");
    if (character == nullptr) {
        return;
    }
    const std::uint64_t entity = character->id;
    constexpr std::uint64_t target = 0xABCDEF0123456789ULL;
    const gamedata::Season10RewardEntry* reward = gamedata::find_season10_pass_reward(0, false);
    const std::uint32_t rewardCrc = reward != nullptr ? reward->rewardCrc : 0U;

    server::hub::Writer redeem;
    redeem.u64(target);
    redeem.u64(entity);
    redeem.u32(gamedata::kSeason10IdCrc);
    redeem.u32(rewardCrc);
    send_rpc(fx, *character, server::rep::kTypeRequestRedeemSeasonsReward, redeem.data());
    const Sent* redeemReply = find_sent(fx.clientA, server::rep::kTypeOnRedeemSeasonsRewardResponse);
    bool redeemOk = false;
    if (redeemReply != nullptr && redeemReply->body.size() == 28U) {
        Reader r(redeemReply->body);
        const std::uint64_t rt = r.u64();
        const std::uint64_t re = r.u64();
        const std::uint32_t season = r.u32();
        const std::uint32_t gotReward = r.u32();
        const std::uint32_t result = r.u32();
        redeemOk = r.ok() && r.left() == 0 && rt == target && re == entity && season == gamedata::kSeason10IdCrc
            && gotReward == rewardCrc && (result == 0U || result == 1U);
    }
    check(redeemOk, "P21K-UI5: session reply 5629 echoes season crc, reward crc, and result as three u32s");

    const auto tasks = gamedata::season10_activity_list_for_card(1);
    server::hub::Writer stamp;
    stamp.u64(target);
    stamp.u64(entity);
    stamp.u32(tasks[0]);
    stamp.u8(0);
    stamp.u8(0);
    stamp.u8(0);
    stamp.u8(1);
    send_rpc(fx, *character, server::rep::kTypeActivitiesRequestStampSquare, stamp.data());
    const Sent* stampReply = find_sent(fx.clientA, server::rep::kTypeOnActivitiesStampResponse);
    bool stampOk = false;
    if (stampReply != nullptr && stampReply->body.size() == 20U) {
        Reader r(stampReply->body);
        stampOk = r.u64() == target && r.u64() == entity && r.u32() <= 1U && r.left() == 0;
    }
    check(stampOk, "P21K-UI5: session reply 5686 carries the stamp result");

    const Bytes only = header(target, entity);
    send_rpc(fx, *character, server::rep::kTypeActivitiesRequestNewCard, only);
    const Sent* cardReply = find_sent(fx.clientA, server::rep::kTypeOnActivitiesNewCardResponse);
    bool cardOk = false;
    if (cardReply != nullptr && cardReply->body.size() == 20U) {
        Reader r(cardReply->body);
        cardOk = r.u64() == target && r.u64() == entity && r.u32() <= 1U && r.left() == 0;
    }
    check(cardOk, "P21K-UI5: session reply 5687 carries the new-card result");

    send_rpc(fx, *character, server::rep::kTypeActivitiesRequestReroll, only);
    const Sent* rerollReply = find_sent(fx.clientA, server::rep::kTypeOnActivitiesRerollResponse);
    bool rerollOk = false;
    if (rerollReply != nullptr && rerollReply->body.size() == 20U) {
        Reader r(rerollReply->body);
        rerollOk = r.u64() == target && r.u64() == entity && r.u32() <= 1U && r.left() == 0;
    }
    check(rerollOk, "P21K-UI5: session reply 5688 carries the reroll result");
}

} // namespace

std::vector<Case> phase21k_seasons_ui_cases() {
    return {
        {"P21K-UI1", "slot 72 seasons rewards state", p21k_ui_slot72},
        {"P21K-UI2", "slot 73 tracked stat state", p21k_ui_slot73},
        {"P21K-UI3", "slot 65 SeasonPass progression", p21k_ui_season_pass},
        {"P21K-UI4", "season RPC codec round-trips", p21k_ui_rpc_codecs},
        {"P21K-UI5", "season RPC session round-trips", p21k_ui_rpc_session},
    };
}

} // namespace soulwarden::backend::tests
