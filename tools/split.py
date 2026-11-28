import os
import yaml
import struct

def split_binary():
    with open('config/arm9_split.yaml', 'r') as f:
        cfg = yaml.safe_load(f)

    target_path = cfg['target_path']
    base_addr = int(cfg['base_address'], 16)

    with open(target_path, 'rb') as f:
        data = f.read()

    os.makedirs('asm/arm9', exist_ok=True)
    os.makedirs('build/base/arm9', exist_ok=True)
    os.makedirs('build/base/arm9/input', exist_ok=True)

    print(f"Splitting {target_path} (size: {len(data)} bytes)...")

    for sec in cfg['sections']:
        sec_name = sec['name']
        subsections = sec.get('subsections', [])
        for sub in subsections:
            name = sub['name']
            addr = int(sub['addr'], 16)
            size = int(sub['size'], 16)
            off = addr - base_addr

            if off < 0 or off + size > len(data):
                print(f"Warning: subsection {name} (0x{addr:X}, sz 0x{size:X}) out of bounds")
                continue

            chunk = data[off:off+size]
            
            # Save raw binary slice for baseline comparison
            base_bin_path = f"build/base/arm9/{name}.bin"
            os.makedirs(os.path.dirname(base_bin_path), exist_ok=True)
            with open(base_bin_path, 'wb') as f:
                f.write(chunk)

            # Generate assembly stub
            asm_path = f"asm/arm9/{name}.s"
            with open(asm_path, 'w') as f:
                f.write(f"// Auto-generated slice: {name}\n")
                f.write(f"// Address: 0x{addr:08X}, Size: 0x{size:X}\n")
                f.write(f".section {sec_name}, \"ax\"\n")
                f.write(f".global {name}\n")
                f.write(f"{name}:\n")
                f.write(f"    .incbin \"build/base/arm9/{name}.bin\"\n")

            print(f"  [0x{addr:08X} - 0x{addr+size:08X}] {name:20s} -> {asm_path} ({size} bytes)")

    print("Splitting complete!")

def split_overlays():
    if not os.path.exists('config/overlays_split.yaml'):
        return

    with open('config/overlays_split.yaml', 'r') as f:
        cfg = yaml.safe_load(f)

    target_dir = cfg['target_dir']
    base_addr = int(cfg['base_address'], 16)
    os.makedirs('asm/overlays', exist_ok=True)
    os.makedirs('build/base/overlays', exist_ok=True)

    print("Splitting Overlays 0 to 3...")
    for ovl in cfg['overlays']:
        name = ovl['name']
        filename = ovl['file']
        path = os.path.join(target_dir, filename)
        if not os.path.exists(path):
            continue

        with open(path, 'rb') as f:
            data = f.read()

        base_bin_path = f"build/base/overlays/{name}.bin"
        with open(base_bin_path, 'wb') as f:
            f.write(data)

        asm_path = f"asm/overlays/{name}.s"
        with open(asm_path, 'w') as f:
            f.write(f"// Auto-generated overlay slice: {name}\n")
            f.write(f"// Base address: 0x{base_addr:08X}, Size: {len(data)} bytes\n")
            f.write(f".section .ovl_{ovl['id']}, \"ax\"\n")
            f.write(f".global {name}\n")
            f.write(f"{name}:\n")
            f.write(f"    .incbin \"build/base/overlays/{name}.bin\"\n")

        print(f"  [0x{base_addr:08X}] {name:30s} -> {asm_path} ({len(data)} bytes)")

if __name__ == '__main__':
    split_binary()
    split_overlays()

