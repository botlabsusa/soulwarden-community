#include "world/p2p_trade.h"

#include <algorithm>
#include <set>
#include <unordered_map>

#include <array>
#include "core/logging/log.h"
#include "gamedata/item_catalog.h"
#include "state/store.h"
#include "world/inventory.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr std::uint32_t kFlagBound = 1U;
constexpr std::uint32_t kFlagLocked = 2U;

std::string hex16(const std::array<std::uint8_t, 16>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32U, '0');
    for (std::size_t i = 0; i < 16U; ++i) {
        out[i * 2U] = kHex[(bytes[i] >> 4U) & 0x0FU];
        out[i * 2U + 1U] = kHex[bytes[i] & 0x0FU];
    }
    return out;
}

std::string make_instance_id_hex() {
    const InstanceId id = make_instance_id();
    return hex16(id);
}

std::array<std::uint8_t, 16> parse_uuid16(std::string_view text) {
    std::array<std::uint8_t, 16> out{};
    std::size_t nibbles = 0;
    for (char ch : text) {
        if (ch == '-' || ch == '{' || ch == '}') {
            continue;
        }
        std::uint8_t v = 0;
        if (ch >= '0' && ch <= '9') {
            v = static_cast<std::uint8_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            v = static_cast<std::uint8_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            v = static_cast<std::uint8_t>(10 + (ch - 'A'));
        } else {
            break;
        }
        if (nibbles >= 32U) {
            break;
        }
        if ((nibbles & 1U) == 0U) {
            out[nibbles >> 1U] = static_cast<std::uint8_t>(v << 4U);
        } else {
            out[nibbles >> 1U] |= v;
        }
        ++nibbles;
    }
    return out;
}

std::array<std::uint8_t, 16> make_invite_uuid(std::uint64_t seq) {
    std::array<std::uint8_t, 16> out{};
    out[0] = 0x21U;
    out[1] = 0xE0U;
    for (int i = 0; i < 8; ++i) {
        out[8 + i] = static_cast<std::uint8_t>((seq >> (56 - i * 8)) & 0xFFU);
    }
    out[6] = static_cast<std::uint8_t>((out[6] & 0x0FU) | 0x40U);
    out[8] = static_cast<std::uint8_t>((out[8] & 0x3FU) | 0x80U);
    return out;
}

std::vector<ItemInstance> build_offered_instances(const Entity* owner, const std::vector<TradeOfferedItem>& offered) {
    std::vector<ItemInstance> out;
    if (owner == nullptr) {
        return out;
    }
    out.reserve(offered.size());
    for (const TradeOfferedItem& item : offered) {
        const auto targetUuid = parse_uuid16(item.instanceId);
        bool matched = false;
        for (const BagSlot& slot : owner->bag.slots) {
            if (slot.item && slot.item->instance == targetUuid) {
                ItemInstance copy = *slot.item;
                copy.quantity = item.quantity;
                out.push_back(std::move(copy));
                matched = true;
                break;
            }
        }
        if (!matched) {
            ItemInstance fallback;
            fallback.instance = targetUuid;
            fallback.quantity = item.quantity;
            fallback.index = 1U;
            out.push_back(std::move(fallback));
        }
    }
    return out;
}

bool can_receive_items(const Entity* receiver, std::size_t incomingCount) {
    if (receiver == nullptr) {
        return false;
    }
    if (incomingCount == 0U) {
        return true;
    }
    std::size_t occupied = 0U;
    for (const BagSlot& slot : receiver->bag.slots) {
        if (slot.item) {
            ++occupied;
        }
    }
    return occupied + incomingCount <= kMaxContainerSlots;
}

} // namespace

P2PTradeManager::P2PTradeManager(World& world) : m_world(world) {}

TradeSession* P2PTradeManager::find_session_mut(const std::string& characterId) {
    const auto it = m_charToSession.find(characterId);
    if (it == m_charToSession.end()) {
        return nullptr;
    }
    const auto sit = m_sessions.find(it->second);
    return sit != m_sessions.end() ? &sit->second : nullptr;
}

