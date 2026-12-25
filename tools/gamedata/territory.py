#!/usr/bin/env python3
"""
Phase 4C: Extract territory-data.json (13 Aeternum settlements, 10 crafting/refining stations,
12 3-day Lifestyle Buffs grounded in mission-data.json & ability-data.json, and 12 Town Project
Board mission templates) for Soulwarden solo-offline play.
"""
import argparse
import os
import json
from pathlib import Path

STATION_SPECS = [
    ("forge", "Forge", "crafting", "Blacksmithing"),
    ("outfitting", "Outfitting Station", "crafting", "Outfitting"),
    ("workshop", "Workshop", "crafting", "Engineering"),
    ("arcana", "Arcana Repository", "crafting", "Alchemy"),
    ("kitchen", "Kitchen", "crafting", "Cooking"),
    ("stonecutting", "Stonecutting Table", "refining", "Masonry"),
    ("smelter", "Smelter", "refining", "Smelting"),
    ("loom", "Loom", "refining", "Weaving"),
    ("tannery", "Tannery", "refining", "Tanning"),
    ("woodshop", "Woodshop", "refining", "Carpentry"),
]

LIFESTYLE_BUFF_SPECS = [
    ("armorer_inspiration", "Armorer's Inspiration", "crafting_gs",
     "+5 Minimum GS when crafting Armor", "OutfittersInspirationProjectId",
     "OutfittersInspirationLSB", 5, 0.0),
    ("weaponsmith_temperament", "Weaponsmith's Temperament", "crafting_gs",
     "+5 Minimum GS when crafting Weapons", "BlacksmithTemperamentProjectId",
     "BlacksmithTemperamentLSB", 5, 0.0),
    ("arcanist_wisdom", "Arcanist's Wisdom", "crafting_gs",
     "+5 Minimum GS when crafting Arcana", "ArcaneWisdomProjectId",
     "ArcaneWisdomLSB", 5, 0.0),
    ("engineer_patience", "Engineer's Patience", "crafting_gs",
     "+5 Minimum GS when crafting Engineering", "EngineersPatienceProjectId",
     "EngineersPatienceLSB", 5, 0.0),
    ("chef_techniques", "Chef's Secret Techniques", "crafting_gs",
     "+5 Minimum GS when crafting Cooking / Bonus Food", "ChefsPassionProjectId",
     "ChefsPassionLSB", 5, 0.0),
    ("healthy_toast", "Healthy Toast", "combat",
     "+10% Max Health", "ArcaneBlessingProjectId",
     "ArcaneBlessingLSB", 0, 0.10),
    ("hale_and_hearty", "Hale and Hearty", "combat",
     "+10% Max Stamina / Combat Stamina", "HaleandHeartyProjectId",
     "HaleandHeartyLSB", 0, 0.10),
    ("miners_resolve", "Miner's Resolve", "gathering",
     "+10% Mining Yield", "MinersResolveProjectId",
     "MinersResolveLSB", 0, 0.10),
    ("lumberjacks_spirit", "Lumberjack's Spirit", "gathering",
     "+10% Logging Yield", "LumberJackSpiritProjectId",
     "LumberJackSpiritLSB", 0, 0.10),
    ("harvesters_blessing", "Harvester's Blessing", "gathering",
     "+10% Harvesting Yield", "FarmersHarvestProjectId",
     "FarmersHarvestLSB", 0, 0.10),
    ("hunters_precision", "Hunter's Precision", "gathering",
     "+10% Skinning Yield", "HuntersBountyProjectId",
     "HuntersBountyLSB", 0, 0.10),
    ("fishermans_fortune", "Fisherman's Fortune", "gathering",
     "+10% Fishing Luck", "FishermansFortuneProjectId",
     "FishermandFortuneLSB", 0, 0.10),
]

