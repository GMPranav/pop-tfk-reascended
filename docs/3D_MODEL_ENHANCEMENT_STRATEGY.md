# 3D Model Enhancement Strategy & Analysis
**Prince of Persia: The Fallen King (Nintendo DS) - PC Port**  
*Document Date: November 2026*

---

## 1. Executive Summary

While the PC port of *Prince of Persia: The Fallen King* (TFK) has achieved major visual milestones-such as HD texture upscaling (Real-ESRGAN / bilateral filtering in `tex.hd`), high-resolution rendering (2x–4x framebuffer in `glr.c`), screen-space ambient occlusion (SSAO), directional sun shadows, and FXAA-the underlying **3D geometry** remains the original 2008 Nintendo DS low-polygon assets.

Because textures and rendering resolution are now crisp and clean, the low-polygon silhouettes (e.g., octagonal columns, angular rock formations, sharp-edged character limbs) are the primary visual bottleneck.

This document outlines the findings from reverse-engineering the game's 3D asset architecture and graphics pipeline, and details four complementary strategies to enhance the 3D models.

---

## 2. Current 3D Asset & Engine Architecture

### 2.1 File Formats and Catalog
The original ROM assets in `extract/files/3d/` (and runtime virtual game card in `game/data/files/3d/`) are organized into specialized subdirectories:

| Format / Magic | Extension / Path | Count | Description |
| :--- | :--- | :--- | :--- |
| **`MOEG`** (`GEOM`) | `3d/geometry/` | **2,483** | Nintendo DS G3 Display Lists (`G3_BEGIN_VTXS`, `G3_VTX_16/10/DIFF`, `G3_TEXCOORD`, `G3_NORMAL`). Includes 2,350 level geometry chunks and 133 props/weapons. |
| **`HSEM`** (`MESH`) | `3d/mesh/` | **324** | Model material containers. Maps sub-mesh geometry (`MOEG`) to texture files (`TXET`), diffuse tint, and polygon attributes. |
| **`HSMS`** (`SMSH`) | `3d/animation/` | **~25** | Skinned dynamic character meshes (Prince, Zal companion, Golem, Sgooleton, Vautour, Evil Fighter, levers). |
| **`SNAM`** (`MANS`) | `3d/animation/` | **330** | Skeletal animation keyframe tracks for dynamic actors. |
| **`D3OG`** (`GO3D`) | `3d/template/` | **201** | Game Object 3D templates binding logic, meshes, collisions, and particle effects. |
| **`TXET`** | `3d/texture/` | **1,500** | Texture descriptors referencing texel palettes (`_texel`, `_ttexel`). |

### 2.2 Tooling Already Present in the Repository
* **`tools/geom_converter.py`**: Disassembles raw DS G3 Display Lists (`MOEG`) and exports standard Wavefront `.obj` files with vertices, UVs, and normals.
* **`tools/batch_export_assets.py`**: Batch exports all 315 standalone meshes and 2,350 level chunks into `.obj` + `.mtl` formats in `extracted/export/models/` and `extracted/export/levels/`.
* **`pc/romfs.c`**: Rebuilds the virtual game card FAT table from loose files in `game/data/` at startup. Any modified file placed in `game/data/` is loaded immediately by the engine without repacking the `.nds` ROM.

### 2.3 The PC Rendering Pipeline
1. **Command Submission**: Lifted ARM9 code writes DS geometry commands to FIFO `0x04000400` / ports `0x04000440+`, processed by `pc_gx_write()` in `pc/gx.c`.
2. **Normal Reconstruction**: The original game geometry lacked vertex normals (it used baked vertex colors). `gx.c: gl_normals()` dynamically reconstructs view-space face normals and computes area-weighted vertex normals, preserving creases beyond a ~50° angle threshold.
3. **GPU Rasterizer**: `pc/glr.c` uses OpenGL 3.3 to render batches (`GlrBatch`) with perspective-correct interpolation, HD textures, Blinn-Phong specularity (`GlMat`), sun shadow mapping, and SSAO.