TradeSide* P2PTradeManager::side_of(TradeSession& session, const std::string& characterId) {
    if (session.a.characterId == characterId) {
        return &session.a;
    }
    if (session.b.characterId == characterId) {
        return &session.b;
    }
    return nullptr;
}

TradeSide* P2PTradeManager::other_side(TradeSession& session, const std::string& characterId) {
    if (session.a.characterId == characterId) {
        return &session.b;
    }
    if (session.b.characterId == characterId) {
        return &session.a;
    }
    return nullptr;
}

bool P2PTradeManager::in_range(const std::string& charA, const std::string& charB) const {
    const Entity* a = m_world.find_character(charA);
    const Entity* b = m_world.find_character(charB);
    if (a == nullptr || b == nullptr || a->owner == 0 || b->owner == 0 || a->space != b->space) {
        return false;
    }
    return horizontal_distance(a->position, b->position) <= kTradeMaxRange;
}

TradeError P2PTradeManager::validate_item_tradeable(const std::string& itemId, std::uint32_t flags) const {
    if ((flags & kFlagBound) != 0U || (flags & kFlagLocked) != 0U) {
        return TradeError::boundItem;
    }
    const gamedata::ItemCatalog* catalog = m_world.options().itemCatalog;
    if (catalog != nullptr && catalog->loaded()) {
        const gamedata::ItemDefinition* def = catalog->find(itemId);
        if (def != nullptr && (def->bindOnPickup || def->removal_protected())) {
            return TradeError::boundItem;
        }
    }
    return TradeError::none;
}

void P2PTradeManager::sync_generic_invite_state(const PendingGenericInvite& inv) {
    GenericInviteSnapshot snap;
    snap.inviteId = inv.inviteId;
    snap.activityCrc = inv.activityCrc;
    snap.forwardType = inv.forwardType;
    snap.participants.push_back({parse_uuid16(inv.inviterCharacterId), 1U});
    snap.participants.push_back({parse_uuid16(inv.targetCharacterId), 0U});
    if (Entity* a = m_world.find_character(inv.inviterCharacterId); a != nullptr) {
        a->genericInvite = snap;
        m_world.touch(a->id, ComponentKey::genericInvite);
    }
    if (Entity* b = m_world.find_character(inv.targetCharacterId); b != nullptr) {
        b->genericInvite = snap;
        m_world.touch(b->id, ComponentKey::genericInvite);
    }
}

void P2PTradeManager::clear_generic_invite_state(const std::string& characterId) {
    if (Entity* e = m_world.find_character(characterId); e != nullptr) {
        e->genericInvite = {};
        m_world.touch(e->id, ComponentKey::genericInvite);
    }
}

void P2PTradeManager::sync_trade_state(const TradeSession& session) {
    Entity* entA = m_world.find_character(session.a.characterId);
    Entity* entB = m_world.find_character(session.b.characterId);
    const std::vector<ItemInstance> itemsA = build_offered_instances(entA, session.a.items);
    const std::vector<ItemInstance> itemsB = build_offered_instances(entB, session.b.items);
    if (entA != nullptr) {
        P2PTradeSnapshot snap;
        snap.ownOfferedItems = itemsA;
        snap.ownOfferedCoin = session.a.coin;
        snap.ownOfferIsLockedIn = session.a.locked;
        snap.otherOfferedItems = itemsB;
        snap.otherOfferedCoin = session.b.coin;
        snap.otherOfferIsLockedIn = session.b.locked;
        snap.canReceiveOtherItems = can_receive_items(entA, itemsB.size());
        entA->p2pTrade = std::move(snap);
        m_world.touch(entA->id, ComponentKey::p2pTrade);
    }
    if (entB != nullptr) {
        P2PTradeSnapshot snap;
        snap.ownOfferedItems = itemsB;
        snap.ownOfferedCoin = session.b.coin;
        snap.ownOfferIsLockedIn = session.b.locked;
        snap.otherOfferedItems = itemsA;
        snap.otherOfferedCoin = session.a.coin;
        snap.otherOfferIsLockedIn = session.a.locked;
        snap.canReceiveOtherItems = can_receive_items(entB, itemsA.size());
        entB->p2pTrade = std::move(snap);
        m_world.touch(entB->id, ComponentKey::p2pTrade);
    }
}

