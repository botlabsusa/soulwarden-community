# Soulwarden Community Edition

**Soulwarden Community Edition** is a solo and small-group co-op local server and launcher suite for *New World: Aeternum*, built on upstream [`DevNvll/soulwarden`](https://github.com/DevNvll/soulwarden) (MIT License). Run the retail client against your own LAN or private server with no public service required.

This is an independent community project with no affiliation with Amazon Games. No copyrighted game files or extracted game data are included in this repository—you supply your own legitimately owned copy of *New World* (build `22469132`) and extract game data locally with `tools/gamedata/`.

---

## Supported Client

- **Client build:** *New World: Aeternum* build `22469132` (`Bin64\NewWorld.exe` `1.400.6031.6004151`)
- **Expected `NewWorld.exe` SHA-256:** `8654f01d324636d9f74f1c793b0cc4a417c3c5fa9847d9913c358ca29e0fdc8e`

---

## What's Included (Through Phase 21 · Schema v36)

### Combat, Builds & Progression
- **Caps & Core Progression:** Level 70, Gear Score 800, Trade Skill 250, Rested XP, and Trade Skill Aptitude rollover across all 17 eligible skills (1/3, 2/3, 3/3 reward crates + Emerald Gypsum daily cap).
- **All 90 Active Weapon Abilities (15 / 15 Weapons):** Full active skill trees for Sword & Shield, Rapier, Hatchet, Spear, Great Axe, War Hammer, Greatsword, Bow, Musket, Blunderbuss, Fire Staff, Ice Gauntlet, Void Gauntlet, Life Staff, and Flail.
- **All 10 Heartrunes:** Detonate, Bile Bomb, Cannon Blast, Grasping Vines, Dark Ascent, Stoneform, Fire Storm, The Devourer, Primal Fury (with early-cancel toggle), and Phantom Blades.
- **Combat Mechanics & Respec:** Player Grit windows, blocking stamina & guard-break lockout, and Azoth-paid Weapon Mastery respec (or free when `freeFastTravelAndRespec` is enabled).

### Endgame Gear & Economy
- **Artifact Kiln & Umbral Upgrades:** All 73 `ArtifactCrafting` Kiln recipes unblocked (GS 725) plus Umbral Upgrades from **GS 700 → 800** (`UmbralShardT1`).
- **Gem & Runeglass Socketing:** 68 cut gems and 154 Runeglass gems with class-aware perk resolution, replacement, and `NoGem` rules, plus all 165 Runeglass crafting recipes.
- **Gypsum Kiln & Trade Skills:** `Expansion2023` Kiln recipes, batch orb crafting, refining bonus yield, crafting GS/MaxGS bonuses, and gathering tool yield multipliers.
- **World Economy & Travel:** Real gear salvage, repair, and configurable death durability loss; spendable Azoth and 161-shrine discovery/fast-travel network; persistent 23 h Elite Chest Run lockouts across 470 placements; Trading Post / Solo Exchange, Storage, Housing, Fishing, Town Projects, and Faction Shops & Missions.

### Expeditions, Soul Trials & Solo-Scaled Raids (27 Level Sets)
- **Expeditions & Catacombs:** All **12 classic expeditions**, **The Lighthouse** (`nw_dungeon_dunwood_02`, Lv 65), and **Catacombs** (`nw_catacomb_00`, Lv 65) with solo-latch puzzle adaptations.
- **Mutated Expeditions:** M1–M3 affixes, Bronze/Silver/Gold scoring, Dark Matter payouts, and Solo/Co-op scaling presets (`solo`, `duo`, `trio`, `full_group`).
- **Soul Trials & Daily Rotation:** MSQ own-level Soul Trials (Motherwell, Liang, Nihilo, Adiana, Isabella, Dracula), 5 seasonal solo trials, and deterministic **Daily Soul Trial rotation** (3 of 19 per UTC day with `DailySoloTrials` rewards).
- **Solo-Scaled Raids & 10-Player Trials:** **Hive of Gorgons** (`nw_raid_cutlasskeys_00`, Lv 65), **Isle of Night** (`nw_raid_monarchbluff_00`, Lv 70), **The Hatchery** (`TrialSeason01`), and **The Winter Rune Forge** (`TrialSeason04`) with mode-keyed solo latches.
- **MSQ & Quests:** Temporary quest recipe unlocks, territory/cyclic-puzzle/item-use tasks, slayer-script puzzle tasks, camp bind options, entitlement-only salvage boxes, the Phase 11 `lowermine` POI extraction, the Phase 12 Ghazi `p4` slot alias and Community-Edition POI fallback, and the Phase 13 fishing quest tasks and corruption trail proximity events (**230 / 255** MSQ quests and **770 / 2,147** overall quests completable); and Mounts & Riding.
- **World & Character Polish (Phase 10A):** TauntAI forces and holds a normal creature's target for 4 seconds (elites and bosses ignore it); Titles unlock from the 14 Title achievements and the equipped title persists (`list_titles` / `equip_title`); camp binds are saved per character. SQLite schema v35 adds `character_titles` and `character_camp_binds`.
- **World Polish (Phase 11):** Day/Night fishing bait loot follows the world clock: the `Day` / `Dusk` / `Night` / `Dawn` phase tags of the `DayNightFishBait` and `DayNightFishRareBait` loot buckets match the current `WorldTime` phase, and with `MatchOne` a numeric tag (`MinContLevel`) stays a required gate. The `lowermine` POI (40419, from its sibling row 40438) is extracted by `tools/gamedata/pois.py`. A read-only admin lore view, `GET /admin/v1/characters/{character}/lore`, lists the lore pages a character read. Schema stays v34.
- **MSQ Push (Phase 12):** `1625_Ghazi_p4` offers and hands in `1625_0202_pastprologue` and `1624_0301_wateringtheseed` on the real Brimstone cave slot of `1625_Ghazi_p6`. The **Community-Edition POI fallback** is a CE approximation for quest tasks whose POI has no shape in `poi-data.json` (and for the two blank-`POITag` main story tasks): arrival counts within 55 m of a real quest pin (`OverrideLocation`) or a verified fit point of the game data. Authentic `poi-data.json` shapes always take precedence, and the fallback applies only when no tag of the task has a shape. Schema stays v34.
- **Quest Completion (Phase 13):** The fishing quest tasks run from the fishing actions: equip, cast, hook, and reel, and catches of any fish, of a named fish, and by weight or length (`TargetThreshold`), covering the task types 69–72 and 75–78 (+6 quests). The corruption trail proximity placements `17_IQ_CorruptionTrail_01..12` give the game event of their own variant, so the trail tasks of `Quest_28002` are supported (+1 MSQ). End-to-end quest chain tests (`P13C1`–`P13C3`) cover the fishing questline (accept, catches, hand-in and reward), the Ghazi `p4` chain at the slot of `p6` (offer, scroll, hand-in, next offer), and the CE POI fallback of `12A_MSQ_13_StormBeach`. Schema stays v34.

### Quests, Mount Races & Dynamic Town Boards (Phases 14–17)
- **Quest Catalog Coverage:** **1,899 / 2,147** quests completable (**0** stranded supported quests via the Automatic Blocked-Step Chain Bridge, **293** single-character `primaryCompletable`).
- **Story & Progression:** **230 / 255** MSQ (**325 / 358** `MainStoryQuest` rows), **46 / 46** non-excluded Faction Story quests (including Rank-5 finales with solo CE stand-ins), **14 / 14** Mount Unlock quests, and **21 / 22** Skill Progression quests.
- **Faction Missions, Mount Races & Town Boards:** Custom PvE Open-World Faction Mission board contract with `M_ReturnToGiver` turn-in, weapon-filter missions, shared PvE kill-category & chest quest-drop binding, **26 / 30** Mount Races (`taskquickcourse`), and **11 / 12** Dynamic Town Board / Community Goal templates.

### Optional PvP (Phase 17)
- **Open-World PvP & Strict Solo Immunity:** Opt-in PvP and Free-For-All (FFA) flagging (`set_pvp_flag`, immediate in settlements, 30 s pending unflag outside sanctuaries), flagged-only player combat (melee, projectiles, AoE) with `PvpXp`, `AzothSalt`, and kill/death quest credit, plus the Faction Representative PvP mission tab (`3818`). Unflagged solo PvE players remain 100% immune to PvP targeting, damage, fort ticks, and flag changes.
- **Fort Control Points:** 39 open-world Fort Control Point capture rings (`taskcontrolpoint`, `pvp_forttakeover`) for flagged players.
- **Instanced PvP Modes:** 3v3 Arena (`Arena3v3`), Outpost Rush (`OutpostRush`), War (`War`), and Capture the Flag (`CaptureTheFlag`) queued via admin commands (`join_pvp_mode`, `leave_pvp_mode`, `pvp_mode_status`), supporting small friend counts (`minPlayers=2`) or solo practice (`minPlayers=1`) with automatic same-faction team splitting and clean return-place / PvP-flag restoration on exit or disconnect.
- **Join Match (Phase 18C):** The Windows Guest Launcher and the Linux Guest Launcher have Join match buttons for 3v3 Arena, Outpost Rush, War, and Capture the Flag. A guest joins, leaves, and reads status through `POST /v1/pvp/join`, `POST /v1/pvp/leave`, and `GET /v1/pvp/status` with the guest session. Those routes act only on the signed-in account's in-world character.
- **Reward Crates (Phase 18B):** At the end of an Outpost Rush or 3v3 Arena match with a winner, each member still in the match gets a reward. Outpost Rush gives the winner `OutpostRushRewardT1` and the loser `OutpostRushRewardLossT1` (one crate, Dark Matter, and Gypsum). 3v3 Arena gives the winner a `DailyArenaCache`. A match with no winner gives nothing. War and Capture the Flag give no crate. A player who forfeits or disconnects before the end gets no crate.
- **War at Brightwood Fortress (Phase 18E):** War team spawns and the three capture points (Point A, Point B, and Fort Keep) are at Brightwood Fortress.
- **Unflagged-Player Immunity:** Damage over time from another player, including bleed, follows the same rule as direct damage: both players must be flagged and hostile, and neither may be inside a settlement.
- **Known Limits:** War runs on the main world map (no standalone War map in game data). Outpost Rush always gives the T1 crate; the higher win tiers that depend on score or contribution are not implemented. In-client PvP playtesting is still pending.

### Quests (Phase 18D)
- **Herihor Community Edition Stand-In:** Challenging Pharaoh task 38 asks the player to kill Imhotep, an encounter entry the backend does not spawn. While that task is active and the character is in Imhotep's chamber, the world keeps one Herihor copy for that character. Killing that copy counts as the Imhotep kill for its owner only, and only if the owner damaged it. The copy gives no loot.

### Bug Reports (Phase 19)
- **Guest Filing:** A signed-in guest can file a bug report with a screenshot through `POST /v1/bugreports`. The Windows and Linux Guest Launchers open the report form with **F12** while the game is running, or with the **Report a bug** button. The key can be changed in the launcher. The screenshot is a JPEG, scaled to at most 2560 px and kept under about 2.5 MB. The server records the account, character, zone, position, and time, and hides the user name in personal paths in the description.
- **Admin Review:** Reports can be listed, resolved, reopened, or deleted through the admin bug report routes.
- **Known Limits:** A bug report needs a screenshot. Each guest session or admin token can store at most 3 reports in 10 minutes, and at most 1 in 10 seconds. On Linux, the F12 grab needs an X11 or XWayland display; if the grab is unavailable, use **Report a bug** or bind `soulwarden-launcher-gui.py --bug-report` to a desktop shortcut.

### Launchers
- **Windows Guest Launcher (`SoulwardenGuestLauncher.exe`):** Sleek **"Soulwarden Community Edition"** maximized launcher with zero admin controls, Guest Sign In, SHA-256 auto-patching, Join match buttons, and F12 bug reporting.
- **Linux Steam-Free Guest Launcher (`tools/linux-launcher/`):** Maximized Tk/GTK **"Soulwarden Community Edition"** GUI launching directly through GE-Proton 11 + `umu-launcher` with no Steam client required, plus Join match buttons and F12 bug reporting.


### Native In-Game Windows, Social & Phase 20 Polish (Schema v35)
- **Native In-Game Storage & Trading Post (Phases 20N, 20M):** Open settlement Storage Sheds and the Trading Post natively in-game, sharing live state with the Guest Launcher **Trading Post** and **Storage** tabs (Phase 20C, `/v1/market`, `/v1/storage`).
- **Native PvP Flag & Match Queues (Phase 20P):** Toggle open-world PvP and queue for 3v3 Arena, Outpost Rush, War (Brightwood Fortress), and Capture the Flag natively in-game or from the Guest Launchers, with tiered PvP reward crates across all four modes (Phase 20B-2). Unflagged players remain immune.
- **Chat, Titles, Achievements & Social Windows (Phase 20F):** **Global** and **Area (100 m)** chat (Phase 20F-1), native **Titles** (Phase 20F-2), native **Achievements** (Phase 20F-3), and solo-offline replies for **Groups** (Phase 20F-4), **Player Trade** (Phase 20F-5), and **Companies** (Phase 20F-6) so none of the social windows hang.
- **Quests, Combat, Travel & Recipes (Phases 20B, 20D, 20E, 20R):** Quest support expanded to **1,920+ / 2,147** (0 stranded, `09A_M5` unblocked), generic creature attacks and creature special effects (totem healing, Medusa gaze, nest spawns, corruption barbs), fixed world teleporters & Necropolis pads, recipe learning with trophy/rune upgrades and learning-item loot sources, and per-character persisted client settings (**schema v35** `character_client_settings`).
- **Bug Reports & Wayland Fallback (Phase 20A):** F12 bug reporting with automatic screenshot capture, text-only fallback, and Linux Wayland fallback.
- **Documentation:** [COMMUNITY-EDITION.md](COMMUNITY-EDITION.md), [Field Guide](docs/SOULWARDEN-CE-FIELD-GUIDE.md), [Roadmap](docs/ROADMAP.md), and system pages under [`docs/systems/`](docs/systems/) ([PvP](docs/systems/pvp.md), [Chat](docs/systems/chat.md), [Storage](docs/systems/storage.md), [Trading Post](docs/systems/trading-post.md), [Bug Reports](docs/systems/bug-reports.md), [Mounts](docs/systems/mounts.md), [Fishing](docs/systems/fishing.md), [Launchers](docs/systems/launchers.md)).

### Phase 21 (Schema v36)

- **Defaults:** The Season Pass premium track is on by default for every character, with nothing to buy (`seasonsUnlockPremiumOffline` defaults to true and can still be turned off). The FTUE prologue is off and its toggle is removed: `ftuePrologue` is no longer part of `/admin/v1/tuning`, and a saved or posted value is ignored. The beach arrival start with its starting perks, and rested XP, are always on, with no toggle.
- **Social:** Whispers, faction, company, group, and recruitment chat channels, persisted friends, invites, and the social block list. Real groups (invite, accept, leave, kick, promote, group chat, shared quest kill credit), real player-to-player trade with generic invites, and real companies (create, invites, ranks, kick/leave, company chat, guild state).
- **Housing & Territory:** Housing combat and loot-luck trophies apply, housing client state is sent, and town projects and territory levels sync per territory.
- **Events:** Scheduled solo-scaled Corrupted Breaches and opt-in scheduled solo-scaled Settlement Defense Invasions with native rewards. Opt-in solo 3v3 Arena with bot opponents.
- **Seasons:** Offline Season Pass, Activity Cards, Journeys, and season XP trophies, with native Season Pass, Journey, and Activity Card state.
- **Offline Extras:** Offline leaderboards, music performances and buffs, quest song and emote tasks, and persistent mail. In-game mail through chat, with the unread count at login.
- **Quests:** Crafting from storage, bulk salvage, same-family kill credit, artifact boss remaps, retired quest flag, and solo fallbacks for more player quests, reward skips, and weapon-family and dungeon evaluators.
- **World Map:** Breach, invasion, and war data on the world map.
- **Mount Races:** Solo runs on the mount race courses keep checkpoint times and your best time.
- **Trading Post:** New characters, and existing characters at login, get the Hearth & Home unlock the client requires, so the Trading Post opens for them.
- **Group Pings:** Map pings and target markers show for your group members. Solo pings are off.
- **Duels (experimental):** Chat commands `/duel <name>`, `/duel accept`, and `/duel decline`. Losing a duel ends it instead of killing you. The client's own duel screens are not wired.
- **PvP Reward Track:** Built, but not enabled: its reward data is not available yet.
- **Logging Hardening:** Raw packet hex logging is off unless `SOULWARDEN_LOG_PACKET_HEX=1`. Query strings, cookies, admin headers, and authentication bodies are redacted in logs and captures, and HTTP errors name the handler and request.
- **Launchers:** This repository ships the "Soulwarden Community Edition" Guest Launchers for Windows and Linux. The Admin Launcher is not included.

---

## Quick Start

### 1. Build & Run the Server (Linux, C++20)

Requirements: Linux x86_64, `clang++` (C++20), `cmake` 3.25+, `ninja`, `python3`, and `sqlite3`.

```bash
# Build the backend binary (outputs apps/backend/dist/soulwarden-backend)
./tools/build-soulwarden-backend.sh

# Run the backend test suite (in-memory SQLite)
./tools/test-soulwarden-backend.sh
```

Extract game data locally from your own *New World* build `22469132` game folder using the scripts in `tools/gamedata/` (see [`docs/REFERENCE.md`](docs/REFERENCE.md) for extraction flags and `SOULWARDEN_GAME_DIR`), then start the backend:

```bash
./apps/backend/dist/soulwarden-backend \
  --data-dir ./data \
  --gamedata-dir ./gamedata \
  --http-bind 0.0.0.0:32200 \
  --udp-bind 0.0.0.0:32210
```

Set `SOULWARDEN_ADMIN_TOKEN` in the server's environment before enabling admin routes, and build the client hook (`steam_api64.dll`) with `./tools/build-soulwarden-game-hook.sh`.

### 2. Windows Guest Launcher (`SoulwardenGuestLauncher.exe`)

Built with .NET SDK (WPF, Windows x64, zero admin code):

```powershell
dotnet publish tools\win-guest-launcher\SoulwardenGuestLauncher.csproj -c Release -r win-x64 --self-contained true
```

Open `SoulwardenGuestLauncher.exe`, enter your server URL, sign in (if `requireGuestAuth` is enabled), point it at your own build `22469132` game folder, click **Verify / Sync** to pull `steam_api64.dll` via `/v1/client/manifest.json`, and click **Play**. See [`tools/win-guest-launcher/README.txt`](tools/win-guest-launcher/README.txt).

### 3. Linux Steam-Free Guest Launcher (`tools/linux-launcher/`)

Requires `python3` (Tk or GTK3), `umu-launcher`, and **GE-Proton 11**:

```bash
cd tools/linux-launcher
./Soulwarden-Linux-Launcher.sh
```

Point it at your server URL and your own build `22469132` game folder, sync `steam_api64.dll`, and launch—no Steam client required. See [`tools/linux-launcher/README-CACHYOS.txt`](tools/linux-launcher/README-CACHYOS.txt) for step-by-step Linux setup.

---

## Security & Privacy

- Only expose the backend on a LAN or private VPN/mesh network you trust; never point this build at a public game service.
- Enable `requireGuestAuth` when hosting for friends and keep `SOULWARDEN_ADMIN_TOKEN` private.
- Server logs, packet captures, and SQLite databases contain player Steam IDs—keep them out of bug reports and commits.

---

## Documentation

- [`COMMUNITY-EDITION.md`](COMMUNITY-EDITION.md) — Community Edition architecture, solo/co-op features, and launcher overview.
- [`docs/REFERENCE.md`](docs/REFERENCE.md) — Configuration variables, admin HTTP routes, extraction tools, and system details.
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — System status and roadmap.
- [`docs/PROTOCOL_REVERSE_ENGINEERING_NOTES.md`](docs/PROTOCOL_REVERSE_ENGINEERING_NOTES.md) — Wire contracts and protocol notes.
- [`LICENSE`](LICENSE) — MIT License.

---

## Credits & License

- Built on upstream [`DevNvll/soulwarden`](https://github.com/DevNvll/soulwarden) (MIT License).
- Vendored libraries (each in `vendor/` under its own license): [Microsoft Detours](https://github.com/microsoft/detours), [Dear ImGui](https://github.com/ocornut/imgui), [nlohmann/json](https://github.com/nlohmann/json), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls), and [SQLite](https://www.sqlite.org).
- Released under the MIT License. See [`LICENSE`](LICENSE).
