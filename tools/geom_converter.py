import struct
import sys
import os

# Nintendo DS G3 Display List Commands
G3_MTX_MODE       = 0x10
G3_MTX_PUSH       = 0x11
G3_MTX_POP        = 0x12
G3_MTX_STORE      = 0x13
G3_MTX_RESTORE    = 0x14
G3_MTX_IDENTITY   = 0x15
G3_MTX_LOAD_4x4   = 0x16
G3_MTX_LOAD_4x3   = 0x17
G3_MTX_MULT_4x4   = 0x18
G3_MTX_MULT_4x3   = 0x19
G3_MTX_MULT_3x3   = 0x1A
G3_MTX_SCALE      = 0x1B
G3_MTX_TRANS      = 0x1C
G3_COLOR          = 0x20
G3_NORMAL         = 0x21
G3_TEXCOORD       = 0x22
G3_VTX_16         = 0x23
G3_VTX_10         = 0x24
G3_VTX_XY         = 0x25
G3_VTX_XZ         = 0x26
G3_VTX_YZ         = 0x27
G3_VTX_DIFF       = 0x28
G3_POLYGON_ATTR   = 0x29
G3_TEXIMAGE_PARAM = 0x2A
G3_PLTT_BASE      = 0x2B
G3_BEGIN_VTXS     = 0x40
G3_END_VTXS       = 0x41

CMD_PARAMS = {
    G3_MTX_MODE: 1,
    G3_MTX_PUSH: 0,
    G3_MTX_POP: 1,
    G3_MTX_STORE: 1,
    G3_MTX_RESTORE: 1,
    G3_MTX_IDENTITY: 0,
    G3_MTX_LOAD_4x4: 16,
    G3_MTX_LOAD_4x3: 12,
    G3_MTX_MULT_4x4: 16,
    G3_MTX_MULT_4x3: 12,
    G3_MTX_MULT_3x3: 9,
    G3_MTX_SCALE: 3,
    G3_MTX_TRANS: 3,
    G3_COLOR: 1,
    G3_NORMAL: 1,
    G3_TEXCOORD: 1,
    G3_VTX_16: 2,
    G3_VTX_10: 1,
    G3_VTX_XY: 1,
    G3_VTX_XZ: 1,
    G3_VTX_YZ: 1,
    G3_VTX_DIFF: 1,
    G3_POLYGON_ATTR: 1,
    G3_TEXIMAGE_PARAM: 1,
    G3_PLTT_BASE: 1,
    G3_BEGIN_VTXS: 1,
    G3_END_VTXS: 0,
}

def unpack_s16(val):
    val = val & 0xFFFF
    return val - 0x10000 if val & 0x8000 else val

def sign_extend_10(val):
    val = val & 0x3FF
    return val - 0x400 if val & 0x200 else val

