# Native Storage Shed Window (Phase 20N)

This document describes the native in-game settlement Storage Shed window implemented in Phase 20N for client build `22469132`.

## Shared Data Model

- Native in-game storage uses the exact same `world::StorageShed` and SQLite `storage_items` table (schema v35, unchanged) as the Admin and Guest Launcher Storage tabs (`GET/POST /v1/storage`).
- Every `StorageItemRow` gets a deterministic, stable 16-byte wire instance ID derived from `storageItemId` (`{'S','W','S','H','E','D', 0x00, 0x01}` + big-endian `uint64_t storageItemId`), requiring no database schema change.
- Guest auth rules are unchanged, and the launcher Storage tab remains active as a fallback and stays live-synced if a shed is open in game.

## Wire Protocol

| Message / State | Type | Direction | Handling |
| --- | --- | --- | --- |
| `OpenStorageOption` | Interaction action `26` | Client -> Server | Registered on `InteractionKind::storage`. Accepts (`3743` result `1`), maps the shed actor to settlement `2..17` via `PoiData::territory_at` (fallback: region name / Windsward `12`), populates player slot `76` (`1755`) and slot `77` (`2938`). |
| Close interaction | `2473` | Client -> Server | Ends the open shed session and sends one empty slot in player slot `76`. |
| `SetReplicateStorage` | `387` | Client -> Server | 32 bytes (16-byte facet header + 16-byte storage actor). Replicates that settlement's items, overflow, weight, and slot count in slot `77` (`2938`). |
| `UpdateStorageSession` | `1512` | Client -> Server | 32 bytes (16-byte facet header + 16-byte storage actor). Switches the open shed session to another settlement and updates slot `76` (sync reason `47`) and slot `77`. |
| `GiveItem` (deposit) | `2801` | Client -> Server | Routed to `StorageShed::deposit_by_instance` when a shed is open; otherwise to `LootBags::give_item`. |
| `TakeItem` (withdraw) | `2942` | Client -> Server | Routed to `StorageShed::withdraw_by_instance` when a shed is open; otherwise to `LootBags::take_item`. |
| `TakeAllItems` | `2939` | Client -> Server | Routed to `StorageShed::take_all_open` when a shed is open; otherwise to `LootBags::take_all`. |
| `GlobalStorage` state | `2938`, slot `77` | Server -> Client | Encodes child `0` (`m_globalItemMap`), child `1` (`m_overflowItemCount`), child `2` (`m_weightMap`), and child `3` (`m_slotCountMap`). |
| `ReceiveStorageSearchResults` / `ReceiveStorageSearchItems` | `7046` / `7048` | Server -> Client | Encoders support `Javelin::StorageItemSimple` (class `7049`). |

## Atomicity & Limits

- Deposits and transfers are executed inside SQLite transactions (`Store::Batch`) and validated before mutation against:
  - Settlement weight limit (base `1,000.0` lbs + housing storage chest bonuses).
  - Settlement slot limit (`kMaxStorageSlots = 500` stacks).
  - Item lock flag and removal-protection rules.
- Withdrawals validate bag space atomically (`bagFull` leaves storage untouched).
