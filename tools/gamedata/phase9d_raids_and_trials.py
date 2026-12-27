#!/usr/bin/env python3
"""Phase 9D: solo-scaled raids and 10-player seasonal trials.

- Hive of Gorgons (nw_raid_cutlasskeys_00, RaidCutlassKeys00, Lv 65) and Isle of Night
  (nw_raid_monarchbluff_00, RaidMonarchsBluffs00, Lv 70): write creatures.json with the three raid bosses
  and their spawn points, and boss-encounters.json. The raid levels have no usual spawn points (their
  creatures are members of the encounter scripts of the mode root), so the bosses are scripted like the
  bosses of The Lighthouse (Phase 9B).
- The Hatchery 10-player mode (TrialSeason01 on nw_trial_season_02) and Winter Rune Forge 10-player mode
  (TrialSeason04 on nw_trial_season_04): add the 10-player boss kinds WITHOUT spawn points, so the solo
  trials of the same levels (TrialSeason02Q12, TrialSeason04Q05) keep their spawn points. The backend
  spawns these bosses with Creatures::spawn_member only in an instance of the 10-player mode.
  The Hatchery 10-player mode also gets the exit portal of the solo trial, tagged TrialSeason01.
- Every boss slice gets non-empty melee attacks whose action has a fragment (no Wait / fragment -1).

Idempotent: safe to re-run at any time.
"""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import creature_data as cd  # noqa: E402
from creature_data import CATALOG_PATH, TABLES_FOLDER, Catalog, Sources, name_crc  # noqa: E402

TEMPLATE_LEVEL = "nw_dungeon_edengrove_00"

RAIDS = [
    {
        "level": "nw_raid_cutlasskeys_00",
        "mode": "RaidCutlassKeys00",
        "name": "Hive of Gorgons",
        "levelNum": 65,
        "bosses": [
            {
                "id": "hercyne_echidna",
                "spawnId": "gorgons-boss-echidna-0001",
                "vitals": "Hercyne_Echidna",
                "displayName": "Echidna",
                "role": "boss",
                "slice": "slices/characters/hercyne_echidna.dynamicslice",
                "position": [987.0, 1210.0, 87.0],
                "coinRewardCents": 60000,
                "xpReward": 9000,
                "requires": [],
            },
            {
                "id": "hercyne_typhon",
                "spawnId": "gorgons-boss-typhon-0002",
                "vitals": "Hercyne_Typhon",
                "displayName": "Typhon",
                "role": "boss",
                "slice": "slices/characters/hercyne_typhon.dynamicslice",
                "position": [975.4, 1044.5, 85.0],
                "coinRewardCents": 70000,
                "xpReward": 11000,
                "requires": ["hercyne_echidna"],
            },
            {
                "id": "hercyne_broodmother",
                "spawnId": "gorgons-boss-broodmother-0003",
                "vitals": "Hercyne_Broodmother",
                "displayName": "The Broodmother",
                "role": "final_boss",
                "slice": "slices/characters/expeditions/hercyneraid/broodmother/hercyne_broodmother.dynamicslice",
                "position": [1220.1, 903.4, 207.8],
                "coinRewardCents": 90000,
                "xpReward": 14000,
                "requires": ["hercyne_typhon"],
            },
        ],
    },
    {
        "level": "nw_raid_monarchbluff_00",
        "mode": "RaidMonarchsBluffs00",
        "name": "Isle of Night",
        "levelNum": 70,
        "bosses": [
            {
                "id": "twin_jesters",
                "spawnId": "isleofnight-boss-jesters-0001",
                "vitals": "Lost_Twin_Jesters",
                "displayName": "The Twin Jesters",
                "role": "boss",
                "slice": "slices/dungeon/raid_monarchbluff/encounter1_jester/characters/lost_twin_jesters.dynamicslice",
                "position": [997.4, 378.1, 78.9],
                "coinRewardCents": 70000,
                "xpReward": 10000,
                "requires": [],
            },
            {
                "id": "lost_heiress",
                "spawnId": "isleofnight-boss-heiress-0002",
                "vitals": "IoN_Lost_Heiress",
                "displayName": "Dahut, the Lost Heiress",
                "role": "boss",
                "slice": "slices/dungeon/raid_monarchbluff/encounter2_heiressandpg/lost_heiress.dynamicslice",
                "position": [395.8, 183.4, 135.0],
                "coinRewardCents": 80000,
                "xpReward": 12000,
                "requires": ["twin_jesters"],
            },
            {
                "id": "lost_thorpe",
                "spawnId": "isleofnight-boss-thorpe-0003",
                "vitals": "IoN_Lost_Thorpe",
                "displayName": "Thorpe, the Soul Dominion",
                "role": "final_boss",
                "slice": "slices/characters/expeditions/isleofnight/lost_thorpe.dynamicslice",
                "position": [292.8, 542.9, 328.3],
                "coinRewardCents": 100000,
                "xpReward": 15000,
                "requires": ["lost_heiress"],
            },
        ],
    },
]

