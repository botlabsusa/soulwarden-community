# Soulwarden Windows 11 GUI launcher

Dark, Per-Monitor-V2 DPI-aware WPF Admin & Solo launcher (`SoulwardenLauncher.exe`) for
Soulwarden Community, the community build for solo and small-group co-op play (New World build 22469132).

## Build (Windows, .NET 8+ / .NET 11 SDK)

```powershell
dotnet publish -c Release -o publish
```

Produces a self-contained win-x64 single-file `publish\SoulwardenLauncher.exe` (~64 MB), so a
fresh Windows 11 PC needs no .NET install.

`IncludeAllContentForSelfExtract=true` is required: WPF's `DirectWriteForwarder.dll` is a
mixed-mode C++/CLI assembly, and with plain single-file publishing (even with
`IncludeNativeLibrariesForSelfExtract=true`) the app crashed at startup with
`BadImageFormatException` for `DirectWriteForwarder.dll`. The assemblies extract to
`%TEMP%\.net\SoulwardenLauncher\` on start. (SDK warning NETSDK1244 notes this is a legacy mode; it is intentional.)

## Behavior (parity with Play-Soulwarden.ps1)

- Finds `Bin64\NewWorld.exe` beside the launcher, in `client\Bin64\`, or via `GameDir` in `soulwarden.ini`.
- Warns (does not block) if `NewWorld.exe` SHA-256 is not `8654F01D...0FDC8E`.
- Backs up the original `Bin64\steam_api64.dll` to `.orig` once, stages the hook from the launcher folder if different.
- Syncs `soulwarden.ini` to `Bin64\soulwarden.ini`.
- Pre-flight: `http://<host>:<port>/v1/tls/ca.pem` must return HTTP 200 and contain `BEGIN CERTIFICATE`.
- Starts `Bin64\NewWorld.exe` directly with `SOULWARDEN_BACKEND_HOST`, `SOULWARDEN_HTTP_PORT`,
  `SOULWARDEN_DTLS_PORT`, `SOULWARDEN_STEAM_ID`, `SOULWARDEN_STEAM_NAME`.
- Refuses to launch if `NewWorld.exe` is already running.

## F8 admin overlay

The hook installs the F8 tool window unless `SOULWARDEN_TOOL_WINDOW=0`
(`apps/game-hook/src/client/toolwindow/tool_window.cpp`). The admin token is read from
`SOULWARDEN_ADMIN_TOKEN`, falling back to `AdminToken` in `soulwarden.ini`
(`admin_client.cpp`, `core/config/config.cpp`).

- Enabled: `SOULWARDEN_TOOL_WINDOW=1`, plus `SOULWARDEN_ADMIN_TOKEN` from `soulwarden.ini`.
- Disabled: `SOULWARDEN_TOOL_WINDOW=0` (no tool-window hooks installed), no token passed.

## soulwarden.ini

Reads/writes `[Soulwarden]` keys `BackendHost`, `HttpPort`, `DtlsPort`, `SteamName`,
`EnableAdminOverlay`, `LauncherOptionsExpanded`. The writer is line-preserving: comments,
blank lines, unknown keys, other sections, `AdminToken`, line endings and BOM are kept.
Writes are atomic and skipped when nothing changed.

Headless check: `SoulwardenLauncher.exe --selftest <workdir> <report.txt>`.

`Play-Soulwarden.bat` / `Play-Soulwarden.ps1` remain as the CLI fallback.

## Solo Tuning (Phase 2)

The collapsible **SOLO TUNING** section reads and writes the backend's live tuning via
`GET`/`POST /admin/v1/tuning` (plain HTTP on the backend port, HTTPS fallback; `X-Soulwarden-Admin` header
from `SOULWARDEN_ADMIN_TOKEN` or `AdminToken` in `soulwarden.ini`; the token is never logged).

- Presets: Vanilla 1x, Solo Balanced, Solo Relaxed, Custom. Picking a preset fills the sliders and QoL
  boxes but keeps the current **Unlock All Store Cosmetics** state (same as the backend).
- Moving a slider or QoL checkbox switches the preset to Custom (or back to a named preset if the
  values match one).
- Tuning is fetched on startup, on Refresh, and when the server host/port changes.
- **Apply to Server** saves immediately (live, no game restart). **Play Soulwarden** first pushes
  unsaved tuning changes; if the server is offline or the token is missing, it launches anyway and
  notes that the changes were not saved.
- Elite/Boss HP and Damage sliders span 0.25x–1.0x because the backend clamps those to 1.0.
- Expander state is saved as `LauncherSoloTuningExpanded` in `soulwarden.ini`.

## Admin Launcher (Phase 4)

The header shows **ADMIN LAUNCHER** when an AdminToken is configured, or **GUEST MODE** when it is not.
Guest mode leaves every admin panel read-only with "AdminToken not configured (Guest mode)" and never blocks Play.

The collapsed **ADMIN & SERVER CONSOLE** has four tabs:

