import struct
import os
import sys
from PIL import Image

class OnyxTextureDecoder:
    def __init__(self, rom):
        self.rom = rom

    def decode_palette(self, plt_data):
        if not plt_data or plt_data[:4] != b'TTLP':
            return []

        payload_sz = struct.unpack('<I', plt_data[4:8])[0]
        color_count = payload_sz // 2
        colors = []
        for i in range(color_count):
            c = struct.unpack('<H', plt_data[8 + i*2 : 8 + (i+1)*2])[0]
            r = ((c & 0x1F) * 255) // 31
            g = (((c >> 5) & 0x1F) * 255) // 31
            b = (((c >> 10) & 0x1F) * 255) // 31
            colors.append((r, g, b))
        return colors

    def decode_texture(self, txet_path, out_png_path=None):
        txet_data = self.rom.getFileByName(txet_path)
        if not txet_data or txet_data[:4] != b'TXET':
            return None

        # Parse string paths from TXET
        s1_len = struct.unpack('<I', txet_data[4:8])[0]
        texel_path = txet_data[8:8+s1_len].decode('ascii')
        off = 8 + s1_len

        s2_len = struct.unpack('<I', txet_data[off:off+4])[0]
        palette_path = txet_data[off+4:off+4+s2_len].decode('ascii')

        texel_data = self.rom.getFileByName(texel_path)
        palette_data = self.rom.getFileByName(palette_path)

        if not texel_data or not palette_data:
            return None

        return self.decode_raw(texel_data, palette_data, out_png_path)

    def decode_raw(self, texel_data, palette_data, out_png_path=None):
        if not texel_data or texel_data[:4] != b'LXET':
            return None

        palette_rgb = self.decode_palette(palette_data)

        # Parse trailer: fmt (4), w (2), h (2)
        fmt, w, h = struct.unpack('<IHH', texel_data[-8:])
        raw_pixels = texel_data[8:-8]

        img = Image.new('RGBA', (w, h))
        pixels = img.load()

        if fmt == 4: # 8 bpp (256-color indexed)
            for y in range(h):
                for x in range(w):
                    idx = raw_pixels[y * w + x]
                    if idx < len(palette_rgb):
                        rgb = palette_rgb[idx]
                        pixels[x, y] = (rgb[0], rgb[1], rgb[2], 255 if idx != 0 else 0)
                    else:
                        pixels[x, y] = (0, 0, 0, 0)

        elif fmt == 3: # 4 bpp (16-color indexed)
            for y in range(h):
                for x in range(w):
                    byte_idx = (y * w + x) // 2
                    b = raw_pixels[byte_idx]
                    idx = (b & 0x0F) if (x % 2 == 0) else ((b >> 4) & 0x0F)
                    if idx < len(palette_rgb):
                        rgb = palette_rgb[idx]
                        pixels[x, y] = (rgb[0], rgb[1], rgb[2], 255 if idx != 0 else 0)
                    else:
                        pixels[x, y] = (0, 0, 0, 0)

        elif fmt == 1: # A3I5 (3-bit alpha, 5-bit color index)
            for y in range(h):
                for x in range(w):
                    b = raw_pixels[y * w + x]
                    idx = b & 0x1F
                    alpha = ((b >> 5) & 0x07) * 255 // 7
                    if idx < len(palette_rgb):
                        rgb = palette_rgb[idx]
                        pixels[x, y] = (rgb[0], rgb[1], rgb[2], alpha)
                    else:
                        pixels[x, y] = (0, 0, 0, 0)

        elif fmt == 6: # A5I3 (5-bit alpha, 3-bit color index)
            for y in range(h):
                for x in range(w):
                    b = raw_pixels[y * w + x]
                    idx = b & 0x07
                    alpha = ((b >> 3) & 0x1F) * 255 // 31
                    if idx < len(palette_rgb):
                        rgb = palette_rgb[idx]
                        pixels[x, y] = (rgb[0], rgb[1], rgb[2], alpha)
                    else:
                        pixels[x, y] = (0, 0, 0, 0)

        elif fmt == 2: # 2 bpp (4-color indexed)
            for y in range(h):
                for x in range(w):
                    byte_idx = (y * w + x) // 4
                    shift = (x % 4) * 2
                    idx = (raw_pixels[byte_idx] >> shift) & 0x03
                    if idx < len(palette_rgb):
                        rgb = palette_rgb[idx]
                        pixels[x, y] = (rgb[0], rgb[1], rgb[2], 255 if idx != 0 else 0)
                    else:
                        pixels[x, y] = (0, 0, 0, 0)

        if out_png_path:
            os.makedirs(os.path.dirname(out_png_path) if os.path.dirname(out_png_path) else '.', exist_ok=True)
            img.save(out_png_path)

        return img

def main():
    import ndspy.rom
    rom_file = '3247 - Prince of Persia - The Fallen King (USA) (En,Fr,De,Es,It).nds'
    rom = ndspy.rom.NintendoDSRom.fromFile(rom_file)
    decoder = OnyxTextureDecoder(rom)

    test_textures = [
        ('3d/texture/actor/cinematique/cin_z01_01/d_bloc_01', 'extracted/textures/d_bloc_01.png'),
        ('3d/texture/actor/cinematique/se01_z01_01/tex_ac_sand_01', 'extracted/textures/tex_ac_sand_01.png'),
        ('3d/texture/actor/cinematique/se01_z01_01/tex_ac_roche_01', 'extracted/textures/tex_ac_roche_01.png'),
        ('3d/texture/actor/hero/compagnon_sd/comp_goo_01_a', 'extracted/textures/comp_goo_01_a.png')
    ]

    print("=== Extracting Test Textures ===")
    for txet_path, out_png in test_textures:
        res = decoder.decode_texture(txet_path, out_png)
        if res:
            print(f"Decoded: {txet_path} -> {out_png} ({res.size[0]}x{res.size[1]})")

if __name__ == '__main__':
    main()
