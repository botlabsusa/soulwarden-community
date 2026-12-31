# Soulwarden Community Edition — Windows Admin Launcher

Native WPF (.NET 11, zero extra NuGet packages) Admin Launcher for Soulwarden server hosts.

## Layout (8 Sections)
1. **Dashboard:** Live server health, active session count, character list, world clock, and quick actions.
2. **Players:** Guest accounts, coin/item grants, PvP flag controls, admin commands, mounts, salvage/repair, and endgame gear.
3. **World & Events:** Live world summary, day/night clock, territory planning & 3-day lifestyle buffs, mutators, and daily trials.
4. **Economy:** Trading Post listings, auto-buyback tick, settlement storage, and Solo Exchange.
5. **PvP:** Optional PvP match queues (3v3 Arena, Outpost Rush, War, Capture the Flag) with Solo Practice mode.
6. **Content & Quests:** Solo Tuning multipliers, Unlock All Store Cosmetics, FTUE Prologue (off by default), character presets, shrines, lore & quests.
7. **Server & Backups:** Active-session safety check, online SQLite snapshots, and Bug Reports triage.
8. **Settings:** First-run server address and AdminToken setup stored locally in \`soulwarden.ini\`.

## Building
\`\`\`powershell
dotnet publish SoulwardenLauncher.csproj -c Release -r win-x64 --self-contained true -p:PublicBuild=true
\`\`\`

## License
MIT License.