void P2PTradeManager::clear_trade_state(const std::string& characterId) {
    if (Entity* e = m_world.find_character(characterId); e != nullptr) {
        e->p2pTrade = {};
        m_world.touch(e->id, ComponentKey::p2pTrade);
    }
}

TradeError P2PTradeManager::create_generic_invite(const std::string& inviterCharacterId,
                                                  std::uint32_t activityCrc,
                                                  std::uint8_t forwardType,
                                                  std::string_view targetIdOrName) {
    auto fail = [&](TradeError err) {
        if (SessionSink* sink = m_world.sink_for_character(inviterCharacterId); sink != nullptr) {
            sink->generic_invite_failed(activityCrc, static_cast<std::uint32_t>(err));
        }
        return err;
    };
    Entity* a = m_world.find_character(inviterCharacterId);
    if (a == nullptr || a->owner == 0) {
        return fail(TradeError::notOnline);
    }
    Entity* b = m_world.find_online_character_by_id_or_name(targetIdOrName);
    if (b == nullptr || b->owner == 0) {
        return fail(TradeError::notOnline);
    }
    if (b->characterId == inviterCharacterId) {
        return fail(TradeError::selfTarget);
    }
    if (m_world.store().is_blocked(a->characterId, b->characterId)
        || m_world.store().is_blocked(b->characterId, a->characterId)) {
        return fail(TradeError::blocked);
    }
    if (in_trade(a->characterId) || in_trade(b->characterId)
        || m_charToInvite.contains(a->characterId) || m_charToInvite.contains(b->characterId)) {
        return fail(TradeError::alreadyInTrade);
    }
    if (!in_range(a->characterId, b->characterId)) {
        return fail(TradeError::outOfRange);
    }
    const std::uint64_t id = m_nextInviteId++;
    PendingGenericInvite inv;
    inv.inviteId = make_invite_uuid(id);
    inv.activityCrc = activityCrc;
    inv.forwardType = forwardType;
    inv.inviterCharacterId = a->characterId;
    inv.targetCharacterId = b->characterId;
    m_invites.emplace(id, inv);
    m_charToInvite[a->characterId] = id;
    m_charToInvite[b->characterId] = id;
    sync_generic_invite_state(inv);
    return TradeError::none;
}

TradeError P2PTradeManager::reply_generic_invite(const std::string& characterId, bool accept) {
    const auto it = m_charToInvite.find(characterId);
    if (it == m_charToInvite.end()) {
        return TradeError::noSession;
    }
    const auto iit = m_invites.find(it->second);
    if (iit == m_invites.end()) {
        m_charToInvite.erase(it);
        return TradeError::noSession;
    }
    const PendingGenericInvite inv = iit->second;
    if (accept && characterId != inv.targetCharacterId) {
        return TradeError::noSession;
    }
    m_charToInvite.erase(inv.inviterCharacterId);
    m_charToInvite.erase(inv.targetCharacterId);
    m_invites.erase(iit);
    clear_generic_invite_state(inv.inviterCharacterId);
    clear_generic_invite_state(inv.targetCharacterId);
    if (!accept) {
        if (SessionSink* sink = m_world.sink_for_character(inv.inviterCharacterId); sink != nullptr) {
            sink->generic_invite_failed(inv.activityCrc, 1U);
        }
        return TradeError::none;
    }
    const TradeError err = start_session(inv.inviterCharacterId, inv.targetCharacterId);
    if (err != TradeError::none) {
        if (SessionSink* sink = m_world.sink_for_character(inv.inviterCharacterId); sink != nullptr) {
            sink->generic_invite_failed(inv.activityCrc, static_cast<std::uint32_t>(err));
        }
    }
    return err;
}