TEN_PLAYER_TRIALS = [
    {
        "level": "nw_trial_season_02",
        "mode": "TrialSeason01",
        "soloMode": "TrialSeason02Q12",
        "name": "The Hatchery (10-player)",
        "kinds": [
            {
                "id": "Evil_Knight_Flamekeeper_Boss",
                "vitals": "Evil_Knight_Flamekeeper_Boss",
                "displayName": "Hadish Azar, Keeper of Flame",
                "level": 66,
                "slice": "slices/characters/evil_knight_flamekeeper_boss.dynamicslice",
            },
        ],
        "exitPortalFrom": "TrialSeason02Q12",
    },
    {
        "level": "nw_trial_season_04",
        "mode": "TrialSeason04",
        "soloMode": "TrialSeason04Q05",
        "name": "The Winter Rune Forge (10-player)",
        "kinds": [
            {
                "id": "icedragon_governor",
                "vitals": "Ancient_Ice_Dragon",
                "displayName": "Ancient Ophidian Construct",
                "level": 70,
                "slice": "slices/characters/icedragon_governor.dynamicslice",
            },
            {
                "id": "ancient_ice_guardian_trial_boss",
                "vitals": "Naga_AncientGuardian_IceGuardian",
                "displayName": "Ice Guardian",
                "level": 70,
                "slice": "slices/characters/seasons/season_04/ancient_ice_guardian_trial_boss.dynamicslice",
            },
        ],
        "exitPortalFrom": None,
    },
]


def write_json(path: Path, doc) -> bool:
    text = json.dumps(doc, indent=1) + "\n"
    if path.exists() and path.read_text(encoding="utf-8") == text:
        return False
    path.write_text(text, encoding="utf-8")
    return True


def find_fallback_melee_slice(gd_dir: Path) -> dict:
    for candidate in (
        gd_dir / "levels" / TEMPLATE_LEVEL / "creatures.json",
        gd_dir / "creatures.json",
    ):
        if candidate.exists():
            doc = json.loads(candidate.read_text(encoding="utf-8"))
            for s in doc.get("slices", []):
                if s.get("attacks") and "ranged" not in s:
                    return json.loads(json.dumps(s))
    raise RuntimeError("No fallback melee attack slice found in gamedata")


def empty_document(gd_dir: Path, level: str) -> dict:
    template = json.loads((gd_dir / "levels" / TEMPLATE_LEVEL / "creatures.json").read_text(encoding="utf-8"))
    doc = json.loads(json.dumps(template))
    doc["world"] = level
    doc["level"] = level
    for key in ("slices", "kinds", "spawnPoints", "routes", "projectiles", "members"):
        if key in doc:
            doc[key] = []
    if isinstance(doc.get("keptOut"), dict):
        doc["keptOut"] = {}
    counts = doc.get("counts")
    if isinstance(counts, dict):
        for key, value in counts.items():
            if isinstance(value, bool):
                continue
            if isinstance(value, (int, float)):
                counts[key] = 0
            elif isinstance(value, dict):
                counts[key] = {k: 0 for k in value}
            elif isinstance(value, list):
                counts[key] = []
    return doc


