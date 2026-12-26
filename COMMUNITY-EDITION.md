# Soulwarden Community

**Community build for community play** — a solo and small-group co-op local server build of New World: Aeternum, with Windows WPF Admin and Guest Launchers and a CachyOS / Linux Steam-free launcher.

A community fork of [Project Soulwarden](https://github.com/DevNvll/soulwarden) (MIT licensed), extending the local New World: Aeternum server (build `22469132`) with self-contained progression, economy, housing, expeditions, guest auth, and launchers for Windows and Linux.

> **Attribution & License:** Based on upstream [`DevNvll/soulwarden`](https://github.com/DevNvll/soulwarden) under the [MIT License](LICENSE). All upstream copyrights and license terms remain intact.

> **No Copyrighted Game Assets Included:** This repository contains **zero** New World client binaries, `.pak` archives, or extracted game data files. You must own a legitimate Steam copy of New World (Steam App `1063730`, build `22469132`) and extract game data locally using the scripts in `tools/gamedata/`.

## What's Added in Soulwarden Community

The player database is **SQLite schema v28**. Older databases are migrated forward when the backend opens them.

### Gameplay & Progression
- **Solo Tuning & Economy** — Live-configurable XP, coin, loot, gathering, and damage multipliers (`/admin/v1/tuning`) with a built-in `solo-veteran` Level 65 character preset.
- **Solo Exchange** — A self-contained item exchange in the **Solo Exchange** tab of the F8 tool window (`/admin/v1/exchange/catalog`, `/admin/v1/exchange/buy`).
- **Faction Shops & Mission Board** — Rank-gated Marauder / Covenant / Syndicate shops (purchase request 3741) and the PvE faction mission selection (3818).
- **Solo Expeditions** — Amrine Excavation, Starstone Barrows (boss progression from Alectos the Relentless to Greundgul the Regent, checkpoints, and exit portals), and The Depths. One player can enter an expedition.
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
  - `tools/win-launcher-gui` (`SoulwardenLauncher.exe`): Admin launcher with Solo Tuning, Territory/Buffs, Backups, World/Systems, and Guest Accounts management.
  - `tools/win-guest-launcher` (`SoulwardenGuestLauncher.exe`): Zero-admin-code friend launcher with Guest Sign In, Launch Readiness & SHA-256 Verify/Sync Auto-Patcher, and a guided **First-Time Steam Depot Setup Assistant** for build `22469132`.
- **CachyOS / Linux Steam-Free Launcher** — `tools/linux-launcher`: a dark GUI (`soulwarden-launcher-gui.py`) with a command-line fallback (`play-soulwarden-linux.sh`), LAN / Tailscale / Custom server choice with a live `/v1/tls/ca.pem` check, Guest Sign-In or a local display name, bundled GE-Proton with `umu-launcher` or a system `proton-cachyos`, and automatic hook, certificate, and `soulwarden.ini` staging into an isolated Wine prefix. See [`tools/linux-launcher/README-CACHYOS.txt`](tools/linux-launcher/README-CACHYOS.txt). This repository has the launcher scripts only; the hook DLL and the Proton runtime archives are not included.

## Extracting Game Data Locally

1. Point `SOULWARDEN_GAME_DIR` at your local New World build `22469132` installation (default `~/Games/soulwarden/game`) and optionally set `SOULWARDEN_GAMEDATA_DIR` (default `~/.local/share/soulwarden/gamedata`).
2. Run the extraction scripts in `tools/gamedata/` (including `housing.sh`, `territory.sh`, `fishing.sh`, `faction_shop.sh`, `game-modes.sh`, `level.sh`, and `expedition_bosses.py`) to generate your local JSON data files outside the repository. The [README](README.md#run-it) lists the tools.
3. Configure optional runtime paths via environment variables or CLI flags:
   - `SOULWARDEN_BACKUP_DIR` (default `./backups`)
   - `--patch-dir` / `SOULWARDEN_PATCH_DIR` (default `./release`, containing only Soulwarden's `steam_api64.dll` and `guest-launcher/SoulwardenGuestLauncher.exe`)
   - `--tls-sans` / `SOULWARDEN_TLS_SANS` (comma-separated LAN IP, Tailscale IP, and/or MagicDNS hostnames)
   - `SOULWARDEN_BIND_HOST` and `SOULWARDEN_ADVERTISE_HOST` for LAN / Tailscale hosting

See the [README](README.md) for the upstream feature list, build and test steps, and known limits, and the [roadmap](docs/ROADMAP.md#soulwarden-community-status) for what is implemented and what is still future work.