bool P2PTradeManager::cancel_generic_invite(const std::string& characterId) {
    const auto it = m_charToInvite.find(characterId);
    if (it == m_charToInvite.end()) {
        return false;
    }
    const auto iit = m_invites.find(it->second);
    if (iit == m_invites.end()) {
        m_charToInvite.erase(it);
        return false;
    }
    const PendingGenericInvite inv = iit->second;
    m_charToInvite.erase(inv.inviterCharacterId);
    m_charToInvite.erase(inv.targetCharacterId);
    m_invites.erase(iit);
    clear_generic_invite_state(inv.inviterCharacterId);
    clear_generic_invite_state(inv.targetCharacterId);
    const std::string& other = (characterId == inv.inviterCharacterId) ? inv.targetCharacterId : inv.inviterCharacterId;
    if (SessionSink* sink = m_world.sink_for_character(other); sink != nullptr) {
        sink->generic_invite_failed(inv.activityCrc, 1U);
    }
    return true;
}

std::optional<PendingGenericInvite> P2PTradeManager::pending_invite_of(const std::string& characterId) const {
    const auto it = m_charToInvite.find(characterId);
    if (it == m_charToInvite.end()) {
        return std::nullopt;
    }
    const auto iit = m_invites.find(it->second);
    return iit != m_invites.end() ? std::optional<PendingGenericInvite>(iit->second) : std::nullopt;
}

void P2PTradeManager::close_session(std::uint64_t sessionId) {
    const auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return;
    }
    m_charToSession.erase(it->second.a.characterId);
    m_charToSession.erase(it->second.b.characterId);
    m_sessions.erase(it);
}

TradeError P2PTradeManager::start_session(const std::string& initiatorCharacterId, std::string_view targetIdOrName) {
    Entity* a = m_world.find_character(initiatorCharacterId);
    if (a == nullptr || a->owner == 0) {
        return TradeError::notOnline;
    }
    Entity* b = m_world.find_online_character_by_id_or_name(targetIdOrName);
    if (b == nullptr || b->owner == 0) {
        return TradeError::notOnline;
    }
    if (b->characterId == initiatorCharacterId) {
        return TradeError::selfTarget;
    }
    if (m_world.store().is_blocked(a->characterId, b->characterId)
        || m_world.store().is_blocked(b->characterId, a->characterId)) {
        return TradeError::blocked;
    }
    if (in_trade(a->characterId) || in_trade(b->characterId)) {
        return TradeError::alreadyInTrade;
    }
    if (!in_range(a->characterId, b->characterId)) {
        return TradeError::outOfRange;
    }

    TradeSession session;
    session.id = m_nextSessionId++;
    session.a.characterId = a->characterId;
    session.b.characterId = b->characterId;
    const std::uint64_t id = session.id;
    const auto [inserted, ok] = m_sessions.emplace(id, std::move(session));
    (void)ok;
    m_charToSession[a->characterId] = id;
    m_charToSession[b->characterId] = id;
    sync_trade_state(inserted->second);
    if (SessionSink* sinkA = m_world.sink_for_character(a->characterId); sinkA != nullptr) {
        sinkA->trade_session_started(b->characterId);
    }
    if (SessionSink* sinkB = m_world.sink_for_character(b->characterId); sinkB != nullptr) {
        sinkB->trade_session_started(a->characterId);
    }

    log::write("world: p2p trade %llu started between %s and %s", static_cast<unsigned long long>(id),
               a->name.c_str(), b->name.c_str());
    return TradeError::none;
}

TradeError P2PTradeManager::update_coin(const std::string& characterId, std::uint64_t coin) {
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        return TradeError::noSession;
    }
    TradeSide* side = side_of(*session, characterId);
    if (side == nullptr) {
        return TradeError::noSession;
    }
    if (side->locked) {
        return TradeError::offerLocked;
    }
    const Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr || entity->owner == 0) {
        return TradeError::notOnline;
    }
    if (coin > entity->wallet.coin) {
        return TradeError::insufficientCoin;
    }
    side->coin = coin;
    session->a.confirmed = false;
    session->b.confirmed = false;
    sync_trade_state(*session);
    return TradeError::none;
}

