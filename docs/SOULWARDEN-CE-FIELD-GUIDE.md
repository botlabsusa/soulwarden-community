# Soulwarden CE Player Field Guide

Soulwarden Community Edition (CE) is a local server and launcher suite for *New World: Aeternum*, built for solo play and small-group co-op. This field guide covers getting started, combat and builds, endgame systems, and solo or small-group PvE. It is written for players who supply their own legitimately owned copy of the game at build **22469132**.

Soulwarden CE is an independent community project with no affiliation with Amazon Games. It does not include, download, or serve copyrighted game files.

## Table of Contents

1. [Quick Start & Launchers](#quick-start--launchers)
2. [Combat, Weapons & Builds](#combat-weapons--builds)
3. [Endgame Gear, Economy & World](#endgame-gear-economy--world)
4. [Solo & Small-Group PvE Guide](#solo--small-group-pve-guide)
5. [Credits & Legal Notice](#credits--legal-notice)

## Quick Start & Launchers

Soulwarden CE runs the retail game client against your own LAN or private server, with no public game service required.

### What You Need

- **A legitimate copy of *New World: Aeternum*.** You must own the game.
- **Client build 22469132** (version 1.400.6031.6004151).
- **Local game data.** Extract your game data locally. Soulwarden CE does not include, download, or serve any copyrighted game files or client binaries.

### Windows Guest Launcher

On Windows, guests use **SoulwardenGuestLauncher.exe**, the friend launcher for joining a host's server. It opens maximized over an *Aeternum* background and does not require administrator privileges.

1. Open `SoulwardenGuestLauncher.exe`.
2. Enter the server URL provided by your host.
3. If the host has enabled guest authentication (`requireGuestAuth`), sign in with your guest credentials.
4. Point the launcher at the folder that holds your legitimate copy of *New World* at build 22469132.
5. Click **Verify / Sync**. The SHA-256 auto-patcher checks and syncs Soulwarden's own files, such as `steam_api64.dll`, through the server's client manifest. It does not touch your core game files.
6. Click **Play**.

The host uses a separate Windows admin launcher, `SoulwardenLauncher.exe`, for Solo Tuning, scaling presets, mounts, salvage and repair, the travel network, mutators, endgame gear and respec, daily Soul Trial status, backups, and guest accounts. That launcher is for the host, not for guests.

### Linux Guest Launcher (Steam-Free)

On Linux (tested on CachyOS), Soulwarden CE provides a GUI launcher that runs without the Steam client. It launches the game through **GE-Proton 11** and **umu-launcher**.

Prerequisites:

- `python3` (with Tk or GTK3)
- `umu-launcher`
- **GE-Proton 11** (bundled, or a system `proton-cachyos`)

Setup:

1. Start the GUI with `Soulwarden-Linux-Launcher.sh` from the Linux launcher folder. A command-line fallback, `play-soulwarden-linux.sh`, is also available.
2. Choose a LAN, Tailscale, or Custom server. The launcher performs a live server certificate check.
3. Use Guest Sign-In, or enter a local display name.
4. Point the launcher at your local *New World* build 22469132 folder.
5. The launcher stages the hook, certificate, and `soulwarden.ini` into an isolated Wine prefix, syncs `steam_api64.dll`, and launches the game through GE-Proton 11.

`install-linux-prereqs.sh` is named in the source brief as the Linux prerequisite install script for this launcher. The allowed sources only name it. They do not verify that the script is present, or what it installs.

The repository includes launcher scripts only. The hook DLL and the Proton runtime archives are not included.

### Auto-Patching and Updates

The server publishes a client manifest that is strictly limited to Soulwarden's own files:

- `steam_api64.dll`
- `SoulwardenGuestLauncher.exe`

**SHA-256 Verify/Sync** checks those files by hash. The server never serves *New World* client files.

### Guest Accounts and Safety

- Guest accounts use salted hashing.
- `requireGuestAuth` is off by default. When hosting for friends, enable it.
- Expose the server only on a trusted LAN or private VPN/mesh network. Never point this build at a public game service.
- Server logs, packet captures, and databases may contain player Steam IDs. Keep them out of bug reports.
- Use your own legitimately owned copy of the game.

## Combat, Weapons & Builds

### 15 Weapons, 90 Abilities

All 90 abilities work, across all 15 weapons. Each weapon has two skill trees with three active abilities each, so 6 active abilities per weapon. Active abilities have upgrades, and the trees also have passives. Cooldowns below are base cooldowns in seconds.

**Melee**

- **Sword & Shield:** Reverse Stab (20 s), Whirling Blade (15 s), Leaping Strike (18 s); Bash (25 s), Rush (20 s), Final Stand (35 s).
- **Rapier:** Slash (6 s), Flurry (16 s), Flourish (20 s); Riposte (18 s), Aerial Lunge (20 s), Evasion (12 s).
- **Hatchet:** Berserk (18 s), Feral Rush (12 s), Raging Torrent (15 s); Rending Throw (8 s), Social Distancing (18 s), Infected Throw (15 s).
- **Spear:** Javelin (15 s), Sweep (10 s), Cyclone (12 s); Skewer (15 s), Perforate (12 s), Vault Kick (15 s).
- **Great Axe:** Charge (20 s), Reap (18 s), Executioner (20 s); Whirlwind (30 s), Maelstorm (20 s), Gravity Well (30 s).
- **War Hammer:** Armor Breaker (12 s), Mighty Gavel (20 s), Wrecking Ball (15 s); Clear Out (15 s), Shockwave (20 s), Path of Destiny (22 s).
- **Greatsword:** Dash Attack (20 s), Combo (20 s), Defense Break (18 s); Counter (20 s), Drain Attack (18 s), Burst (20 s).
- **Flail:** Slam (18 s), Blast (20 s), Burst (16 s); Charge (25 s), Trip (18 s), Defensive Strike (22 s).

**Ranged and magic**

- **Bow:** Poison Shot (20 s), Evade Shot (15 s), Rain of Arrows (20 s); Rapid Shot (14 s), Penetrating Shot (18 s), Splinter Shot (22 s).
- **Musket:** Power Shot (12 s), Powder Burn (15 s), Shooters Stance (18 s); Traps (20 s), Sticky Bomb (12 s), Stopping Power (20 s).
- **Blunderbuss:** Claw Shot (20 s), Net Shot (20 s), Azoth Shrapnel Blast (14 s); Splitting Grenade (30 s), Mortar Shot (18 s), Vortex Shot (30 s).
- **Fire Staff:** Pillar of Fire (15 s), Meteor Shower (18 s), Fireball (15 s); Incinerate (12 s), Flame Thrower (8 s), Burn Out (20 s).
- **Ice Gauntlet:** Spikes (10 s), Ice Storm (20 s), Wind Chill (15 s); Ice Pylon (10 s), Ice Shower (30 s), Entombed (30 s).
- **Void Gauntlet:** Void Blade (10 s), Null Chamber (20 s), Scream (25 s); Decaying Orb (15 s), Draining Tether (25 s), Essence Rupture (20 s).
- **Life Staff:** Divine Embrace (6 s), Sacred Ground (20 s), Splash of Light (15 s); Orb of Protection (10 s), Lights Embrace (4 s), Beacon (35 s).

### 10 Heartrunes

Heartrunes unlock from the Brimstone Sands quest "Secrets of the Heartgem" (level 60 required). That quest rewards a Minor Heartrune of Cannon Blast. Equip one Heartrune in the heart rune slot.

Heartrunes have no cooldown timer. Charge builds by dealing or taking damage, and the gauge sits above the skill hotkey. At full charge, press **G** (default) to use the rune. The gauge then empties.

There are 10 Heartrunes. Each family has tiers: T1 (gear score 500, Minor), T2 (gear score 560, Major), T3 variants (gear score 625), and T4 variants (gear score 700).

- **Detonate:** A charge-up explosion, with haste while charging.
- **Bile Bomb:** A disease cloud.
- **Cannon Blast:** Fires a cannonball.
- **Grasping Vines:** Roots for 3 seconds.
- **Dark Ascent:** Leaps up and slams down.
- **Stoneform:** A defensive form.
- **Fire Storm:** A 2 m radius fire tornado travels up to 17 m, dealing Heartrune damage and burn. Allies inside gain 10% empower for 6 s.
- **Primal Fury:** Enrage, stagger, and damage within 3 m. You become a beast for 10 s, and can trigger it again to end early.
- **The Devourer:** Summoned up to 15 m away. It pushes back and knocks down. You have Grit during aim and startup, then a chomp.
- **Phantom Blades:** Swirling blades spin around you for 7 s.

### Blocking, Grit, and Guard-Break

- Max stamina is 100. Normal stamina regeneration is 33.33 per second, and 10 per second while blocking.
- Max winded time is 2.0 s.
- Dodge stamina cost: light or medium dodge 45, heavy dodge 50.
- Guard-break has a 2.0 s lockout.
- Grit makes you uninterruptible for its duration. Examples: Tenacity set bonus Stagger Grit (2.0 s) and Light Grit (3.0 s); Life Staff Divine Embrace Grit (1.5 s).
- Exhaust reduces stamina regeneration for a time. Examples: Flail passive Exhaust (5.0 s, stamina rate -0.15) and Musket Stopping Power Exhaust (8.0 s, stamina rate -0.1).

### Weapon Mastery Respec

Weapon Mastery respec is paid in Azoth, or free when `freeFastTravelAndRespec` is enabled. Only weapon mastery trees are reset this way. Attribute respec is also implemented, with a solo free toggle.

- Ranks 0–9: free
- Ranks 10–11: 6 Azoth
- Ranks 12–13: 13 Azoth
- Rank 14: 19 Azoth
- Rank 15: 25 Azoth
- Rank 16: 31 Azoth
- Rank 17: 38 Azoth
- Rank 18: 44 Azoth
- Rank 19: 50 Azoth

## Endgame Gear, Economy & World

### Level 70 / GS 800 / Trade Skill 250

Character progression is capped at **Level 70**. Gear can reach a maximum **Gear Score of 800**, and Trade Skills are capped at **250**. Rested XP is active. New characters start on the beach with 950 XP (Level 3), 150 coin, three Health Potions (T1), and starter weapon mastery. Archetype starting trade skills begin at rank 50.

### Artifact Kiln

All **73 Artifact Kiln recipes** (ArtifactCrafting) are unblocked at Gear Score 725. An artifact upgrade uses:

- 1 Matrix
- The artifact itself
- 500 Dark Matter
- 5 Gypsum Orbs
- 1 Chromatic Seal
- A fee of 1,000 coins

### Umbral Upgrades

Umbral Shard upgrades cover **Umbral 700–800**: they raise gear from Gear Score 700 to Gear Score 800.

### Gem and Runeglass Socketing

Gear can use **68 cut gems** and **154 Runeglass gems**, with class-aware perk resolution, replacement, and NoGem rules. There are 165 Runeglass crafting recipes (154 Runeglass gem recipes and 11 empty Runeglass case recipes).

- Runeglass gems are crafted at the Runeglass station (Jewelcrafting level 180) from 1 cut gem (T4), 1 matching empty Runeglass case, 2 Solvent (T5), and 1 precious ingot (T2).
- 14 gem families: Amber, Amethyst, Aquamarine, Carnelian, Diamond, Emerald, Jasper, Malachite, Moonstone, Onyx, Opal, Ruby, Sapphire, Topaz.
- 11 conversions: Arcane, Fire, Heal, Ice, Lightning, Mana, Melee, Nature, Ranged, Stamina, Void.
- Cut gems are crafted at the Outfitting station.

### Gypsum Kiln and Aptitude

The Gypsum Kiln handles orb refining, the weekly Dark Matter cast, named-item upgrades, artifact upgrades, and materia replicas.

- Orb crafting fee: 2.50 coins.
- Weekly Dark Matter cast: 20 orbs for a 5.00 coin fee, with a 7-day cooldown.
- Daily drop limits by color: Obsidian 3, Sapphire 2, Garnet 2, Emerald 2, Citrine 2, Amethyst 10, Ruby 3, Diamond 6, Topaz 15.
- Aptitude: after the Trade Skill cap, the leveling circle shows three markers. Each third awards a reward container (T1, T2, or T3) and Emerald Gypsum. Aptitude rollover works across all 17 eligible skills.

### Mounts and Riding

Mounts unlock at **Level 20**. The first mount quest, "My Kingdom for a Horse," is given by Jochi Khan and rewards the Moonshadow horse.

- Riding skill goes up to level 250, with speed tiers.
- Mount Vittles can be fed up to 3 times a day.
- Later mounts include the Dire Wolf and the Lion (sabretooth).
- Races: Tours (quickest route from start to finish) and Rallies (reach each checkpoint in sequence before the timer runs out).

### Salvage, Repair, and Durability

- Salvage yields coin and Repair Parts.
- Repair uses Repair Kits (T1–T5), or coin and Repair Parts, and restores an item to full durability.
- Items at 0 durability are broken until repaired.
- PvE death durability loss is configurable.

### Azoth, Shrines, and Fast Travel

Azoth is a currency with a cap of 2,500. It is spent on fast travel and on house recall cooldown resets (10–50 Azoth).

- The **161 shrines** discovery and fast-travel network has 161 travel places (133 shrines and 28 inns) across 16 territories.
- Discovery is per character. You must visit a destination once before you can fast travel there.
- Solo Tuning settings control the fast-travel Azoth cost. `freeFastTravelAndRespec` can make fast travel and respec free.

### Elite Chest Runs

**23 h Elite Chest Runs** use a persistent 23-hour lockout per character on elite chests, across 470 placements. The setting `unlockLockedEliteChests` turns that lockout off. Elite chest runs are groups moving through elite zones and looting elite chests.

### Fishing and Day/Night Bait

Fishing is a cast, hook, and reel loop. It keeps rare-catch XP and personal bests.

- Day/Night bait follows the world clock (Day, Dusk, Night, Dawn).
- Day and Dusk: saltwater nightcrawler bait (1–3).
- Night and Dawn: glowworm bait (1–3).
- Rare bait uses the same split, and requires a minimum container level of 5.
- Fishing data: 8 baits, 6 water types, 26 poles, 124 catchables, and 87 hotspots.

### Lore and Titles

- Titles unlock from 14 Title achievements, and the equipped title persists.
- There are 1,157 lore page objects across 245 lore topics. Reading a page adds it to the journal.

### Other Economy Features

- Solo Exchange is a self-contained item exchange in the Solo Exchange tab of the F8 tool window.
- Housing: 215 settlement house plots. You can buy and enter a house, use Recall to House, and equip up to 5 active trophy buffs.
- Faction shops are rank-gated for Marauder, Covenant, and Syndicate, and include PvE faction missions.
- TauntAI forces a normal creature to hold its target for 4 seconds. Elites and bosses ignore it.
- Camp binds are saved per character.

## Solo & Small-Group PvE Guide

Classic group content is adapted so one player, or a small group, can enter it. Puzzle plates or pads that normally need simultaneous players latch when the group is below the designed count.

### Expeditions and Catacombs

You can enter all **12 Classic Expeditions**, **The Lighthouse**, and **Catacombs** as a single player.

**The 12 Classic Expeditions**

These instances are tuned for 5 players and are accessible solo.

- **Amrine Excavation:** recommended level 25
- **The Starstone Barrows:** recommended level 35. Boss progression runs from Alectos the Relentless to Greundgul the Regent.
- **The Depths:** recommended level 45
- **The Dynasty Shipyard:** recommended level 55
- **Garden of Genesis:** recommended level 60
- **The Lazarus Instrumentality:** recommended level 60
- **Barnacles and Black Powder:** recommended level 60
- **Empyrean Forge:** recommended level 60
- **Tempest's Heart:** recommended level 60
- **The Ennead:** recommended level 60
- **Savage Divide:** recommended level 65 (required level 62)
- **Glacial Tarn:** recommended level 65 (required level 65). The 3-platform / 2-door puzzle needs players holding plates; solo, each platform latches its door.

**The Lighthouse**

Level 65, with three bosses and a solo puzzle chain. It is not mutable.

**Catacombs**

Catacombs is the Season 10 Nighthaven procedural dungeon for 1–3 players, required level 65. The layout is generated each run.

- Flow: scout boss locations (skull icons on the map), farm elites, complete trials, and collect Ascensions and Aspects. Levers unlock doors to boss rooms. Entering the purple circle around a boss starts the fight.
- Each boss kill raises difficulty and rewards. You can push on or extract. Rewards are granted on a successful exit.
- Splintered Souls are the in-run currency: fodder 4, plus 8, named-half 25, named 50, boss 100, special chest 100.
- Idol of Ascension costs 100 Splintered Souls and raises damage and max health.
- Aspects are colored statues with role buffs, one pick per statue per team.
- There are 8 level 75 bosses in a 30-minute run loop. Caches roll gear score 750 gear. The Overcharged set and the Elementally Charged set are gear score 760.

### Mutated Expeditions (M1–M3)

**M1–M3** mutated expeditions add affixes, scoring, and Bronze, Silver, and Gold medals. Eleven expeditions can be mutated: The Starstone Barrows, The Depths, The Dynasty Shipyard, Garden of Genesis, The Lazarus Instrumentality, Barnacles and Black Powder, Empyrean Forge, Tempest's Heart, The Ennead, Savage Divide, and Glacial Tarn. Amrine Excavation, The Lighthouse, and the raids are not mutable.

Unlock:

- Complete the regular version of that expedition at least once.
- A Silver or Gold rank on a tier unlocks the next tier.
- No tuning orb or key is required.

Structure:

- **M1:** one elemental mutation.
- **M2:** elemental mutation plus one promotion.
- **M3:** elemental mutation plus promotion plus one curse. M3 has the best rewards, including 4-socket gear.

Affixes:

- Elemental mutations (M1 and up): Hellfire (fire), Icebound (ice), Overgrown (nature), Eternal (void). Each converts 50% of enemy damage to its element.
- Promotions (M2 and up): Savage, Barbaric, Oppressive, Indomitable.
- Curses (M3): Censored, Desiccated, Fiendish, Frenzied.

Scoring and rewards:

- Score comes from time, enemy kills, named takedowns, and gathering. Team wipes on boss fights, and respawns, cost points.
- Mutated runs have no chests along the way. All loot is at the end, with a shared score and a Bronze, Silver, or Gold rank.
- Dark Matter: M1 Bronze 8, Silver 16, Gold 24; M2 Bronze 16, Silver 24, Gold 32; M3 Bronze 24, Silver 32, Gold 40.
- Mutator Materia (Bronze/Silver/Gold): M1 50/75/125, M2 100/150/200, M3 250/500/750.
- Every end-of-run reward row also rolls a chance at an artifact (gear score 700).

### Solo/Co-op Scaling Presets

Live expeditions are tuned for 5 players, and raids for 10. Scaling presets are **solo**, **duo**, **trio**, and **full_group**, so one to four players can take on group content. Puzzle latches apply below the designed count. Loot is unchanged and awarded per player.

Group limits in the build data: expeditions team capacity 5 and minimum group 3; 10-player raids and trials 10 and 6; Catacombs 3 and 0. Solo play overrides the minimum group size.

### Soul Trials and Daily Rotation

Soul Trials are solo only (maximum 1 player).

- Main-story own-level Soul Trials include Motherwell, Liang, Nihilo, Adiana, Isabella, and Dracula. There are 5 seasonal solo trials.
- Daily Soul Trials open at character level 65, under the Activity Finder.
- The rotation is deterministic: 3 of 19 trials per UTC day. The daily reward limit is **3/day Soul Trials**.
- A trial can be repeated, but only the first win of each trial per day gives a reward, so at most 3 daily rewards.
- Daily rewards roll gear (gear score 660–675), a coin purse, and perk charm materials.

### Solo-Scaled Raids and 10-Player Trials

**Hive of Gorgons**, **Isle of Night**, **The Hatchery**, and **Winter Rune Forge** are playable solo, with mode-keyed solo latches.

**Hive of Gorgons**

- Level 65, 10-player raid. It normally needs at least 6 players to enter; solo play overrides that minimum.
- Three wings, each with trash, environmental traps, a multi-player coordination puzzle, and a major boss. Solo, the multi-player puzzles get latches.
- Weekly per-boss loot lockout.

**Isle of Night**

- Level 70, 10-player raid, similar length and format to Hive of Gorgons.
- Three bosses, new enemy types, light puzzles, and set pieces.

**The Hatchery and Winter Rune Forge**

These are season 10-player raid trials. They are playable solo with the same latch adaptations as other solo-scaled content.

## Credits & Legal Notice

- **MIT credit:** Soulwarden Community Edition is built on the upstream `DevNvll/soulwarden` project, under the **MIT** License. All upstream copyrights and license terms remain intact. Soulwarden CE is released under the MIT License.
- **No copyrighted game files:** No copyrighted game files, client binaries, archives, or extracted game data are included. Soulwarden CE does not download or serve *New World* client files.
- **Required build:** Players must own a legitimate copy of *New World: Aeternum* at build **22469132**.
- Soulwarden CE is an independent community project with no affiliation with Amazon Games.

---

## Phases 14–20 Additions (Schema v35)

### Quests, Mount Races & Town Boards (Phases 14–16, 18D, 20D, 20E-2)
- **Quest Coverage:** Over **1,920 / 2,147** quests are supported with **0 stranded quests**, including expedition quest-item drops, Rank-5 Faction Story finales, Herihor (Challenging Pharaoh task 38), quest blocker stand-ins, and `09A_M5`.
- **Mount Races & Riding:** Timed mount race quests (`taskquickcourse`) work end-to-end with fixed Riding XP progression.
- **Town Boards & Faction Missions:** Dynamic Town Board / Community Goal missions and the custom PvE faction mission board (with `M_ReturnToGiver` turn-in and weapon-filter missions) are active.

### Opt-In PvP, Forts & Instanced Matches (Phases 17–18, 20A–20B, 20P)
- **Strictly Opt-In:** Unflagged players are completely immune to player damage. Queuing for an instanced match never auto-flags open-world PvP.
- **Open World & Forts:** Toggle your PvP flag natively in-game (Phase 20P) or from your Guest Launcher. Flagged players can run PvP faction missions and capture all **39 Fort Control Points**.
- **Instanced Modes & Crates:** Queue natively in-game or via the Guest Launcher **Join Match** buttons for **3v3 Arena**, **Outpost Rush**, **War** (spawning at **Brightwood Fortress**), and **Capture the Flag** to earn tiered PvP reward crates.

### Native Storage, Trading Post & Guest Launcher Tabs (Phases 20C, 20M, 20N)
- **Native In-Game Windows:** Open settlement Storage Sheds (Phase 20N) and the Trading Post (Phase 20M) directly in-game to deposit/withdraw items and search, buy, sell, or cancel market orders.
- **Launcher Parity:** The Windows and Linux **Soulwarden Community Edition** Guest Launchers also include **Trading Post** and **Storage** tabs backed by `/v1/market` and `/v1/storage`, sharing live state with the in-game windows.

### Chat, Titles, Achievements & Social Windows (Phase 20F)
- **Chat:** **Global** chat reaches every online player; **Area** chat reaches players within **100 m** in the same world or instance (rate-limited to 5 lines / 5 s).
- **Titles & Achievements:** Equip unlocked titles and track/unlock achievements natively in-game.
- **Groups, Player Trade & Companies:** Respond cleanly with solo-offline replies so opening those windows never hangs the client.

### Recipe Learning, Teleporters, Combat & Client Settings (Phases 20B, 20E, 20R)
- **Recipe Learning & Loot Sources:** Learn crafting recipes, upgrade trophies and runes, and obtain learning items from world loot sources.
- **Teleporters & Combat:** Fixed world teleporters and Necropolis pads, generic creature attacks across the world, and creature special effects (totem healing, Medusa gaze, nest spawns, corruption barbs).
- **Per-Character Client Settings:** Client settings persist per character in SQLite **schema v35** (`character_client_settings`).

### Filing Bug Reports (F12 — Phases 19, 20A)
- Press **F12** in-game (or click **Report Bug** in your Guest Launcher) to submit a bug report with automatic account, character, zone, and coordinate metadata.
- Screenshots attach automatically on Windows and X11 Linux; on **Wayland** or when the game window cannot be captured, the launcher falls back cleanly to a **text-only** report.