def parse_display_list(data_words):
    vertices = []
    texcoords = []
    normals = []
    faces = []

    cur_primitive = None
    cur_vtx = [0.0, 0.0, 0.0]
    cur_uv = [0.0, 0.0]
    cur_normal = [0.0, 1.0, 0.0]
    primitive_verts = []

    def emit_vertex():
        nonlocal primitive_verts
        vertices.append(list(cur_vtx))
        texcoords.append(list(cur_uv))
        normals.append(list(cur_normal))
        v_idx = len(vertices)
        primitive_verts.append(v_idx)

        # Assemble triangles based on primitive mode
        if cur_primitive == 0:  # Triangles
            if len(primitive_verts) == 3:
                faces.append((primitive_verts[0], primitive_verts[1], primitive_verts[2]))
                primitive_verts = []
        elif cur_primitive == 1:  # Quads
            if len(primitive_verts) == 4:
                faces.append((primitive_verts[0], primitive_verts[1], primitive_verts[2]))
                faces.append((primitive_verts[0], primitive_verts[2], primitive_verts[3]))
                primitive_verts = []
        elif cur_primitive == 2:  # Triangle Strip
            if len(primitive_verts) >= 3:
                n = len(primitive_verts)
                if n % 2 != 0:
                    faces.append((primitive_verts[n-3], primitive_verts[n-2], primitive_verts[n-1]))
                else:
                    faces.append((primitive_verts[n-2], primitive_verts[n-3], primitive_verts[n-1]))
        elif cur_primitive == 3:  # Quad Strip
            if len(primitive_verts) >= 4 and (len(primitive_verts) % 2 == 0):
                n = len(primitive_verts)
                faces.append((primitive_verts[n-4], primitive_verts[n-3], primitive_verts[n-1]))
                faces.append((primitive_verts[n-4], primitive_verts[n-1], primitive_verts[n-2]))

    idx = 0
    while idx < len(data_words):
        cmd_word = data_words[idx]
        idx += 1

        opcodes = [
            cmd_word & 0xFF,
            (cmd_word >> 8) & 0xFF,
            (cmd_word >> 16) & 0xFF,
            (cmd_word >> 24) & 0xFF
        ]

        for op in opcodes:
            if op == 0:
                continue

            param_count = CMD_PARAMS.get(op, 0)
            params = data_words[idx:idx + param_count]
            idx += param_count

            if op == G3_BEGIN_VTXS:
                cur_primitive = params[0] & 0x3
                primitive_verts = []
            elif op == G3_END_VTXS:
                cur_primitive = None
                primitive_verts = []
            elif op == G3_TEXCOORD:
                raw = params[0]
                u = unpack_s16(raw & 0xFFFF) / 16.0
                v = unpack_s16((raw >> 16) & 0xFFFF) / 16.0
                cur_uv = [u, v]
            elif op == G3_NORMAL:
                raw = params[0]
                nx = sign_extend_10(raw & 0x3FF) / 512.0
                ny = sign_extend_10((raw >> 10) & 0x3FF) / 512.0
                nz = sign_extend_10((raw >> 20) & 0x3FF) / 512.0
                cur_normal = [nx, ny, nz]
            elif op == G3_VTX_16:
                # Two words: X, Y packed in first; Z in second (19.12 fixed point)
                x = unpack_s16(params[0] & 0xFFFF) / 4096.0
                y = unpack_s16((params[0] >> 16) & 0xFFFF) / 4096.0
                z = unpack_s16(params[1] & 0xFFFF) / 4096.0
                cur_vtx = [x, y, z]
                emit_vertex()
            elif op == G3_VTX_10:
                # One word: X, Y, Z packed 10-bit signed (format 1.3.6)
                raw = params[0]
                x = sign_extend_10(raw & 0x3FF) / 64.0
                y = sign_extend_10((raw >> 10) & 0x3FF) / 64.0
                z = sign_extend_10((raw >> 20) & 0x3FF) / 64.0
                cur_vtx = [x, y, z]
                emit_vertex()
            elif op == G3_VTX_XY:
                # One word: X, Y updated; Z keeps previous value
                raw = params[0]
                x = unpack_s16(raw & 0xFFFF) / 4096.0
                y = unpack_s16((raw >> 16) & 0xFFFF) / 4096.0
                cur_vtx = [x, y, cur_vtx[2]]
                emit_vertex()
            elif op == G3_VTX_XZ:
                # One word: X, Z updated; Y keeps previous value
                raw = params[0]
                x = unpack_s16(raw & 0xFFFF) / 4096.0
                z = unpack_s16((raw >> 16) & 0xFFFF) / 4096.0
                cur_vtx = [x, cur_vtx[1], z]
                emit_vertex()
            elif op == G3_VTX_YZ:
                # One word: Y, Z updated; X keeps previous value
                raw = params[0]
                y = unpack_s16(raw & 0xFFFF) / 4096.0
                z = unpack_s16((raw >> 16) & 0xFFFF) / 4096.0
                cur_vtx = [cur_vtx[0], y, z]
                emit_vertex()
            elif op == G3_VTX_DIFF:
                # One word: vector offset added to previous vertex (format 1.0.9)
                raw = params[0]
                dx = sign_extend_10(raw & 0x3FF) / 512.0
                dy = sign_extend_10((raw >> 10) & 0x3FF) / 512.0
                dz = sign_extend_10((raw >> 20) & 0x3FF) / 512.0
                cur_vtx = [cur_vtx[0] + dx, cur_vtx[1] + dy, cur_vtx[2] + dz]
                emit_vertex()

    return vertices, texcoords, normals, faces

def geom_to_obj(geom_data, obj_path):
    if len(geom_data) < 8 or geom_data[:4] != b'MOEG':
        raise ValueError("Not a valid GEOM file")

    words = [struct.unpack('<I', geom_data[i:i+4])[0] for i in range(8, len(geom_data), 4)]
    verts, uvs, normals, faces = parse_display_list(words)

    os.makedirs(os.path.dirname(obj_path) if os.path.dirname(obj_path) else '.', exist_ok=True)
    with open(obj_path, 'w') as f:
        f.write("# Prince of Persia: The Fallen King Extracted Model\n")
        for v in verts:
            f.write(f"v {v[0]:.6f} {v[1]:.6f} {v[2]:.6f}\n")
        for uv in uvs:
            f.write(f"vt {uv[0]:.6f} {uv[1]:.6f}\n")
        for n in normals:
            f.write(f"vn {n[0]:.4f} {n[1]:.4f} {n[2]:.4f}\n")
        for face in faces:
            f.write(f"f {face[0]}/{face[0]}/{face[0]} {face[1]}/{face[1]}/{face[1]} {face[2]}/{face[2]}/{face[2]}\n")

    print(f"Exported {obj_path}: {len(verts)} vertices, {len(faces)} triangles")

if __name__ == '__main__':
    import ndspy.rom
    rom = ndspy.rom.NintendoDSRom.fromFile('3247 - Prince of Persia - The Fallen King (USA) (En,Fr,De,Es,It).nds')
    sample_path = '3d/geometry/actor/compagnon/ac_m_compagnon_goo_0'
    data = rom.getFileByName(sample_path)
    geom_to_obj(data, 'extracted/models/companion_goo.obj')