TradeError P2PTradeManager::update_items(const std::string& characterId, const std::vector<TradeOfferedItem>& items) {
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        return TradeError::noSession;
    }
    TradeSide* side = side_of(*session, characterId);
    if (side == nullptr) {
        return TradeError::noSession;
    }
    if (side->locked) {
        return TradeError::offerLocked;
    }
    if (items.size() > kTradeMaxOfferedItems) {
        return TradeError::invalidItem;
    }
    const Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr || entity->owner == 0) {
        return TradeError::notOnline;
    }

    // Validate against authoritative SQLite bag rows right now (and again at commit time).
    const std::vector<state::ItemRow> stored = m_world.store().list_items(characterId);
    std::unordered_map<std::string, const state::ItemRow*> bagByInstance;
    for (const state::ItemRow& row : stored) {
        if (row.container == state::kContainerBag) {
            bagByInstance[row.instanceId] = &row;
        }
    }

    std::set<std::string> seen;
    for (const TradeOfferedItem& offer : items) {
        if (offer.instanceId.empty() || offer.quantity == 0U) {
            return TradeError::invalidItem;
        }
        if (!seen.insert(offer.instanceId).second) {
            return TradeError::duplicateItem;
        }
        const auto found = bagByInstance.find(offer.instanceId);
        if (found == bagByInstance.end() || found->second->quantity < offer.quantity) {
            return TradeError::invalidItem;
        }
        const TradeError tradeable = validate_item_tradeable(found->second->itemId, found->second->flags);
        if (tradeable != TradeError::none) {
            return tradeable;
        }
    }

    side->items = items;
    session->a.confirmed = false;
    session->b.confirmed = false;
    sync_trade_state(*session);
    return TradeError::none;
}

TradeError P2PTradeManager::lock_offer(const std::string& characterId) {
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        return TradeError::noSession;
    }
    TradeSide* side = side_of(*session, characterId);
    if (side == nullptr) {
        return TradeError::noSession;
    }
    side->locked = true;
    sync_trade_state(*session);
    return TradeError::none;
}

TradeError P2PTradeManager::cancel_lock(const std::string& characterId) {
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        return TradeError::noSession;
    }
    TradeSide* side = side_of(*session, characterId);
    if (side == nullptr) {
        return TradeError::noSession;
    }
    side->locked = false;
    // Prevent bait-and-switch: unlocking resets confirmations on BOTH sides.
    session->a.confirmed = false;
    session->b.confirmed = false;
    sync_trade_state(*session);
    return TradeError::none;
}

