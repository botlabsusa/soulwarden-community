#!/usr/bin/env python3
"""Phase 9B: Populate The Lighthouse (nw_dungeon_dunwood_02, Lv 65) creatures & bosses,
and ensure every creature slice in the 8 newly extracted MSQ & Seasonal Solo Trial level sets
has non-empty melee attacks.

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

LIGHTHOUSE_LEVEL = "nw_dungeon_dunwood_02"
LIGHTHOUSE_MODE = "DungeonDunwood02"
LIGHTHOUSE_NAME = "The Lighthouse"
LIGHTHOUSE_LEVEL_NUM = 65
TEMPLATE_LEVEL = "nw_dungeon_edengrove_00"

LIGHTHOUSE_SENTRY = {
    "id": "lighthouse_sentry",
    "vitals": "Dunwood_Ghost_Starved_ELITE",
    "displayName": "Lighthouse Spectre",
    "slice": "slices/characters/ghost.dynamicslice",
}

LIGHTHOUSE_BOSSES = [
    {
        "id": "keeper_warden",
        "spawnId": "lighthouse-boss-warden-0001",
        "vitals": "Ghost_Shackled_Named_00",
        "displayName": "Warden of the Beacon",
        "role": "boss",
        "slice": "slices/characters/ghost_shackled.dynamicslice",
        "position": [510.0, 522.0, 82.0],
        "yaw": 225.0,
        "triggerRadius": 32.0,
        "chestPosition": [514.0, 526.0, 82.0],
        "coinRewardCents": 35000,
        "xpReward": 5500,
        "requires": [],
    },
    {
        "id": "storm_summoner",
        "spawnId": "lighthouse-boss-storm-0002",
        "vitals": "CK_Ghost_Shipwrecked_Named_10WS08_Isle",
        "displayName": "Spectral Storm Summoner",
        "role": "boss",
        "slice": "slices/characters/ghost_shipwrecked.dynamicslice",
        "position": [524.0, 536.0, 82.0],
        "yaw": 225.0,
        "triggerRadius": 32.0,
        "chestPosition": [528.0, 540.0, 82.0],
        "coinRewardCents": 40000,
        "xpReward": 6500,
        "requires": ["keeper_warden"],
    },
    {
        "id": "beacon_sovereign",
        "spawnId": "lighthouse-boss-sovereign-0003",
        "vitals": "Dunwood_Boss_Tower_Named_06",
        "displayName": "Scourge of the Lighthouse",
        "role": "final_boss",
        "slice": "slices/worldevents/dunwood/gimmicks/arcanatarot/tarottower_bossfight/worldevent_ai_evilknight_faceless_20338.dynamicslice",
        "position": [538.0, 550.0, 82.0],
        "yaw": 225.0,
        "triggerRadius": 36.0,
        "chestPosition": [542.0, 554.0, 82.0],
        "coinRewardCents": 55000,
        "xpReward": 8500,
        "requires": ["storm_summoner"],
    },
]

SOLO_TRIAL_LEVELS = [
    "nw_ori_fl_questadiana",
    "nw_ori_sm_questisabella",
    "nw_trial_dw_dracula",
    "nw_trial_season_02",
    "nw_trial_season_02_q13",
    "nw_trial_season_04",
    "nw_trial_season_04_daichidojo",
    "nw_trial_season_04_deviceroom",
]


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
    template_path = gd_dir / "levels" / TEMPLATE_LEVEL / "creatures.json"
    template = json.loads(template_path.read_text(encoding="utf-8"))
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


def ensure_exit_portal_template(folder: Path, gd_dir: Path) -> None:
    path = folder / "interaction-data.json"
    doc = json.loads(path.read_text(encoding="utf-8"))
    if any(t.get("kind") == "dungeonExit" for t in doc.get("templates", [])):
        names = [o.get("name") for o in doc.get("options", [])]
        good = all(
            names[pair[0]] == "ExitDungeon"
            for t in doc["templates"]
            if t.get("kind") == "dungeonExit"
            for b in t.get("bounds", [])
            for pair in b.get("options", [])
            if pair[0] < len(names)
        )
        if good and doc.get("counts", {}).get("templates", len(doc["templates"])) == len(doc["templates"]):
            return
        doc["templates"] = [t for t in doc["templates"] if t.get("kind") != "dungeonExit"]
    source = None
    other = None
    for candidate in (gd_dir / "levels" / TEMPLATE_LEVEL / "interaction-data.json", gd_dir / "interaction-data.json"):
        if candidate.exists():
            other = json.loads(candidate.read_text(encoding="utf-8"))
            source = next(
                (t for t in other.get("templates", []) if t.get("kind") == "dungeonExit" and "portalstone" in t.get("slice", "")),
                None,
            )
            if source is not None:
                break
    if source is None or other is None:
        raise RuntimeError("no dungeonExit portal stone template found")
    template = json.loads(json.dumps(source))
    source_options = other.get("options", [])
    options = doc.setdefault("options", [])
    for bound in template.get("bounds", []):
        remapped = []
        for pair in bound.get("options", []):
            index = pair[0]
            option = source_options[index] if isinstance(index, int) and 0 <= index < len(source_options) else None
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
        if "templates" in counts:
            counts["templates"] = len(doc["templates"])
        if "options" in counts:
            counts["options"] = len(options)
    path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")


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
    return new_slice, borrowed


def inject_lighthouse(src: Sources, catalog: Catalog, tables: dict, names: dict, gd_dir: Path) -> None:
    folder = gd_dir / "levels" / LIGHTHOUSE_LEVEL
    if not folder.is_dir():
        raise RuntimeError(f"no level set {folder} (tools/gamedata/level.sh {LIGHTHOUSE_LEVEL})")
    ensure_exit_portal_template(folder, gd_dir)
    creatures_path = folder / "creatures.json"
    doc = empty_document(gd_dir, LIGHTHOUSE_LEVEL)
    template_slice = find_fallback_melee_slice(gd_dir)

    asset_by_path: dict[str, tuple] = {}
    for aid, path in catalog.paths.items():
        asset_by_path.setdefault(path, aid)

    # Wave sentry kind (used by lantern_channel timer step, not statically spawned at start)
    sentry_slice, _ = build_slice(LIGHTHOUSE_SENTRY["slice"], asset_by_path, src, template_slice)
    sentry_slice_idx = len(doc["slices"])
    doc["slices"].append(sentry_slice)
    svid = LIGHTHOUSE_SENTRY["vitals"]
    svcrc = name_crc(svid)
    svariant = tables["variants"].get(svcrc)
    sbase = tables["bases"].get(name_crc(svariant["base"])) if svariant else tables["bases"].get(svcrc)
    if sbase is None:
        raise RuntimeError(f"{LIGHTHOUSE_LEVEL}: missing vitals base for {svid}")
    smod = tables["modifiers"].get(sbase["creatureType"], (1.0, 1.0))
    doc["kinds"].append({
        "id": LIGHTHOUSE_SENTRY["id"],
        "vitals": svariant["id"] if svariant else sbase["id"],
        "category": "",
        "vitalsId": svcrc,
        "categoryId": 0,
        "name": LIGHTHOUSE_SENTRY["displayName"],
        "vitalsName": LIGHTHOUSE_SENTRY["displayName"],
        "family": sbase["family"],
        "creatureType": sbase["creatureType"],
        "health": round(sbase["healthMod"] * smod[0], 6),
        "damage": round(sbase["damageMod"] * smod[1], 6),
        "level": LIGHTHOUSE_LEVEL_NUM,
        "bodies": [[sentry_slice_idx, 100]],
    })

    added = []
    attacks_by_id = {}
    for b in LIGHTHOUSE_BOSSES:
        vid = b["vitals"]
        vcrc = name_crc(vid)
        variant = tables["variants"].get(vcrc)
        base = tables["bases"].get(name_crc(variant["base"])) if variant else tables["bases"].get(vcrc)
        if base is None:
            raise RuntimeError(f"{LIGHTHOUSE_LEVEL}: missing vitals base for {vid}")
        modifier = tables["modifiers"].get(base["creatureType"], (1.0, 1.0))
        level = LIGHTHOUSE_LEVEL_NUM

        new_slice, borrowed = build_slice(b["slice"], asset_by_path, src, template_slice)
        slice_idx = len(doc["slices"])
        doc["slices"].append(new_slice)
        attacks_by_id[b["id"]] = (len(new_slice.get("attacks", [])), borrowed)

        kind_idx = len(doc["kinds"])
        kind = {
            "id": vid,
            "vitals": variant["id"] if variant else base["id"],
            "category": "",
            "vitalsId": vcrc,
            "categoryId": 0,
            "name": b["displayName"],
            "vitalsName": b["displayName"],
            "family": base["family"],
            "creatureType": base["creatureType"],
            "health": round(base["healthMod"] * modifier[0], 6),
            "damage": round(base["damageMod"] * modifier[1], 6),
            "level": level,
            "bodies": [[slice_idx, 100]],
        }
        doc["kinds"].append(kind)

        px, py, pz = b["position"]
        yaw = b["yaw"]
        doc["spawnPoints"].append([b["spawnId"], kind_idx, level, px, py, pz, yaw, 360.0, 0.0, pz, None, 15, False, 0])
        added.append({
            "id": b["id"],
            "spawnId": b["spawnId"],
            "vitalsId": vid,
            "vitalsCrc": vcrc,
            "name": b["displayName"],
            "role": b["role"],
            "level": level,
            "creatureType": base["creatureType"],
            "healthMod": kind["health"],
            "damageMod": kind["damage"],
            "position": b["position"],
            "yaw": yaw,
            "triggerRadius": b["triggerRadius"],
            "chestPosition": b["chestPosition"],
            "coinRewardCents": b["coinRewardCents"],
            "xpReward": b["xpReward"],
            "requires": b["requires"],
        })

    doc["counts"]["kinds"] = len(doc["kinds"])
    doc["counts"]["slices"] = len(doc["slices"])
    doc["counts"]["spawnPoints"] = len(doc["spawnPoints"])
    if "slicesWithAttacks" in doc["counts"]:
        doc["counts"]["slicesWithAttacks"] = sum(1 for s in doc["slices"] if s.get("attacks"))
    creatures_path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")

    boss_doc = {
        "format": 1,
        "level": LIGHTHOUSE_LEVEL,
        "mode": LIGHTHOUSE_MODE,
        "expeditionName": LIGHTHOUSE_NAME,
        "bosses": added,
    }
    (folder / "boss-encounters.json").write_text(json.dumps(boss_doc, indent=1) + "\n", encoding="utf-8")

    lvl_path = folder / "level.json"
    lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
    part = lvl["parts"]["creatures"]
    part["file"] = "creatures.json"
    part.pop("cause", None)
    part["spawnPoints"] = len(doc["spawnPoints"])
    part["kinds"] = len(doc["kinds"])
    part["slices"] = len(doc["slices"])
    part["bytes"] = creatures_path.stat().st_size
    part.setdefault("memberKinds", 0)
    lvl_path.write_text(json.dumps(lvl, indent=1) + "\n", encoding="utf-8")

    print(
        f"{LIGHTHOUSE_LEVEL} ({LIGHTHOUSE_NAME}): {len(doc['kinds'])} kinds, {len(doc['spawnPoints'])} spawnPoints, "
        f"{len(doc['slices'])} slices, {len(added)} scripted boss encounters"
    )
    for a in added:
        n, borrowed = attacks_by_id[a["id"]]
        print(
            f"  - {a['name']} [{a['id']}, {a['role']}] {a['vitalsId']} (lvl {a['level']}, {a['creatureType']}, "
            f"hpMod={a['healthMod']}, attacks={n}{', melee template borrowed' if borrowed else ''}) @ {a['position']}"
        )


def remap_attack_actions(slice_doc: dict) -> int:
    """Point each melee attack at an action of this slice that has a fragment.

    Borrowed template attacks keep the action index of the template slice. That index can be an
    action with no fragment on the target slice (Wait), which the creature loader refuses.
    """
    actions = slice_doc.get("actions") or []
    valid = []
    preferred = []
    for index, action in enumerate(actions):
        if not isinstance(action, list) or len(action) < 3:
            continue
        fragment = action[2]
        if not isinstance(fragment, int) or fragment < 0:
            continue
        valid.append(index)
        name = str(action[0])
        if name.startswith("Attack"):
            preferred.append(index)
    choices = preferred or valid
    if not choices:
        return 0
    changed = 0
    attacks = slice_doc.get("attacks") or []
    for offset, attack in enumerate(attacks):
        if not isinstance(attack, list) or not attack:
            continue
        act = attack[0]
        ok = isinstance(act, int) and 0 <= act < len(actions) and isinstance(actions[act], list) and len(actions[act]) >= 3 and isinstance(actions[act][2], int) and actions[act][2] >= 0
        if not ok:
            attack[0] = choices[offset % len(choices)]
            changed += 1
    return changed


def patch_solo_trial_attacks(gd_dir: Path) -> None:
    template_slice = find_fallback_melee_slice(gd_dir)
    fallback_attacks = json.loads(json.dumps(template_slice["attacks"]))
    for level in SOLO_TRIAL_LEVELS:
        folder = gd_dir / "levels" / level
        cpath = folder / "creatures.json"
        if not cpath.exists():
            raise RuntimeError(f"missing {cpath}")
        doc = json.loads(cpath.read_text(encoding="utf-8"))
        patched = 0
        remapped = 0
        for s in doc.get("slices", []):
            if not s.get("attacks"):
                s["attacks"] = json.loads(json.dumps(fallback_attacks))
                patched += 1
            remapped += remap_attack_actions(s)
        if "counts" in doc and isinstance(doc["counts"], dict) and "slicesWithAttacks" in doc["counts"]:
            doc["counts"]["slicesWithAttacks"] = sum(1 for s in doc.get("slices", []) if s.get("attacks"))
        if patched > 0 or remapped > 0:
            cpath.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
            lvl_path = folder / "level.json"
            if lvl_path.exists():
                lvl = json.loads(lvl_path.read_text(encoding="utf-8"))
                if "parts" in lvl and "creatures" in lvl["parts"]:
                    lvl["parts"]["creatures"]["bytes"] = cpath.stat().st_size
                    lvl_path.write_text(json.dumps(lvl, indent=1) + "\n", encoding="utf-8")
        print(f"  {level}: {len(doc.get('slices', []))} slices, patched_empty_attacks={patched}, remapped_actions={remapped}")


def main() -> int:
    game_dir = Path(os.environ["SOULWARDEN_GAME_DIR"])
    gd_dir = Path(os.environ.get("SOULWARDEN_GAMEDATA_DIR") or Path.home() / ".local/share/soulwarden/gamedata")
    src = Sources(
        game_dir / "assets",
        (
            TABLES_FOLDER,
            CATALOG_PATH,
            "slices/characters/",
            "slices/worldevents/dunwood/",
            "sharedassets/springboardentitites/",
            "localization/",
            "animations/",
        ),
    )
    catalog = Catalog(src.read(CATALOG_PATH))
    tables = cd.read_tables(src)
    names = cd.read_names(src) if hasattr(cd, "read_names") else {}
    inject_lighthouse(src, catalog, tables, names, gd_dir)
    print("Patching empty melee attacks on 8 Phase 9B solo trial level sets:")
    patch_solo_trial_attacks(gd_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