def build_slice(sl_path: str, asset_by_path: dict, src: Sources, template_slice: dict) -> tuple[dict, bool]:
    aid = asset_by_path.get(sl_path)
    if aid is None:
        raise RuntimeError(f"missing catalog asset for {sl_path}")
    roots = src.stream(sl_path)
    info = cd.read_creature_slice(sl_path, aid, roots) if roots else {}
    new_slice = json.loads(json.dumps(template_slice))
    borrowed = True
    new_slice["path"] = sl_path
    new_slice["asset"] = aid[0].hex().upper()
    new_slice["sub"] = aid[1]
    if isinstance(info, dict):
        for key in ("slots", "movement", "vitals", "marker", "place", "capsule", "spawnRadius", "root", "combat", "nav", "behavior"):
            if key in info and info[key] is not None:
                new_slice[key] = info[key]
        if info.get("attacks"):
            new_slice["attacks"] = json.loads(json.dumps(info["attacks"]))
            borrowed = False
    if not new_slice.get("attacks"):
        new_slice["attacks"] = json.loads(json.dumps(template_slice["attacks"]))
        borrowed = True
    remap_attack_actions(new_slice)
    return new_slice, borrowed


def action_has_fragment(actions, index) -> bool:
    return (
        isinstance(index, int)
        and 0 <= index < len(actions)
        and isinstance(actions[index], list)
        and len(actions[index]) >= 3
        and isinstance(actions[index][2], int)
        and actions[index][2] >= 0
    )


def remap_attack_actions(slice_doc: dict) -> int:
    """Point each melee attack at an action of this slice that has a fragment (never Wait / fragment -1)."""
    actions = slice_doc.get("actions") or []
    valid, preferred = [], []
    for index, action in enumerate(actions):
        if action_has_fragment(actions, index):
            valid.append(index)
            if str(action[0]).startswith("Attack"):
                preferred.append(index)
    choices = preferred or valid
    if not choices:
        raise RuntimeError(f"{slice_doc.get('path')}: no action with a fragment")
    changed = 0
    for offset, attack in enumerate(slice_doc.get("attacks") or []):
        if not isinstance(attack, list) or not attack:
            continue
        if not action_has_fragment(actions, attack[0]):
            attack[0] = choices[offset % len(choices)]
            changed += 1
    return changed


def check_slice_attacks(slice_doc: dict) -> None:
    actions = slice_doc.get("actions") or []
    attacks = slice_doc.get("attacks") or []
    if not attacks:
        raise RuntimeError(f"{slice_doc.get('path')}: no melee attacks")
    for attack in attacks:
        if not action_has_fragment(actions, attack[0]):
            raise RuntimeError(f"{slice_doc.get('path')}: attack action {attack[0]} has no fragment")


def vitals_row(tables: dict, vid: str):
    vcrc = name_crc(vid)
    variant = tables["variants"].get(vcrc)
    base = tables["bases"].get(name_crc(variant["base"])) if variant else tables["bases"].get(vcrc)
    if base is None:
        raise RuntimeError(f"missing vitals base for {vid}")
    modifier = tables["modifiers"].get(base["creatureType"], (1.0, 1.0))
    return vcrc, variant, base, modifier


def make_kind(tables: dict, kind_id: str, vid: str, display: str, level: int, slice_idx: int) -> dict:
    vcrc, variant, base, modifier = vitals_row(tables, vid)
    return {
        "id": kind_id,
        "vitals": variant["id"] if variant else base["id"],
        "category": "",
        "vitalsId": vcrc,
        "categoryId": 0,
        "name": display,
        "vitalsName": display,
        "family": base["family"],
        "creatureType": base["creatureType"],
        "health": round(base["healthMod"] * modifier[0], 6),
        "damage": round(base["damageMod"] * modifier[1], 6),
        "level": level,
        "bodies": [[slice_idx, 100]],
    }


def update_counts(doc: dict) -> None:
    counts = doc.setdefault("counts", {})
    counts["kinds"] = len(doc["kinds"])
    counts["slices"] = len(doc["slices"])
    counts["spawnPoints"] = len(doc["spawnPoints"])
    if "slicesWithAttacks" in counts:
        counts["slicesWithAttacks"] = sum(1 for s in doc["slices"] if s.get("attacks"))


def update_level_json(folder: Path, doc: dict) -> None:
    lvl_path = folder / "level.json"
    lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
    part = lvl["parts"].setdefault("creatures", {})
    part["file"] = "creatures.json"
    part.pop("cause", None)
    part["spawnPoints"] = len(doc["spawnPoints"])
    part["kinds"] = len(doc["kinds"])
    part["slices"] = len(doc["slices"])
    part["bytes"] = (folder / "creatures.json").stat().st_size
    part.setdefault("memberKinds", 0)
    write_json(lvl_path, lvl)


