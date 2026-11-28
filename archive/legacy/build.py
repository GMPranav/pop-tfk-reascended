import os
import sys
import subprocess
import shutil

def main():
    print("=== POP: The Fallen King Build Harness ===")

    # Ensure build directories exist
    os.makedirs("build/target/arm9", exist_ok=True)
    os.makedirs("build/target/arm9/input", exist_ok=True)

    # Check for compiler
    cw_compiler = os.environ.get("MWCCEARM", "tools/mwccearm.exe")
    has_cw = os.path.exists(cw_compiler)
    clang = shutil.which("clang")

    print(f"Compiler configuration: CodeWarrior={has_cw} ({cw_compiler}), Clang={clang is not None}")

    # Build entry unit if present
    entry_src = "src/entry/entry.c"
    entry_out = "build/target/arm9/entry.o"
    if os.path.exists(entry_src):
        if has_cw:
            cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", entry_src, "-o", entry_out]
            res = subprocess.run(cmd)
        elif clang:
            cmd = [
                clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                "-mthumb", "-c", "-O2", "-Iinclude", entry_src, "-o", entry_out
            ]
            res = subprocess.run(cmd)
            print(f"Compiled {entry_src} -> {entry_out} (Clang ARMv5TE)")

    # Build input unit if present
    input_src = "src/input/device.cpp"
    input_out = "build/target/arm9/input/device.o"
    if os.path.exists(input_src):
        if has_cw:
            cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", input_src, "-o", input_out]
            res = subprocess.run(cmd)
        elif clang:
            cmd = [
                clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                "-c", "-O2", "-Iinclude", input_src, "-o", input_out
            ]
            res = subprocess.run(cmd)
            print(f"Compiled {input_src} -> {input_out} (Clang ARMv5TE)")

    # Build actor units if present
    os.makedirs("build/target/arm9/actor", exist_ok=True)
    actor_units = [
        ("src/actor/prince.cpp", "build/target/arm9/actor/prince.o"),
        ("src/actor/template.cpp", "build/target/arm9/actor/template.o"),
        ("src/actor/enemy.cpp", "build/target/arm9/actor/enemy.o"),
        ("src/actor/boss_warrior_king.cpp", "build/target/arm9/actor/boss_warrior_king.o")
    ]
    for src, out in actor_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build scene manager unit if present
    os.makedirs("build/target/arm9/scene", exist_ok=True)
    scene_units = [
        ("src/scene/scene_manager.cpp", "build/target/arm9/scene/scene_manager.o"),
        ("src/scene/scene3d.cpp", "build/target/arm9/scene/scene3d.o"),
        ("src/scene/physics_integration.cpp", "build/target/arm9/scene/physics_integration.o"),
        ("src/scene/level.cpp", "build/target/arm9/scene/level.o")
    ]
    for src, out in scene_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build UI and Profile units if present
    os.makedirs("build/target/arm9/ui", exist_ok=True)
    ui_units = [
        ("src/ui/profile_manager.cpp", "build/target/arm9/ui/profile_manager.o"),
        ("src/ui/menu_principal.cpp", "build/target/arm9/ui/menu_principal.o"),
        ("src/ui/world_map.cpp", "build/target/arm9/ui/world_map.o")
    ]
    for src, out in ui_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build Audio units if present
    os.makedirs("build/target/arm9/audio", exist_ok=True)
    audio_units = [
        ("src/audio/audio_engine.cpp", "build/target/arm9/audio/audio_engine.o"),
        ("src/audio/pc_audio_backend.cpp", "build/target/arm9/audio/pc_audio_backend.o")
    ]
    for src, out in audio_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build Core units if present (Localization & VRAMResourceManager)
    os.makedirs("build/target/arm9/core", exist_ok=True)
    core_units = [
        ("src/core/loc_manager.cpp", "build/target/arm9/core/loc_manager.o"),
        ("src/core/vram_manager.cpp", "build/target/arm9/core/vram_manager.o")
    ]
    for src, out in core_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build Collision and Animation units if present
    os.makedirs("build/target/arm9/collision", exist_ok=True)
    os.makedirs("build/target/arm9/animation", exist_ok=True)
    engine_extra_units = [
        ("src/collision/partition.cpp", "build/target/arm9/collision/partition.o"),
        ("src/animation/events_handler.cpp", "build/target/arm9/animation/events_handler.o")
    ]
    for src, out in engine_extra_units:
        if os.path.exists(src):
            if has_cw:
                cmd = [cw_compiler, "-c", "-O4,p", "-inline", "on", src, "-o", out]
                res = subprocess.run(cmd)
            elif clang:
                cmd = [
                    clang, "-target", "armv5te-none-eabi", "-mcpu=arm946e-s",
                    "-c", "-O2", "-Iinclude", src, "-o", out
                ]
                res = subprocess.run(cmd)
                print(f"Compiled {src} -> {out} (Clang ARMv5TE)")

    # Build Overlays if present
    os.makedirs("build/target/overlays", exist_ok=True)
    overlay_map = [
        ("build/target/arm9/ui/world_map.o", "build/target/overlays/overlay_0001_zal_worldmap.o"),
        ("build/target/arm9/actor/boss_warrior_king.o", "build/target/overlays/overlay_0003_boss_battles.o")
    ]
    for src_o, dest_o in overlay_map:
        if os.path.exists(src_o):
            shutil.copyfile(src_o, dest_o)

    print("Build complete. Ready for objdiff.")
    return 0

if __name__ == '__main__':
    sys.exit(main())
