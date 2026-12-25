# Soulwarden Community

**Community build for community play** — a solo and small-group co-op local server build of New World: Aeternum, with Windows WPF Admin and Guest Launchers.

A community fork of [Project Soulwarden](https://github.com/DevNvll/soulwarden) (MIT licensed), extending the local New World: Aeternum server (build `22469132`) with self-contained progression, economy, housing, expeditions, guest auth, and Windows WPF launchers.

> **Attribution & License:** Based on upstream [`DevNvll/soulwarden`](https://github.com/DevNvll/soulwarden) under the [MIT License](LICENSE). All upstream copyrights and license terms remain intact.

> **No Copyrighted Game Assets Included:** This repository contains **zero** New World client binaries, `.pak` archives, or extracted game data files. You must own a legitimate Steam copy of New World (Steam App `1063730`, build `22469132`) and extract game data locally using the scripts in `tools/gamedata/`.

## What's Added in Soulwarden Community

### Gameplay & Progression
- **Solo Tuning & Economy** — Live-configurable XP, coin, loot, gathering, and damage multipliers with a built-in `solo-veteran` Level 65 character preset.
- **Solo Exchange, Faction Shops & Mission Board** — Self-contained item exchange, rank-gated Marauder / Covenant / Syndicate shops, and PvE faction mission board.
- **Solo Expeditions** — Amrine Excavation, Starstone Barrows (with boss progression & checkpoints), and The Depths tuned for solo/co-op play.
- **Player Housing** — 215 settlement plots, up to 5 active trophy buffs, and Recall to House.
- **Fishing Minigame** — Full cast/hook/reel loop with rare-catch XP and SQLite personal-best tracking.
- **Solo Trading Post & Global Storage Shed** — Gear-score and perk-preserving orders, self-buy protection, NPC auto-buyback ticks, and 16-settlement shared storage.
- **Town Projects & 3-Day Lifestyle Buffs** — Settlement crafting/refining stations, Town Project Board missions, and 12 toggleable 3-day lifestyle buffs.

### Hosting, Auth & Tooling
- **Multi-Network LAN & Tailscale Support** — Per-request `RepAddress` matching against configured TLS Subject Alternative Names (`--tls-sans`), so local LAN and remote Tailscale players connect seamlessly to the same server.
- **Guest Accounts & Auth** — PBKDF2-HMAC-SHA256 salted guest accounts (`/v1/auth/login|me|logout`), `X-Soulwarden-Admin`-gated `/admin/v1/guests`, and a persisted `requireGuestAuth` toggle (off by default).
- **Server Manifest & Whitelisted Auto-Patcher** — `GET /v1/client/manifest.json` and `GET /v1/client/files/{name}` strictly whitelisted to Soulwarden's own `steam_api64.dll` and `SoulwardenGuestLauncher.exe` (never serves New World client files).
- **Hot SQLite Backups** — On-demand SQLite snapshots via `/admin/v1/backups` (`SOULWARDEN_BACKUP_DIR`, defaults to `./backups`).
- **Windows WPF Launchers**:
  - `tools/win-launcher-gui` (`SoulwardenLauncher.exe`): Admin launcher with Solo Tuning, Territory/Buffs, Backups, World/Systems, and Guest Accounts management.
  - `tools/win-guest-launcher` (`SoulwardenGuestLauncher.exe`): Zero-admin-code friend launcher with Guest Sign In, Launch Readiness & SHA-256 Verify/Sync Auto-Patcher, and a guided **First-Time Steam Depot Setup Assistant** for build `22469132`.

## Extracting Game Data Locally

1. Point `SOULWARDEN_GAME_DIR` at your local New World build `22469132` installation (default `~/Games/soulwarden/game`) and optionally set `SOULWARDEN_GAMEDATA_DIR` (default `~/.local/share/soulwarden/gamedata`).
2. Run the extraction scripts in `tools/gamedata/` (including `housing.sh`, `territory.sh`, `fishing.sh`, `faction_shop.sh`, and `expedition_bosses.py`) to generate your local JSON data files outside the repository.
3. Configure optional runtime paths via environment variables or CLI flags:
   - `SOULWARDEN_BACKUP_DIR` (default `./backups`)
   - `--patch-dir` (default `./release`, containing only Soulwarden's `steam_api64.dll` and `guest-launcher/SoulwardenGuestLauncher.exe`)
   - `--tls-sans` (comma-separated LAN IP, Tailscale IP, and/or MagicDNS hostnames)
