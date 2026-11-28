import os
import json
import yaml

os.makedirs('config', exist_ok=True)
os.makedirs('tools', exist_ok=True)
os.makedirs('include/onyx/input', exist_ok=True)
os.makedirs('include/onyx/scene', exist_ok=True)
os.makedirs('include/onyx/physics', exist_ok=True)
os.makedirs('src/entry', exist_ok=True)
os.makedirs('src/input', exist_ok=True)
os.makedirs('src/scene', exist_ok=True)
os.makedirs('asm/arm9', exist_ok=True)
os.makedirs('asm/overlays', exist_ok=True)
os.makedirs('build', exist_ok=True)
os.makedirs('hybrid_pc', exist_ok=True)

# 1. objdiff.json
objdiff_cfg = {
    "min_version": "2.0.0",
    "custom_make": "python tools/build.py",
    "build_base": True,
    "build_target": False,
    "watch_patterns": [
        "src/**/*.cpp",
        "src/**/*.c",
        "include/**/*.h",
        "include/**/*.hpp"
    ],
    "units": [
        {
            "name": "arm9/entry",
            "target_path": "build/target/arm9/entry.o",
            "base_path": "build/base/arm9/entry.o"
        },
        {
            "name": "arm9/input/device",
            "target_path": "build/target/arm9/input/device.o",
            "base_path": "build/base/arm9/input/device.o"
        }
    ]
}

with open('objdiff.json', 'w') as f:
    json.dump(objdiff_cfg, f, indent=2)
print("Created objdiff.json")

# 2. config/arm9_split.yaml
split_cfg = {
    "name": "pop_tfk_arm9",
    "base_address": "0x02000000",
    "target_path": "extracted/bin/arm9.bin",
    "sections": [
        {
            "name": ".init",
            "start": "0x02000000",
            "end": "0x02000B00",
            "type": "code",
            "subsections": [
                {"addr": "0x02000000", "size": "0x0850", "name": "crt0_header", "status": "asm"},
                {"addr": "0x02000850", "size": "0x02B0", "name": "entry", "status": "wip", "src": "src/entry/entry.c"}
            ]
        },
        {
            "name": ".text",
            "start": "0x02000B00",
            "end": "0x02119900",
            "type": "code",
            "subsections": [
                {"addr": "0x02000B00", "size": "0x000F0", "name": "nitro_init", "status": "sdk"},
                {"addr": "0x0210D244", "size": "0x00060", "name": "mouse_nitro_rtti", "status": "wip", "src": "src/input/device.cpp"},
                {"addr": "0x02000BF0", "size": "0x118D10", "name": "onyx_engine_text", "status": "asm"}
            ]
        },
        {
            "name": ".rodata",
            "start": "0x02119900",
            "end": "0x02130000",
            "type": "data",
            "subsections": [
                {"addr": "0x021297E0", "size": "0x0100", "name": "input_rtti_strings", "status": "data"},
                {"addr": "0x02129DC4", "size": "0x0200", "name": "scene_rtti_strings", "status": "data"}
            ]
        },
        {
            "name": ".data",
            "start": "0x02130000",
            "end": "0x02139818",
            "type": "data"
        },
        {
            "name": ".bss",
            "start": "0x02139818",
            "end": "0x02148BC0",
            "type": "bss"
        }
    ]
}

with open('config/arm9_split.yaml', 'w') as f:
    yaml.dump(split_cfg, f, sort_keys=False)
print("Created config/arm9_split.yaml")

# Move symbols map to config/
if os.path.exists('extracted/symbols.txt'):
    import shutil
    shutil.copy('extracted/symbols.txt', 'config/symbols.txt')
    print("Copied symbols to config/symbols.txt")
