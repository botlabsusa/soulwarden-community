# Launchers: Admin vs. Guest Architecture

Soulwarden Community Edition maintains a **strict separation** between the host's **Admin Launcher** and the player-facing **Guest Launchers**. Admin controls, server tokens, and host tooling never exist in Guest builds.

## Guest Launchers ("Soulwarden Community Edition")

All guest launchers are branded **Soulwarden Community Edition** and are safe to distribute to players on a private server. They authenticate strictly with per-player **guest session tokens** (`X-Soulwarden-Session` / `Authorization: Bearer`), never store or send an admin token, and contain no game-download assistants or copyrighted game files.

### Windows Guest Launcher (`SoulwardenGuestLauncher.exe`)
- **Source:** `tools/win-guest-launcher/` (native WPF, `.NET 11` self-contained single-file `win-x64` executable, no extra NuGet packages).
- **Features:**
  - Server connection presets (LAN, Tailscale/remote, or custom host/ports) and local client hook sync.
  - Guest account sign-in/sign-out (`/v1/auth/*`) and Steam-free launch of `Bin64\NewWorld.exe` (build `22469132`).
  - **PvP Panel:** Open-world PvP flag toggle and Join/Leave Match buttons for 3v3 Arena, Outpost Rush, War, and Capture the Flag (`/v1/pvp/*`).
  - **Trading Post & Storage Tabs (Phase 20C):** Browse/search/buy/sell/cancel orders (`/v1/market`) and inspect/deposit/withdraw/search settlement storage (`/v1/storage`), sharing live state with the native in-game windows.
  - **Bug Reports (F12):** Submit bug reports with automatic game-window screenshot capture and text-only fallback (`POST /v1/bugreports`).

### Linux / CachyOS Guest Launcher (`soulwarden-linux-launcher.zip`)
- **Source:** `tools/linux-launcher/` (`soulwarden-launcher-gui.py`, `play-soulwarden-linux.sh`, `Soulwarden-Linux-Launcher.sh`, `Install-Desktop-Shortcut.sh`, `install-linux-prereqs.sh`, `README-CACHYOS.txt`).
- **Features:**
  - Steam-free Proton/Wine launch on Linux and CachyOS without requiring the Steam client to be running.
  - Parity with the Windows Guest Launcher: guest sign-in, server presets, PvP flag & match queues, Trading Post & Storage tabs, and F12 bug reports with automatic **Wayland text-only fallback** (Phase 20A).
  - Explicitly unsets any `SOULWARDEN_ADMIN_TOKEN` environment variable before launching.

## Admin Launcher (`SoulwardenLauncher.exe` — Host Only)

- **Source:** `tools/win-launcher-gui/` (native WPF, host-only — **never** included in guest release packages).
- **Authentication:** Uses the host's `X-Soulwarden-Admin` token against `/admin/v1/*` endpoints.
- **Host-Only Capabilities:**
  - Live **Solo Tuning** multipliers (XP, coin, loot, gathering, damage, expedition scaling, durability loss, Azoth/fast-travel rules).
  - **Guest Account Management:** Create, reset, and manage player accounts.
  - **World & Progression Consoles:** Mounts & Riding, Salvage & Repair, Shrine & Travel Network, Mutated Expeditions (M1–M3 rotation), Territory Console, Endgame/Raids, and Admin PvP controls.
  - **Bug Reports Triage Tab (Phases 19B–19D):** List, filter (`open` / `resolved` / `all`), view screenshots, resolve with notes, reopen, delete, or file admin bug reports.

## Release Scrubbing Rules

Before any public or guest release package is staged:
1. Only the Windows Guest Launcher (`SoulwardenGuestLauncher.exe`) and Linux Guest Launcher (`soulwarden-linux-launcher.zip`) are packaged. The Admin Launcher is excluded.
2. Default connection presets are scrubbed to RFC-compliant placeholders (`127.0.0.1` for LAN, `203.0.113.10` for remote/Tailscale) with no private IPs, tailnet hostnames, personal names/emails, home paths, tokens, or game-download helper strings.
3. Both the text leak scanner and the single-file .NET bundle scanner must report **0 matches**.