TradeError P2PTradeManager::commit_session(TradeSession& session) {
    const std::string charA = session.a.characterId;
    const std::string charB = session.b.characterId;
    Entity* entA = m_world.find_character(charA);
    Entity* entB = m_world.find_character(charB);
    if (entA == nullptr || entB == nullptr || entA->owner == 0 || entB->owner == 0) {
        return TradeError::notOnline;
    }
    if (!in_range(charA, charB)) {
        return TradeError::outOfRange;
    }

    // Re-read authoritative wallets & bag items from SQLite at commit time.
    const std::uint64_t coinA = m_world.store().currency(charA, state::kCurrencyCoin);
    const std::uint64_t coinB = m_world.store().currency(charB, state::kCurrencyCoin);
    if (coinA < session.a.coin || coinB < session.b.coin) {
        return TradeError::insufficientCoin;
    }
    const std::uint64_t newCoinA = (coinA - session.a.coin) + session.b.coin;
    const std::uint64_t newCoinB = (coinB - session.b.coin) + session.a.coin;
    if (newCoinA > kWalletLimit || newCoinB > kWalletLimit) {
        return TradeError::walletCapExceeded;
    }

    const std::vector<state::ItemRow> allA = m_world.store().list_items(charA);
    const std::vector<state::ItemRow> allB = m_world.store().list_items(charB);

    struct SidePlan {
        std::vector<std::string> removed;
        std::vector<state::ItemRow> updatedOrAdded;
        std::set<std::uint32_t> occupiedBagSlots;
        std::vector<state::ItemRow> outgoingTemplates;
        std::uint32_t nextChrono{1};
    };

    auto prepare_outgoing = [&](const TradeSide& side, const std::vector<state::ItemRow>& stored, SidePlan& plan) -> TradeError {
        std::unordered_map<std::string, const state::ItemRow*> bagByInstance;
        for (const state::ItemRow& row : stored) {
            if (row.container == state::kContainerBag) {
                bagByInstance[row.instanceId] = &row;
                plan.occupiedBagSlots.insert(row.slot);
                plan.nextChrono = std::max(plan.nextChrono, row.chrono + 1U);
            }
        }
        std::set<std::string> seen;
        for (const TradeOfferedItem& offer : side.items) {
            if (offer.instanceId.empty() || offer.quantity == 0U) {
                return TradeError::invalidItem;
            }
            if (!seen.insert(offer.instanceId).second) {
                return TradeError::duplicateItem;
            }
            const auto found = bagByInstance.find(offer.instanceId);
            if (found == bagByInstance.end() || found->second->quantity < offer.quantity) {
                return TradeError::invalidItem;
            }
            const state::ItemRow& src = *found->second;
            const TradeError tradeable = validate_item_tradeable(src.itemId, src.flags);
            if (tradeable != TradeError::none) {
                return tradeable;
            }
            state::ItemRow xfer = src;
            xfer.quantity = offer.quantity;
            xfer.instanceId = make_instance_id_hex();
            plan.outgoingTemplates.push_back(std::move(xfer));

            if (offer.quantity == src.quantity) {
                plan.removed.push_back(src.instanceId);
                plan.occupiedBagSlots.erase(src.slot);
            } else {
                state::ItemRow remaining = src;
                remaining.quantity -= offer.quantity;
                plan.updatedOrAdded.push_back(std::move(remaining));
            }
        }
        return TradeError::none;
    };

    SidePlan planA;
    SidePlan planB;
    if (const TradeError err = prepare_outgoing(session.a, allA, planA); err != TradeError::none) {
        return err;
    }
    if (const TradeError err = prepare_outgoing(session.b, allB, planB); err != TradeError::none) {
        return err;
    }

    // Place incoming items into each receiver's free bag slots (after freeing outgoing full-stack slots).
    auto place_incoming = [](const Entity& receiver,
                             const std::vector<state::ItemRow>& incoming,
                             SidePlan& receiverPlan) -> TradeError {
        const std::size_t capacity = kMaxContainerSlots;
        for (state::ItemRow item : incoming) {
            std::optional<std::uint32_t> freeSlot;
            for (std::uint32_t s = 0; s < static_cast<std::uint32_t>(capacity); ++s) {
                if (!receiverPlan.occupiedBagSlots.contains(s)) {
                    freeSlot = s;
                    break;
                }
            }
            if (!freeSlot.has_value()) {
                return TradeError::insufficientSpace;
            }
            item.container = state::kContainerBag;
            item.slot = *freeSlot;
            item.chrono = receiverPlan.nextChrono++;
            receiverPlan.occupiedBagSlots.insert(*freeSlot);
            receiverPlan.updatedOrAdded.push_back(std::move(item));
        }
        return TradeError::none;
    };

    if (const TradeError err = place_incoming(*entA, planB.outgoingTemplates, planA); err != TradeError::none) {
        return err;
    }
    if (const TradeError err = place_incoming(*entB, planA.outgoingTemplates, planB); err != TradeError::none) {
        return err;
    }

    // ONE atomic SQLite transaction: swap everything or nothing.
    {
        state::Store::Batch batch(m_world.store());
        const bool ok = batch.open()
                        && m_world.store().write_items(charA, planA.removed, planA.updatedOrAdded, newCoinA)
                        && m_world.store().write_items(charB, planB.removed, planB.updatedOrAdded, newCoinB)
                        && batch.commit();
        if (!ok) {
            log::write("world: p2p trade %llu atomic DB commit failed (rolled back)",
                       static_cast<unsigned long long>(session.id));
            return TradeError::commitFailed;
        }
    }

    // Sync live entities from the committed DB state and mark bag + currency dirty for replication.
    m_world.inventory().load(*entA);
    m_world.inventory().load(*entB);
    m_world.touch(entA->id, ComponentKey::container);
    m_world.touch(entA->id, ComponentKey::currency);
    m_world.touch(entB->id, ComponentKey::container);
    m_world.touch(entB->id, ComponentKey::currency);

    log::write("world: p2p trade %llu committed (%s gave %zu items + %llu coin; %s gave %zu items + %llu coin)",
               static_cast<unsigned long long>(session.id), charA.c_str(), session.a.items.size(),
               static_cast<unsigned long long>(session.a.coin), charB.c_str(), session.b.items.size(),
               static_cast<unsigned long long>(session.b.coin));
    return TradeError::none;
}