MISSION_TEMPLATES = [
    {"id": "tp_armaments_iron_weapons", "title": "Armaments: Forge Iron Weaponry",
     "category": "Crafting/Armaments", "objectiveText": "Deliver 10 Iron Armaments to the Town Project Board",
     "targetCount": 10, "xpReward": 1450, "standingReward": 350, "coinReward": 2500},
    {"id": "tp_armaments_steel_armor", "title": "Armaments: Reinforce Garrison Armor",
     "category": "Crafting/Armaments", "objectiveText": "Deliver 8 Steel Armor Plates to the Town Project Board",
     "targetCount": 8, "xpReward": 2100, "standingReward": 500, "coinReward": 3800},
    {"id": "tp_armaments_arcane_staves", "title": "Armaments: Arcane Defense Stockpile",
     "category": "Crafting/Armaments", "objectiveText": "Deliver 6 Arcane Focuses to the Town Project Board",
     "targetCount": 6, "xpReward": 1850, "standingReward": 425, "coinReward": 3200},
    {"id": "tp_provisioning_travel_rations", "title": "Provisioning: Settlement Travel Rations",
     "category": "Provisioning/Cooking", "objectiveText": "Supply 15 Travel Rations to the Settlement Quartermaster",
     "targetCount": 15, "xpReward": 1200, "standingReward": 300, "coinReward": 2000},
    {"id": "tp_provisioning_hearty_meals", "title": "Provisioning: Garrison Feast Supplies",
     "category": "Provisioning/Cooking", "objectiveText": "Supply 10 Hearty Meals to the Town Hall Kitchen",
     "targetCount": 10, "xpReward": 1750, "standingReward": 400, "coinReward": 3000},
    {"id": "tp_provisioning_healing_potions", "title": "Provisioning: Infused Health Potions",
     "category": "Provisioning/Cooking", "objectiveText": "Deliver 12 Health Potions for the Settlement Infirmary",
     "targetCount": 12, "xpReward": 1950, "standingReward": 450, "coinReward": 3500},
    {"id": "tp_refining_timber_lumber", "title": "Refining: Timber & Lumber Shipment",
     "category": "Refining/Materials", "objectiveText": "Deliver 25 Timber to upgrade settlement fortifications",
     "targetCount": 25, "xpReward": 1350, "standingReward": 325, "coinReward": 2200},
    {"id": "tp_refining_coarse_leather", "title": "Refining: Coarse Leather Bundles",
     "category": "Refining/Materials", "objectiveText": "Deliver 25 Coarse Leather to the Settlement Tannery",
     "targetCount": 25, "xpReward": 1400, "standingReward": 325, "coinReward": 2300},
    {"id": "tp_refining_stone_blocks", "title": "Refining: Masonry Stone Blocks",
     "category": "Refining/Materials", "objectiveText": "Deliver 20 Stone Blocks for Town Hall repairs",
     "targetCount": 20, "xpReward": 1600, "standingReward": 375, "coinReward": 2700},
    {"id": "tp_cull_corrupted_scouts", "title": "Cull: Clear Corrupted Scouts",
     "category": "Exploration/Cull", "objectiveText": "Defeat 12 Corrupted Scouts threatening territory roads",
     "targetCount": 12, "xpReward": 2200, "standingReward": 525, "coinReward": 4000},
    {"id": "tp_cull_wildlife_predators", "title": "Cull: Thin Territory Predators",
     "category": "Exploration/Cull", "objectiveText": "Defeat 10 Wolves or Boars near settlement outskirts",
     "targetCount": 10, "xpReward": 1650, "standingReward": 375, "coinReward": 2800},
    {"id": "tp_explore_supply_caches", "title": "Exploration: Survey Territory Supply Caches",
     "category": "Exploration/Cull", "objectiveText": "Inspect 5 Territory Landmarks and Supply Caches",
     "targetCount": 5, "xpReward": 1900, "standingReward": 450, "coinReward": 3400},
]

def slugify(name: str) -> str:
    return name.lower().replace("'", "").replace(" ", "_")

def main() -> None:
    parser = argparse.ArgumentParser(description="Generate territory-data.json for Soulwarden Phase 4C")
    parser.add_argument("--gamedata", default=os.environ.get("SOULWARDEN_GAMEDATA_DIR", os.path.expanduser("~/.local/share/soulwarden/gamedata")))
    parser.add_argument("--out", default=None)
    args = parser.parse_args()

    gd = Path(args.gamedata)
    out_path = Path(args.out) if args.out else gd / "territory-data.json"

    housing_path = gd / "housing-data.json"
    settlements_map = {}
    if housing_path.exists():
        hdata = json.loads(housing_path.read_text(encoding="utf-8"))
        for p in hdata.get("plots", []):
            tid = int(p["territoryId"])
            settlements_map[tid] = p["settlement"]
    if not settlements_map:
        settlements_map = {
            2: "Brightwood", 4: "Everfall", 5: "Reekwater", 6: "Windsward",
            8: "Ebonscale Reach", 10: "Cutlass Keys", 11: "Mourningdale",
            12: "Monarch's Bluffs", 13: "Weaver's Fen", 14: "Edengrove",
            15: "Restless Shore", 16: "Brimstone Sands", 17: "Nighthaven",
        }
    settlements = [
        {"id": tid, "name": name, "slug": slugify(name)}
        for tid, name in sorted(settlements_map.items())
    ]

    mission_path = gd / "mission-data.json"
    proj_by_id = {}
    proj_by_cat = {}
    if mission_path.exists():
        mdata = json.loads(mission_path.read_text(encoding="utf-8"))
        for p in mdata.get("projects", []):
            proj_by_id[p["id"]] = p
            cat = p.get("cells", {}).get("ProgressionCategory", "")
            if cat:
                proj_by_cat.setdefault(cat, []).append(p)

    stations = []
    for sid, name, stype, pcat in STATION_SPECS:
        matched = proj_by_cat.get(pcat, [])
        stations.append({
            "id": sid,
            "name": name,
            "stationType": stype,
            "projectCategory": pcat,
            "projectIds": [m["id"] for m in matched],
            "minTier": 2,
            "maxTier": 5,
            "defaultTier": 5,
        })

    lifestyle_buffs = []
    for bid, name, cat, desc, pid, eff_id, gs_bonus, pct_bonus in LIFESTYLE_BUFF_SPECS:
        p = proj_by_id.get(pid, {})
        cells = p.get("cells", {})
        dur_min = int(cells.get("LifestyleBuffEffectDuration", "4320"))
        lifestyle_buffs.append({
            "id": bid,
            "name": name,
            "category": cat,
            "description": desc,
            "projectId": pid,
            "projectCrc": int(p.get("crc", 0)),
            "statusEffectId": cells.get("LifestyleBuffEffectId", eff_id),
            "durationSeconds": dur_min * 60,
            "craftingGsBonus": gs_bonus,
            "percentBonus": pct_bonus,
        })

    payload = {
        "format": "soulwarden-territory-v1",
        "counts": {
            "settlements": len(settlements),
            "stations": len(stations),
            "lifestyleBuffs": len(lifestyle_buffs),
            "missionTemplates": len(MISSION_TEMPLATES),
        },
        "settlements": settlements,
        "stations": stations,
        "lifestyleBuffs": lifestyle_buffs,
        "missionTemplates": MISSION_TEMPLATES,
    }

    out_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {out_path} ({out_path.stat().st_size} bytes): {payload['counts']}")

if __name__ == "__main__":
    main()