def ensure_exit_portal_template(folder: Path, gd_dir: Path) -> None:
    path = folder / "interaction-data.json"
    doc = json.loads(path.read_text(encoding="utf-8"))
    if any(t.get("kind") == "dungeonExit" for t in doc.get("templates", [])):
        return
    source, other = None, None
    for candidate in (gd_dir / "levels" / TEMPLATE_LEVEL / "interaction-data.json", gd_dir / "interaction-data.json"):
        if candidate.exists():
            other = json.loads(candidate.read_text(encoding="utf-8"))
            source = next((t for t in other.get("templates", []) if t.get("kind") == "dungeonExit" and "portalstone" in t.get("slice", "")), None)
            if source is not None:
                break
    if source is None:
        raise RuntimeError("no dungeonExit portal stone template found")
    template = json.loads(json.dumps(source))
    source_options = other.get("options", [])
    options = doc.setdefault("options", [])
    for bound in template.get("bounds", []):
        remapped = []
        for pair in bound.get("options", []):
            option = source_options[pair[0]] if isinstance(pair[0], int) and 0 <= pair[0] < len(source_options) else None
            if option is None:
                continue
            found = next((i for i, o in enumerate(options) if o.get("name") == option.get("name")), None)
            if found is None:
                options.append(json.loads(json.dumps(option)))
                found = len(options) - 1
            remapped.append([found, *pair[1:]])
        bound["options"] = remapped
    doc.setdefault("templates", []).append(template)
    counts = doc.get("counts")
    if isinstance(counts, dict):
        counts["templates"] = len(doc["templates"])
        if "options" in counts:
            counts["options"] = len(options)
    write_json(path, doc)


def build_raid(raid: dict, src: Sources, catalog: Catalog, tables: dict, gd_dir: Path) -> None:
    level = raid["level"]
    folder = gd_dir / "levels" / level
    if not folder.is_dir():
        raise RuntimeError(f"no level set {folder} (tools/gamedata/level.sh {level})")
    ensure_exit_portal_template(folder, gd_dir)
    template_slice = find_fallback_melee_slice(gd_dir)
    asset_by_path: dict[str, tuple] = {}
    for aid, path in catalog.paths.items():
        asset_by_path.setdefault(path, aid)

    doc = empty_document(gd_dir, level)
    added, report = [], []
    for b in raid["bosses"]:
        new_slice, borrowed = build_slice(b["slice"], asset_by_path, src, template_slice)
        check_slice_attacks(new_slice)
        slice_idx = len(doc["slices"])
        doc["slices"].append(new_slice)
        kind_idx = len(doc["kinds"])
        kind = make_kind(tables, b["vitals"], b["vitals"], b["displayName"], raid["levelNum"], slice_idx)
        doc["kinds"].append(kind)
        px, py, pz = b["position"]
        doc["spawnPoints"].append([b["spawnId"], kind_idx, raid["levelNum"], px, py, pz, 180.0, 360.0, 0.0, pz, None, 15, False, 0])
        added.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": b["vitals"],
            "vitalsCrc": name_crc(b["vitals"]),
            "name": b["displayName"],
            "role": b["role"],
            "level": raid["levelNum"],
            "creatureType": kind["creatureType"],
            "healthMod": kind["health"],
            "damageMod": kind["damage"],
            "position": b["position"],
            "yaw": 180.0,
            "triggerRadius": 36.0,
            "chestPosition": [px + 4.0, py + 4.0, pz],
            "coinRewardCents": b["coinRewardCents"],
            "xpReward": b["xpReward"],
            "requires": b["requires"],
        })
        report.append(f"  - {b['displayName']} [{b['id']}, {b['role']}] {b['vitals']} ({kind['creatureType']}) attacks={len(new_slice['attacks'])}"
                      f"{' (melee template borrowed)' if borrowed else ''} @ {b['position']}")
    update_counts(doc)
    write_json(folder / "creatures.json", doc)
    write_json(folder / "boss-encounters.json", {
        "format": 1,
        "level": level,
        "mode": raid["mode"],
        "expeditionName": raid["name"],
        "bosses": added,
    })
    update_level_json(folder, doc)
    idata = json.loads((folder / "interaction-data.json").read_text(encoding="utf-8"))
    exits = [p for p in idata.get("exitPortals", []) if p.get("mode") == raid["mode"]]
    print(f"{level} ({raid['name']}): {len(doc['kinds'])} kinds, {len(doc['spawnPoints'])} spawnPoints, {len(added)} bosses, {len(exits)} exit portal(s)")
    for line in report:
        print(line)