- **Solo Tuning & Economy**: presets, the seven XP/loot/elite sliders, Trading Post Tax and Listing Fee (0%–25%),
  Solo Market Auto-Buyback, QoL unlocks, Reload from Server / Apply to Server.
- **Backups & Snapshots**: label, Create Snapshot Now (`POST /admin/v1/backups` `{action:create}`), Refresh, and the snapshot list.
- **World & Systems**: live housing plots, storage settlements, trading post orders, fishing catalog, installed expeditions,
  and Run Auto-Buyback Tick (`POST /admin/v1/market` `{action:auto_buyback}`).
- **Guest Accounts**: Require Guest Login toggle, Refresh, Create Guest Account (username, display name, masked
  password of at least 6 characters), and the guest list (username, display name, SteamID64, enabled/disabled,
  last login). Select a row to Enable/Disable, Reset Password, or Delete it. Reads the guest list from the server
  and writes create, reset password, enable/disable, delete, and the Require Guest Login toggle. In Guest Mode
  every control is disabled with "AdminToken not configured (Guest mode)" and Play still works.

## Town Projects & Lifestyle Buffs (Phase 4C)

The **World & Systems** tab adds a **Town Projects & Lifestyle Buffs** summary card
(`<settlements> settlements · <activeBuffCount>/<buffCatalogCount> active buffs`, with active/done mission counts)
and a **Territory Planning & 3-Day Lifestyle Buffs** panel, both read from `GET /admin/v1/territory`:

- **Settlement** picker lists every settlement (defaults to Monarch's Bluffs) plus **All Settlements**.
- **All +5 GS Buffs (3d)** sends `renew_all_buffs` with `preset: crafting_gs`; **Renew Active (3d)** sends
  `renew_all_buffs`; **Refresh Town Board** sends `refresh_board` (once per settlement for All Settlements).
- The 12 Lifestyle Buff checkboxes show each buff's bonus and live state (`72h left` / `off`); checking or
  unchecking sends `activate_buff` / `deactivate_buff` for the selected settlement (or `allSettlements: true`).
- In Guest Mode (no AdminToken) the picker, buttons and buff checkboxes are disabled and Play still works.

All `/admin/v1/*` calls use `X-Soulwarden-Admin` over plain HTTP, with HTTPS fallback.

## Phase 5 & 6 Admin Controls

**Solo Tuning & Economy** adds, below the Solo Trading Post economy block:

- **Solo / Co-op Scaling Presets**: Solo (1p) 0.30x HP / 0.70x damage, Duo (2p) 0.50x / 0.80x,
  Trio (3p) 0.70x / 0.90x, Full Group (5p) 1.00x / 1.00x, and Custom. Independent of the economy preset.
- Sliders with typed value boxes for `expeditionEnemyHpMultiplier`, `expeditionEnemyDamageMultiplier`
  (0.15x-2.0x) and `deathDurabilityLossPercent` (0-50%).
- **Fast-Travel & Azoth Tuning**: `fastTravelBaseAzoth` (0-500), `fastTravelAzothPer100m` (0-50),
  `fastTravelAzothPer10Load` (0-50), `fastTravelCostMultiplier` (0-5), `shrineDiscoveryRadius` (5-150 m),
  and the `requireDiscoveredDestination` toggle.
- These are saved together with the rest of the tuning by **Apply to Server** (or when you press Play).

The new **Phase 5 & 6** tab has a character picker (from `GET /admin/v1/state`) and four cards:

- **Mounts & Riding** (`/admin/v1/mounts`): Riding level/cap, Riding XP, mount state, feeds today, unlocked mounts;
  Unlock Moonshadow / Bloodfeast / Yae Hua, Summon / Ride, Sprint, Dismount, Feed Vittles (T1-T4, grants Riding XP),
  and Select Mount. The route has no direct set-Riding-level action.
- **Salvage & Repair** (`/admin/v1/salvage-repair`): repair parts, coin, damaged gear, death loss; damaged and
  salvageable gear lists; Repair All Gear, Repair Selected, Use Repair Kit, Set Repair Parts, Salvage Bag Slot + Qty.
- **Shrine & Travel Network** (`/admin/v1/travel-network`): Azoth (X / 2500), discovered places (N / 161), character
  in world/offline; Set Azoth, Discover All Shrines & Inns, destination picker (discovered places marked), Quote Cost
  (preview), Fast Travel, Discover, Undiscover, Ignore Origin, and the cost breakdown.
- **Mutated Expeditions M1-M3** (`/admin/v1/mutators`): rotation, active expeditions, runs, period, per-expedition
  elemental/promotion/curse table, tier scaling; affix scope (all expeditions or one), rotation (keep/weekly/daily),
  affix dropdowns, active-expedition toggles, Apply Rotation, Reset Defaults.

Each card shows an inline status line. With no character selected the character cards say "Select a character first.";
in Guest Mode every control is disabled. Opening the tab and Refresh All only read from the server.
