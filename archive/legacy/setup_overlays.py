import os
import yaml

overlays_cfg = {
    "target_dir": "extracted/overlays",
    "base_address": "0x02148BC0",
    "overlays": [
        {
            "id": 0,
            "name": "overlay_0000_gameplay_core",
            "file": "overlay_0000.bin",
            "size": 279136,
            "description": "Core combat entities, ingredients, and templates"
        },
        {
            "id": 1,
            "name": "overlay_0001_zal_worldmap",
            "file": "overlay_0001.bin",
            "size": 59168,
            "description": "Zal magic companion, world map navigation, and dialogue"
        },
        {
            "id": 2,
            "name": "overlay_0002_menus_profiles",
            "file": "overlay_0002.bin",
            "size": 54528,
            "description": "Main menu, profile selection, and level select UI"
        },
        {
            "id": 3,
            "name": "overlay_0003_boss_battles",
            "file": "overlay_0003.bin",
            "size": 162816,
            "description": "Boss fight mechanics, AI states, and boss arenas"
        }
    ]
}

with open('config/overlays_split.yaml', 'w') as f:
    yaml.dump(overlays_cfg, f, sort_keys=False)
print("Created config/overlays_split.yaml")