TradeConfirmResult P2PTradeManager::confirm(const std::string& characterId) {
    TradeConfirmResult result;
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        result.error = TradeError::noSession;
        return result;
    }
    if (!session->a.locked || !session->b.locked) {
        result.error = TradeError::notLocked;
        return result;
    }
    TradeSide* side = side_of(*session, characterId);
    TradeSide* partner = other_side(*session, characterId);
    if (side == nullptr || partner == nullptr) {
        result.error = TradeError::noSession;
        return result;
    }
    side->confirmed = true;
    if (!partner->confirmed) {
        sync_trade_state(*session);
        if (SessionSink* partnerSink = m_world.sink_for_character(partner->characterId); partnerSink != nullptr) {
            partnerSink->trade_other_confirmed();
        }
        result.error = TradeError::none;
        result.completed = false;
        return result;
    }

    const std::uint64_t sessionId = session->id;
    const std::string charA = session->a.characterId;
    const std::string charB = session->b.characterId;
    const TradeError commitErr = commit_session(*session);
    close_session(sessionId);
    clear_trade_state(charA);
    clear_trade_state(charB);
    const std::uint32_t endReason = commitErr == TradeError::none ? 0U : 1U;
    if (SessionSink* sinkA = m_world.sink_for_character(charA); sinkA != nullptr) {
        sinkA->trade_session_ended(endReason);
    }
    if (SessionSink* sinkB = m_world.sink_for_character(charB); sinkB != nullptr) {
        sinkB->trade_session_ended(endReason);
    }
    result.error = commitErr;
    result.completed = (commitErr == TradeError::none);
    return result;
}

bool P2PTradeManager::cancel(const std::string& characterId, std::uint32_t reason) {
    TradeSession* session = find_session_mut(characterId);
    if (session == nullptr) {
        return false;
    }
    const std::uint64_t id = session->id;
    const std::string charA = session->a.characterId;
    const std::string charB = session->b.characterId;
    close_session(id);
    clear_trade_state(charA);
    clear_trade_state(charB);
    if (SessionSink* sinkA = m_world.sink_for_character(charA); sinkA != nullptr) {
        sinkA->trade_session_ended(reason);
    }
    if (SessionSink* sinkB = m_world.sink_for_character(charB); sinkB != nullptr) {
        sinkB->trade_session_ended(reason);
    }
    log::write("world: p2p trade %llu cancelled by %s (reason=%u)", static_cast<unsigned long long>(id),
               characterId.c_str(), reason);
    return true;
}

void P2PTradeManager::on_disconnect(const std::string& characterId) {
    (void)cancel_generic_invite(characterId);
    (void)cancel(characterId, 1U);
}

std::optional<TradeSession> P2PTradeManager::session_of(const std::string& characterId) const {
    const auto it = m_charToSession.find(characterId);
    if (it == m_charToSession.end()) {
        return std::nullopt;
    }
    const auto sit = m_sessions.find(it->second);
    if (sit == m_sessions.end()) {
        return std::nullopt;
    }
    return sit->second;
}

bool P2PTradeManager::in_trade(const std::string& characterId) const {
    return m_charToSession.contains(characterId);
}

} // namespace soulwarden::backend::world
