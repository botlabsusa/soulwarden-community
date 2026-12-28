# Soulwarden Community

**Community build for community play** — a solo and small-group co-op local server build of New World: Aeternum, with the Windows WPF Admin launcher, the "Soulwarden Community Edition" Windows Guest launcher, and the "Soulwarden Community Edition" CachyOS / Linux Steam-free launcher.

A community fork of [Project Soulwarden](https://github.com/DevNvll/soulwarden) (MIT licensed), extending the local New World: Aeternum server (build `22469132`) with self-contained progression, economy, housing, expeditions, guest auth, and launchers for Windows and Linux.

> **Attribution & License:** Based on upstream [`DevNvll/soulwarden`](https://github.com/DevNvll/soulwarden) under the [MIT License](LICENSE). All upstream copyrights and license terms remain intact.

> **No Copyrighted Game Assets Included:** This repository contains **zero** New World client binaries, `.pak` archives, or extracted game data files. You must own a legitimate Steam copy of New World (Steam App `1063730`, build `22469132`) and extract game data locally using the scripts in `tools/gamedata/`.

## What's Added in Soulwarden Community

The player database is **SQLite schema v33**. Older databases are migrated forward when the backend opens them.

### Gameplay & Progression
- **Solo Tuning & Economy** — Live-configurable XP, coin, loot, gathering, and damage multipliers (`/admin/v1/tuning`) with a built-in `solo-veteran` Level 65 character preset.
- **Solo Exchange** — A self-contained item exchange in the **Solo Exchange** tab of the F8 tool window (`/admin/v1/exchange/catalog`, `/admin/v1/exchange/buy`).
- **Faction Shops & Mission Board** — Rank-gated Marauder / Covenant / Syndicate shops (purchase request 3741) and the PvE faction mission selection (3818).
- **Solo Expeditions** — Amrine Excavation, Starstone Barrows (boss progression from Alectos the Relentless to Greundgul the Regent, checkpoints, and exit portals), and The Depths. One player can enter an expedition.
- **New-Player Parity with Aeternum** — Archetype starting trade skills at rank 50, the beach arrival baseline (950 XP / level 3, 150 coin, 3 Health Potions T1, starter weapon mastery; on by default), rested XP (`/admin/v1/rested`), and transmog appearance unlocks (`/admin/v1/transmog`). The optional `ftue_v2` prologue is off by default, so new characters start on the beach.
- **Main Story Soul Trials** — The solo Soul Trials of the main story quests can be completed, and the Ezra encounter of `99A_MSQ_10_GetCrosspiece` drops the crosspiece.
- **Mounts & Riding** — Mounts unlock at level 20 (Moonshadow first), Riding up to level 250 with speed tiers, Vittles feeding 3 times a day (`/admin/v1/mounts`).
- **Salvage, Repair & Durability** — Gear salvage gives coin and Repair Parts; gear repair uses Repair Kits T1-T5 or coin and Repair Parts; PvE death durability loss is configurable (`/admin/v1/salvage-repair`).
- **Grit, Blocking & Guard-Break** — Blocking stamina (regeneration 10/s), shield and weapon block mitigation, a 2.0 s guard-break lockout, and grit windows and Grit statuses.
- **Azoth, Shrines & Fast Travel** — Spendable Azoth for fast travel and house recall cooldown resets (10-50 Azoth), per-character shrine and place discovery, and Solo Tuning settings for the fast-travel cost (`/admin/v1/travel-network`).
- **More Expeditions** — Garden of Genesis, The Lazarus Instrumentality, Dynasty Shipyard, Barnacles & Black Powder, Empyrean Forge, Tempest's Heart, The Ennead, Savage Divide, and Glacial Tarn, with solo puzzle chains and latches; the Catacombs (level 65, 1-3 players, 8 level 75 bosses, 30-minute run loop, Splintered Souls, early extraction); mutated expeditions M1-M3 with affix rotations, scores, medals, and Dark Matter (`/admin/v1/mutators`); and solo, duo, trio, and full-group scaling presets.
- **Heartrunes** — Besides Detonate, nine more heartrunes work: Bile Bomb, Cannon Blast, Grasping Vines, Dark Ascent, Stoneform, Fire Storm, The Devourer, Primal Fury, and Phantom Blades.
- **Gypsum Kiln & Trade Skill Aptitude** — Gypsum Kiln orb and cast recipes, the expansion gate of endgame recipes, Trade Skill Aptitude milestones and crates, and daily gypsum limits in SQLite.
- **Elite Chest Lockouts** — A 23-hour lockout per character on elite chests across the 470 placements (`unlockLockedEliteChests` turns it off).
- **Endgame Gear & Builds** — 73 Artifact Kiln recipes unblocked (gear score 725), Umbral Shard upgrades from gear score 700 to 800, gem and Runeglass socketing, and Azoth-paid weapon mastery respec (`/admin/v1/endgame`).
- **More Soul Trials** — The 3 remaining main story Soul Trials and 5 seasonal Soul Trials, plus a daily rotation of 3 of 19 daily Soul Trials each UTC day, with daily claims in SQLite (schema v33).
- **The Lighthouse** — The Lighthouse expedition (`nw_dungeon_dunwood_02`, level 65) with its 3 bosses and a solo puzzle chain.
- **Weapon Abilities** — All 90 active weapon abilities across all 15 weapons.
- **Solo-Scaled Raids & 10-Player Trials** — Hive of Gorgons and Isle of Night, and the 10-player Hatchery and Winter Rune Forge trials, playable solo with solo puzzle latches.
- **Main Story Quest Gaps** — Temporary quest recipes while their quest is active, go-to-territory, gather-cyclic-state, and use-items quest tasks, and the tool and rank gathering yield bonus (main story quest support 186 to 196 of 255).
- **World Polish & MSQ Push (Phases 11 and 12, schema v34)** — Day/Night fishing bait loot follows the world clock phase (with `MinContLevel` kept as a required gate), the `lowermine` POI (40419) is extracted from its sibling row, and `GET /admin/v1/characters/{character}/lore` is a read-only admin view of the lore pages a character read. `1625_Ghazi_p4` uses the real Brimstone cave slot of `1625_Ghazi_p6`, and a Community-Edition POI fallback (a CE approximation: a 55 m radius around a real quest pin or verified fit point, used only when `poi-data.json` has no authentic shape, which always takes precedence) makes more main story quests completable: 229 of 255 main story quests and 763 of 2,147 quests overall. Phase 13 adds the fishing quest tasks (equip, cast, hook, reel, and catches of any fish, a named fish, or by weight or length) and the corruption trail proximity events of `Quest_28002`, with end-to-end quest chain tests: 230 of 255 main story quests and 770 of 2,147 quests overall (schema v34).
- **Player Housing** — 215 settlement house plots, buying and entering a house, Recall to House, and up to 5 active trophy buffs. The client sends the housing requests; `/admin/v1/housing` reports and manages houses.
- **Fishing Minigame** — The cast/hook/reel loop of the client fishing messages, with rare-catch XP and personal bests kept in SQLite (`/admin/v1/fishing`).
- **Solo Trading Post & Global Storage Shed** — Trading Post orders keep gear score and perks, a character cannot buy its own order, and an NPC auto-buyback tick can buy listings. The Global Storage Shed is shared by one character across 16 settlements. Both are driven through the admin API (`/admin/v1/market`, `/admin/v1/storage`); the Admin launcher shows their summaries. The native Trading Post and storage shed windows of the client are not wired to them yet.
- **Town Projects & 3-Day Lifestyle Buffs** — Territory planning for 13 settlements and 10 station types, Town Project Board missions from 12 mission templates, and 12 lifestyle buffs that last 3 days, managed through `/admin/v1/territory` and the Town Projects panel of the Admin launcher.

### Hosting, Auth & Tooling
- **Multi-Network LAN & Tailscale Support** — The backend can bind a LAN address (`SOULWARDEN_BIND_HOST`), put the LAN IP, Tailscale IP, and MagicDNS names in its TLS certificate (`SOULWARDEN_TLS_SANS` / `--tls-san`), and answer each login with the game server address that matches the `Host` the client used (dynamic `RepAddress`), so local LAN and remote Tailscale players can connect to the same server.
- **Guest Accounts & Auth** — PBKDF2-HMAC-SHA256 salted guest accounts (`/v1/auth/login|me|logout`), `X-Soulwarden-Admin`-gated `/admin/v1/guests`, and a persisted `requireGuestAuth` toggle (off by default). The game login ticket itself is still the local stub of upstream, so only expose the server on a network you trust.
- **Server Manifest & Whitelisted Auto-Patcher** — `GET /v1/client/manifest.json` and `GET /v1/client/files/{name}` strictly whitelisted to Soulwarden's own `steam_api64.dll` and `SoulwardenGuestLauncher.exe` (never serves New World client files).
- **Hot SQLite Backups** — On-demand SQLite snapshots via `/admin/v1/backups` (`SOULWARDEN_BACKUP_DIR`, defaults to `./backups`).
- **Windows WPF Launchers**:
  - `tools/win-launcher-gui` (`SoulwardenLauncher.exe`): Admin launcher that opens maximized, with Solo Tuning (including scaling presets, death durability, and fast-travel Azoth tuning), Territory/Buffs, Backups, World/Systems, Guest Accounts, a Phase 5 & 6 tab (Mounts, Salvage & Repair, Shrine & Travel Network, Mutated Expeditions), and a Phase 9 Endgame Gear & Respec card (Umbral upgrades 700 to 800, gem and Runeglass socketing, Azoth weapon mastery respec) with a Phase 9 server status card (schema version and Daily Soul Trial rotation).
  - `tools/win-guest-launcher` (`SoulwardenGuestLauncher.exe`): "Soulwarden Community Edition" friend launcher that opens maximized over an Aeternum background, with no admin controls, Guest Sign In, and Launch Readiness with the SHA-256 Verify/Sync auto-patcher. Point it at your own New World build `22469132` game folder.
- **CachyOS / Linux Steam-Free Launcher** — `tools/linux-launcher`: a "Soulwarden Community Edition" GUI (`soulwarden-launcher-gui.py`) that opens maximized over an Aeternum background with a command-line fallback (`play-soulwarden-linux.sh`), LAN / Tailscale / Custom server choice with a live `/v1/tls/ca.pem` check, Guest Sign-In or a local display name, bundled GE-Proton with `umu-launcher` or a system `proton-cachyos`, and automatic hook, certificate, and `soulwarden.ini` staging into an isolated Wine prefix. See [`tools/linux-launcher/README-CACHYOS.txt`](tools/linux-launcher/README-CACHYOS.txt). This repository has the launcher scripts only; the hook DLL and the Proton runtime archives are not included.

## Extracting Game Data Locally

1. Point `SOULWARDEN_GAME_DIR` at your local New World build `22469132` installation (default `~/Games/soulwarden/game`) and optionally set `SOULWARDEN_GAMEDATA_DIR` (default `~/.local/share/soulwarden/gamedata`).
2. Run the extraction scripts in `tools/gamedata/` (including `housing.sh`, `territory.sh`, `fishing.sh`, `faction_shop.sh`, `game-modes.sh`, `level.sh`, `expedition_bosses.py`, `phase5a_soul_trials.py`, `phase6a_expedition_bosses.py`, `phase6b_expedition_bosses.py`, `phase6c_catacombs_bosses.py`, `phase9b_trials_and_lighthouse.py`, `phase9d_raids_and_trials.py`, and `ftue_content.py`) to generate your local JSON data files outside the repository. The [README](README.md#run-it) lists the tools.
3. Configure optional runtime paths via environment variables or CLI flags:
   - `SOULWARDEN_BACKUP_DIR` (default `./backups`)
   - `--patch-dir` / `SOULWARDEN_PATCH_DIR` (default `./release`, containing only Soulwarden's `steam_api64.dll` and `guest-launcher/SoulwardenGuestLauncher.exe`)
   - `--tls-sans` / `SOULWARDEN_TLS_SANS` (comma-separated LAN IP, Tailscale IP, and/or MagicDNS hostnames)
   - `SOULWARDEN_BIND_HOST` and `SOULWARDEN_ADVERTISE_HOST` for LAN / Tailscale hosting

See the [README](README.md) for the upstream feature list, build and test steps, and known limits, and the [roadmap](docs/ROADMAP.md#soulwarden-community-status) for what is implemented and what is still future work.
