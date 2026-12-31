# Native Trading Post Window (Phase 20M — Minimum Path)

The native in-game Trading Post window shares the existing `world::TradingPost` model and SQLite `market_orders` table (schema v35, no schema change) with the launcher `GET`/`POST /v1/market` routes. Both paths read and mutate the same orders atomically.

## Opening & `S_hearthhome` Waiver

- Settlement Trading Post stations and the 9 Storage Shed bounds that carry `OpenTradingPostOption` (action `21`, committed) open a Trading Post interaction session via `world::TradingPost`.
- In `world/interactions.cpp`, the server waives **only** the `S_hearthhome` (`requiredAchievement 139`, index `2050`) requirement on `OpenTradingPostOption` (action `21`). It does **not** grant the achievement or modify quest state. All other achievement requirements stay enforced.

## Contract ID Encoding

- Each 16-byte wire contract id is encoded as the 8-byte ASCII prefix `SWTPORD1` (`53 57 54 50 4f 52 44 31`) followed by the big-endian 64-bit `orderId`.
- `TradingPost::contract_id_for_order` and `TradingPost::order_id_from_contract` round-trip losslessly with zero DB schema changes.

## Wire Messages (`server/rep/trading_post_messages.{h,cpp}`)

All Trading Post messages use the standard 16-byte component facet header (`target:u64`, `entity:u64`) validated by `RepSession::own_call`.

| Direction | Type | Name | Notes |
|---|---:|---|---|
| C -> S | `832` | `SearchContracts` | Reads trailing 16-byte `lookupId`; replies with `2538` |
| S -> C | `2538` | `OnSearchContracts` | `lookupId` + polymorphic `SellContract` (`2991`) list + paging trailer |
| C -> S | `2556` | `LookupContractsByParticipant` | Reads 16-byte `lookupId`; replies with `2278` |
| S -> C | `2278` | `OnLookupContractsByParticipant` | Caller's own orders (`isLocalPlayerCreator = true`) |
| C -> S | `2972` | `CreateContractRequest` | Sell orders (`contractType == 1`); removes item & deducts listing fee atomically |
| S -> C | `1488` / `634` | `OnCreateContractId` / `OnCreateContract` | Created `SWTPORD1` contract id + full `SellContract` (`2991`) |
| C -> S | `2212` | `CompleteContractRequest` | Flat completion block: `reason == 1` (buy), `reason == 3` (cancel) |
| S -> C | `2451` / `2964` | `OnPartiallyCompleteContract` / `OnFullyCompleteContract` | Partial or full buy completion; moves gold & item atomically; own-order buy refused |
| S -> C | `2965` | `OnCancelContract` | Cancel completion; returns remaining item atomically |
| S -> C | `1298` | `OnContractActionFailed` | Failure reply carrying `requestId` and error code |

## Open Live-Test Items

1. **Client-side `S_hearthhome` gating:** Confirm whether the client prompt for `OpenTradingPostOption` (action `21`) appears without `S_hearthhome` granted, or if the client hides/locks the prompt until `S_hearthhome` is present.
2. **`2212` contract-id byte order:** Confirm on a live buy/cancel packet that the client echoes the 16-byte `SWTPORD1` + big-endian `u64` bytes in the same order sent in `2538`/`2278`/`634`.
3. **Cancel reason `3`:** Confirm on a live cancel click from My Orders that the client sends `2212` with `reason == 3` (Canceled) and removes the row cleanly on `2965`.
