# Soulwarden Community Edition — Linux Admin Launcher

A standalone, dark obsidian-and-gold **Admin Launcher** for Linux hosts running a Soulwarden server.

## Features (8-Section Left-Nav Layout)
- **Dashboard:** Live server health, active session count, character list, world clock, and quick actions.
- **Players:** Guest account management, coin/item grants, PvP flag controls, and admin commands.
- **World & Events:** Live world summary, day/night world clock controls, territory & mutator status.
- **Economy:** Trading Post listings, auto-buyback tick, storage, and Solo Exchange.
- **PvP:** Optional PvP match queues (3v3 Arena, Outpost Rush, War, Capture the Flag) with Solo Practice mode.
- **Content & Quests:** Solo Tuning multipliers, Unlock All Store Cosmetics, FTUE Prologue (off by default).
- **Server & Backups:** Active-session safety check, online SQLite snapshots, and Bug Reports triage.
- **Settings:** First-run server address and AdminToken setup stored locally in `~/.config/soulwarden/admin-launcher.conf` (mode `0600`).

## Requirements
- Python 3.10+ with Tkinter (`python-tk` / `python3-tk`). No extra pip packages required.

## Usage
```bash
./Soulwarden-Admin-Launcher.sh
```

Self-test (headless):
```bash
python3 soulwarden-admin-launcher.py --selftest
```

## License
MIT License.