### 2.4 Decoupling of Collision and Rendering
* Collision detection is handled by **Box2D 2.0.1** (`third_party/box2d_201`) and scene trigger graphs (`scenemanager/`), completely separate from visual display lists.
* **Key finding**: Visual geometry can be subdivided, smoothed, or completely remodeled without breaking platforming hitboxes, jump arcs, or speedrun routes.

---

## 3. Four Strategies to Enhance 3D Models

```
                      3D Model Enhancement Strategies
                                    │
    ┌───────────────────────────────┼───────────────────────────────┐
    ▼                               ▼                               ▼
[Strategy 1: Runtime GPU]    [Strategy 2: Shading Illusion]   [Strategy 3: Asset Replacement]
• PN-Triangles / Curvature   • Tangent-space Normal Mapping   • OBJ -> GEOM recompilation
• Hardware Tessellation      • Parallax Occlusion (POM)       • High-poly mesh overrides
• Automatic for all chunks   • Micro-surface depth            • Manual / AI sculpts
```

---

### Strategy 1: Non-Invasive Runtime GPU Smoothing (Curved PN-Triangles)

* **Concept**: Subdivide triangles into curved surface patches dynamically on the GPU at draw time using **Point-Normal (PN) Triangles** (Vlachos et al.) via OpenGL Tessellation shaders or compute pre-passes.
* **Implementation in TFK**:
  * Utilize the existing vertex normals calculated by `gx.c: gl_normals()`.
  * Each triangle's 3 vertices and 3 normals define a cubic Bézier curved patch.
  * The GPU hardware tessellator tessellates the patch into higher-density smooth geometry.
  * Hard edges are protected by checking if adjacent face normals exceed the crease threshold (~50°), keeping architectural boxes and flat walls sharp.
* **Advantages**:
  * **Zero asset modification**: Automatically smooths all 2,350 level chunks, architectural arches, boulders, and props.
  * Preserves original UV coordinates and skeletal rigging without distortion.
* **Trade-offs**:
  * Requires extending the OpenGL context from 3.3 to 4.0 (for hardware tessellation) or using a geometry/compute pre-pass.

---

### Strategy 2: Surface Micro-Geometry via Tangent-Space Normal & Parallax Mapping

* **Concept**: Rather than physically altering vertex counts, simulate fine geometric relief (brick grout, wood grain, stone fissures, carved reliefs) using normal maps and Parallax Occlusion Mapping (POM).
* **Implementation in TFK**:
  1. **Map Generation**: Derive normal maps and height/roughness maps from the existing 4x HD textures in `data/textures_hd/tex.hd` (using AI normal estimators or Sobel edge gradient filters).
  2. **Tangent Calculation**: Compute vertex tangents ($T, B, N$) in `gx.c` or analytically via screen-space UV derivatives (`dFdx`/`dFdy`) in `glr.c`.
  3. **Shader Update**: Update the fragment shader in `glr.c` to sample normal maps against `uSunDir` and trace ray-marched height offsets for parallax depth.
* **Advantages**:
  * Massive perceived depth on flat walls, dunes, and cobblestone floors.
  * Extremely low performance cost on modern GPUs.
  * Zero risk of silhouette clipping or camera collision bugs.

---

### Strategy 3: Offline Model Remastering & Asset Overrides (`OBJ -> GEOM`)

* **Concept**: Re-author or subdivide models offline and feed them back into the game, paralleling the existing HD audio and HD texture pipelines.
* **Two Implementation Paths**:

#### Path A: Binary Re-compilation (`OBJ -> GEOM`)
1. Create a compiler tool (`tools/obj_to_geom.py`) that performs the inverse of `tools/geom_converter.py`.
2. Convert modern high-poly `.obj` files into Nintendo DS G3 Display Lists (`MOEG`).
3. Because the PC port runs on modern hardware, DS vertex FIFO limits do not apply; `gx.c` can handle significantly denser display lists.
4. Drop the compiled `_0` files into `game/data/files/3d/geometry/`. `pc/romfs.c` automatically mounts them into the virtual card at launch.

#### Path B: High-Definition Model Overrides (`data/models_hd/`)
1. Create a `data/models_hd/` directory storing modern `.obj` or `.gltf` assets.
2. Hook geometry loading in `pc/gx.c` or `pc/hle.c`.
3. When a specific model CRC or path is detected (e.g., Prince's sword, companion Zal, treasure chests, boss weapons), bypass G3 emulation and render the high-poly mesh directly with dedicated OpenGL VBOs.

---

### Strategy 4: Skinned Character & Animation Enhancement (`HSMS` / `MANS`)

* **Context**: Characters (Prince, enemies, bosses) use `HSMS` (Skin Mesh) format deformed by `MANS` skeletal bones.
* **Enhancements**:
  1. **Subdivision with Weight Interpolation**: When applying Catmull-Clark or Loop subdivision to character meshes, linearly interpolate bone weights across new vertices to prevent joint pinching and polygon creasing at knees and elbows.
  2. **60 FPS Animation Interpolation**: The PC port already features a 30 $\to$ 60 FPS swap interpolator (`interp_polys` in `gx.c`). Applying spherical linear interpolation (slerp) directly to the skeletal bone matrices yields fluid character animation matching the 60 FPS camera.

---

## 4. Comparison & Feasibility Matrix

| Strategy | Visual Impact | Implementation Effort | File Changes | Scope |
| :--- | :--- | :--- | :--- | :--- |
| **1. GPU PN-Triangles** | High (eliminates angular silhouettes) | Medium | Shaders in `glr.c` (GL 4.0 tessellation) | Universal (all 2,350 chunks & props) |
| **2. Normal / Parallax Mapping** | Very High (tactile micro-depth) | Low–Medium | Shaders in `glr.c` + tangent gen in `gx.c` | Universal for all textured surfaces |
| **3. Asset Replacement (`OBJ -> GEOM`)** | Maximum (curated high-res models) | High (asset authoring / conversion) | `tools/obj_to_geom.py` + `game/data/` files | Targeted (hero props, weapons, bosses) |
| **4. Skinned Character Smoothing** | Medium–High (fluid limbs and joints) | Medium | Bone hook / `HSMS` parser in `hle.c` | Dynamic characters & enemies |

---

## 5. Recommended Implementation Roadmap

1. **Phase 1: Tangent-Space Normal Mapping (Fast Visual Win)**
   * Generate normal and height maps from the 4x HD textures.
   * Add screen-space tangent normal mapping to `glr.c` fragment shader.
   * *Result*: Instant surface relief across all existing geometry.

2. **Phase 2: Runtime PN-Triangles / Curvature Smoothing (Universal Geometric Lift)**
   * Implement a hardware tessellation or compute smoothing pass in `glr.c` using reconstructed normals from `gx.c: gl_normals()`.
   * *Result*: Round silhouettes on all 2,350 level chunks, columns, rocks, and enemies without editing asset files.

3. **Phase 3: Hero Asset Overrides (`OBJ -> GEOM` Pipeline)**
   * Develop `tools/obj_to_geom.py`.
   * Remodel high-priority hero assets: Prince sword (`prince_sword.obj`), companion Zal, boss weapons, statues, and chests.
   * Place compiled meshes into `game/data/files/3d/geometry/` for automatic virtual card assembly.

4. **Phase 4: Dynamic Actor Rigging & 60 FPS Bone Interpolation**
   * Enhance `HSMS` character skinning with smooth vertex weight blending.
   * Interpolate bone transforms between logic ticks for 60 FPS character animation.
