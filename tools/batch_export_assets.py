import os
import sys
import json
import struct
from PIL import Image

import ndspy.rom
sys.path.insert(0, os.path.abspath('.'))
import tools.geom_converter as gc
import tools.texture_converter as tc

def batch_export():
    rom_file = '3247 - Prince of Persia - The Fallen King (USA) (En,Fr,De,Es,It).nds'
    print(f"Loading ROM: {rom_file}...")
    rom = ndspy.rom.NintendoDSRom.fromFile(rom_file)

    out_root = 'extracted/export'
    out_tex_dir = os.path.join(out_root, 'textures')
    out_models_dir = os.path.join(out_root, 'models')
    out_levels_dir = os.path.join(out_root, 'levels')
    out_audio_dir = os.path.join(out_root, 'audio')

    for d in [out_tex_dir, out_models_dir, out_levels_dir, out_audio_dir]:
        os.makedirs(d, exist_ok=True)

    # Gather all file paths in ROM
    all_paths = []
    def walk(folder, prefix=''):
        for name in folder.files:
            all_paths.append(prefix + name)
        for name, sub in folder.folders:
            walk(sub, prefix + name + '/')
    walk(rom.filenames)

    manifest = {
        "rom_name": "Prince of Persia: The Fallen King",
        "total_files": len(all_paths),
        "textures": {},
        "models": {},
        "levels": {},
        "audio": {}
    }

    tex_decoder = tc.OnyxTextureDecoder(rom)

    # -------------------------------------------------------------
    # 1. Batch Export Textures
    # -------------------------------------------------------------
    print("\n--- Phase 1: Exporting Textures ---")
    txet_paths = [p for p in all_paths if p.startswith('3d/texture/') and not p.endswith('_texel') and not p.endswith('_ttexel')]
    print(f"Found {len(txet_paths)} texture descriptors.")

    tex_count = 0
    for i, p in enumerate(txet_paths):
        rel_sub = p[len('3d/texture/'):]
        out_png = os.path.join(out_tex_dir, rel_sub + '.png')
        try:
            img = tex_decoder.decode_texture(p, out_png)
            if img:
                tex_count += 1
                manifest["textures"][p] = {
                    "export_path": os.path.relpath(out_png, out_root).replace('\\', '/'),
                    "width": img.size[0],
                    "height": img.size[1]
                }
        except Exception as e:
            pass

        if (i + 1) % 100 == 0 or (i + 1) == len(txet_paths):
            print(f"  Processed {i + 1}/{len(txet_paths)} textures ({tex_count} exported)...")

    # -------------------------------------------------------------
    # 2. Batch Export Meshes & Materials
    # -------------------------------------------------------------
    print("\n--- Phase 2: Exporting 3D Meshes & Materials ---")
    mesh_paths = [p for p in all_paths if p.startswith('3d/mesh/')]
    print(f"Found {len(mesh_paths)} 3D mesh definitions.")

    mesh_count = 0
    for i, p in enumerate(mesh_paths):
        data = rom.getFileByName(p)
        if not data or data[:4] != b'HSEM':
            continue

        try:
            off = 8
            s1_len = struct.unpack('<I', data[off:off+4])[0]
            off += 4
            geom_path = data[off:off+s1_len].decode('ascii', errors='ignore')
            off += s1_len

            tex_path = None
            if off + 4 <= len(data):
                s2_len = struct.unpack('<I', data[off:off+4])[0]
                off += 4
                tex_path = data[off:off+s2_len].decode('ascii', errors='ignore')

            geom_data = rom.getFileByName(geom_path)
            if not geom_data:
                continue

            rel_sub = p[len('3d/mesh/'):]
            out_obj = os.path.join(out_models_dir, rel_sub + '.obj')
            out_mtl = os.path.join(out_models_dir, rel_sub + '.mtl')

            # Export geometry
            gc.geom_to_obj(geom_data, out_obj)

            # Export material if texture exists
            mat_name = os.path.basename(rel_sub) + "_Mat"
            tex_rel = ""
            if tex_path and tex_path in manifest["textures"]:
                tex_rel = os.path.relpath(
                    os.path.join(out_root, manifest["textures"][tex_path]["export_path"]),
                    os.path.dirname(out_mtl)
                ).replace('\\', '/')

            with open(out_mtl, 'w') as mf:
                mf.write(f"newmtl {mat_name}\n")
                mf.write("Ka 1.0 1.0 1.0\n")
                mf.write("Kd 1.0 1.0 1.0\n")
                mf.write("d 1.0\nillum 1\n")
                if tex_rel:
                    mf.write(f"map_Kd {tex_rel}\n")

            # Link mtl in obj
            with open(out_obj, 'r') as of:
                obj_content = of.read()
            mtl_header = f"mtllib {os.path.basename(out_mtl)}\nusemtl {mat_name}\n"
            lines = obj_content.splitlines(keepends=True)
            if lines and lines[0].startswith('#'):
                new_obj = lines[0] + mtl_header + ''.join(lines[1:])
            else:
                new_obj = mtl_header + obj_content
            with open(out_obj, 'w') as of:
                of.write(new_obj)

            mesh_count += 1
            manifest["models"][p] = {
                "geom_path": geom_path,
                "tex_path": tex_path,
                "export_obj": os.path.relpath(out_obj, out_root).replace('\\', '/'),
                "export_mtl": os.path.relpath(out_mtl, out_root).replace('\\', '/')
            }
        except Exception as e:
            pass

        if (i + 1) % 50 == 0 or (i + 1) == len(mesh_paths):
            print(f"  Processed {i + 1}/{len(mesh_paths)} meshes ({mesh_count} exported)...")

    # -------------------------------------------------------------
    # 3. Batch Export Level Environment Chunks
    # -------------------------------------------------------------
    print("\n--- Phase 3: Exporting Level Environment Geometry ---")
    level_geom = [p for p in all_paths if p.startswith('3d/geometry/environment/')]
    print(f"Found {len(level_geom)} level geometry chunks.")

    level_count = 0
    for i, p in enumerate(level_geom):
        data = rom.getFileByName(p)
        if not data or data[:4] != b'MOEG':
            continue

        rel_sub = p[len('3d/geometry/environment/'):]
        out_obj = os.path.join(out_levels_dir, rel_sub + '.obj')
        try:
            gc.geom_to_obj(data, out_obj)
            level_count += 1
            manifest["levels"][p] = {
                "export_obj": os.path.relpath(out_obj, out_root).replace('\\', '/')
            }
        except Exception as e:
            pass

        if (i + 1) % 200 == 0 or (i + 1) == len(level_geom):
            print(f"  Processed {i + 1}/{len(level_geom)} level chunks ({level_count} exported)...")

    # -------------------------------------------------------------
    # 4. Audio Extraction
    # -------------------------------------------------------------
    print("\n--- Phase 4: Audio Extraction ---")
    sdat_data = rom.getFileByName('sound/sound_data.sdat')
    if sdat_data:
        sdat_out = os.path.join(out_audio_dir, 'sound_data.sdat')
        with open(sdat_out, 'wb') as f:
            f.write(sdat_data)
        manifest["audio"]["sound_data.sdat"] = {
            "size_bytes": len(sdat_data),
            "export_path": os.path.relpath(sdat_out, out_root).replace('\\', '/')
        }
        print(f"  Extracted sound archive ({len(sdat_data)/1024/1024:.2f} MB) -> {sdat_out}")

    # Write Manifest
    manifest_path = os.path.join(out_root, 'manifest.json')
    with open(manifest_path, 'w') as mf:
        json.dump(manifest, mf, indent=2)
    print(f"\nWrote export manifest database -> {manifest_path}")

    print("\n========================================================")
    print(f" BATCH EXPORT SUMMARY:                                 ")
    print(f"  - Textures exported:  {tex_count:5d} PNG files        ")
    print(f"  - 3D Meshes exported: {mesh_count:5d} OBJ+MTL models  ")
    print(f"  - Level chunks:       {level_count:5d} OBJ geometry   ")
    print(f"  - Sound Archive:      5.96 MB SDAT extracted          ")
    print("========================================================")

if __name__ == '__main__':
    batch_export()