def build_trial(trial: dict, src: Sources, catalog: Catalog, tables: dict, gd_dir: Path) -> None:
    level = trial["level"]
    folder = gd_dir / "levels" / level
    cpath = folder / "creatures.json"
    if not cpath.exists():
        raise RuntimeError(f"no creatures.json in {folder}")
    template_slice = find_fallback_melee_slice(gd_dir)
    asset_by_path: dict[str, tuple] = {}
    for aid, path in catalog.paths.items():
        asset_by_path.setdefault(path, aid)
    doc = json.loads(cpath.read_text(encoding="utf-8"))
    spawns_before = len(doc.get("spawnPoints", []))
    report = []
    for k in trial["kinds"]:
        # A kind or slice that the level set already has (icedragon_governor is a member of the solo trial
        # encounters) stays as extracted: only its attacks are checked. New kinds get a new slice.
        kind_idx = next((i for i, e in enumerate(doc["kinds"]) if e.get("id") == k["id"]), None)
        slice_idx = next((i for i, s in enumerate(doc["slices"]) if s.get("path") == k["slice"]), None)
        if kind_idx is not None and slice_idx is not None:
            check_slice_attacks(doc["slices"][slice_idx])
            report.append(f"  - kind {k['id']} already in the level set: kept as extracted, attacks={len(doc['slices'][slice_idx]['attacks'])}")
            continue
        new_slice, borrowed = build_slice(k["slice"], asset_by_path, src, template_slice)
        check_slice_attacks(new_slice)
        if slice_idx is None:
            slice_idx = len(doc["slices"])
            doc["slices"].append(new_slice)
        n_attacks = len(new_slice["attacks"])
        if kind_idx is None:
            doc["kinds"].append(make_kind(tables, k["id"], k["vitals"], k["displayName"], k["level"], slice_idx))
        report.append(f"  - kind {k['id']} ({k['vitals']}, lvl {k['level']}) slice {k['slice']} attacks={n_attacks}"
                      f"{' (melee template borrowed)' if borrowed else ''}")
    if len(doc.get("spawnPoints", [])) != spawns_before:
        raise RuntimeError("spawn points changed")
    update_counts(doc)
    write_json(cpath, doc)
    update_level_json(folder, doc)

    ipath = folder / "interaction-data.json"
    idata = json.loads(ipath.read_text(encoding="utf-8"))
    portals = idata.setdefault("exitPortals", [])
    if trial["exitPortalFrom"] and not any(p.get("mode") == trial["mode"] for p in portals):
        for p in [p for p in portals if p.get("mode") == trial["exitPortalFrom"]]:
            clone = json.loads(json.dumps(p))
            clone["mode"] = trial["mode"]
            clone["map"] = trial["mode"]
            clone["spawner"] = f"{p.get('spawner', 'Exit')}_{trial['mode']}"
            portals.append(clone)
    write_json(ipath, idata)
    exits = [p for p in portals if p.get("mode") == trial["mode"]]
    print(f"{level} ({trial['name']}): {len(trial['kinds'])} 10-player boss kind(s), spawnPoints {len(doc['spawnPoints'])} (unchanged), "
          f"{len(exits)} exit portal(s) for {trial['mode']}")
    for line in report:
        print(line)


def main() -> int:
    game_dir = Path(os.environ["SOULWARDEN_GAME_DIR"])
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR") or Path.home() / ".local/share/soulwarden/gamedata")
    src = Sources(
        game_dir / "assets",
        (
            TABLES_FOLDER,
            CATALOG_PATH,
            "slices/characters/",
            "slices/dungeon/",
            "slices/worldevents/dunwood/",
            "sharedassets/springboardentitites/",
            "localization/",
            "animations/",
        ),
    )
    catalog = Catalog(src.read(CATALOG_PATH))
    tables = cd.read_tables(src)
    for raid in RAIDS:
        build_raid(raid, src, catalog, tables, gd_dir)
    for trial in TEN_PLAYER_TRIALS:
        build_trial(trial, src, catalog, tables, gd_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
