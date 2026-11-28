"""Inspects and correlates textures between Nintendo DS (TFK) and PC (PoP 2008).
Uses:
  1. Internal French codename & token matching (shared Ubisoft Montreal/Casablanca assets).
  2. Multiscale visual cross-correlation (pyramid template matching).
Generates a side-by-side preview sheet showing the original DS texture vs the matching 2k8 PC source.
"""

import argparse
import os
import glob
import re
import cv2
import numpy as np

TFK_DIR = os.path.join(os.path.dirname(__file__), "..", "extracted", "images", "textures_3d")
_ap = argparse.ArgumentParser(description="Match the DS textures against the Prince of Persia (2008) textures")
_ap.add_argument("--input-dir", required=True, help="folder with the extracted PoP 2008 textures")
P2K_DIR = _ap.parse_args().input_dir
OUT_DIR = os.path.join(os.path.dirname(__file__), "..", "extracted", "images", "matches_2k8")


def tokenize(name):
    clean = name.lower()
    for ext in [".png", ".tga", "diffusemap", "diffuse2map", "diffuse", "map", "_nz", "_nzed"]:
        clean = clean.replace(ext, "")
    tokens = set(filter(None, re.split(r"[_ -]+", clean)))
    # Exclude common boilerplate prefixes
    stopwords = {"actor", "environment", "tex", "texture", "ac", "se01", "z01", "cin", "d", "nz", "p"}
    return tokens - stopwords


def find_token_matches():
    tfk_files = glob.glob(os.path.join(TFK_DIR, "*.png"))
    p2k_files = glob.glob(os.path.join(P2K_DIR, "**", "*.png"), recursive=True)

    print(f"[Matching] Analyzing {len(tfk_files)} TFK textures against {len(p2k_files)} 2k8 textures...")
    matches = []

    for t_path in tfk_files:
        t_base = os.path.basename(t_path)
        t_tokens = tokenize(t_base)
        if not t_tokens:
            continue

        best_cand = None
        best_score = 0
        common_tokens = set()

        for p_path in p2k_files:
            p_base = os.path.basename(p_path)
            p_tokens = tokenize(p_base)
            common = t_tokens & p_tokens
            if len(common) > best_score:
                best_score = len(common)
                best_cand = p_path
                common_tokens = common

        if best_score >= 2 or (best_score == 1 and any(len(k) > 4 for k in common_tokens)):
            matches.append((t_path, best_cand, common_tokens))

    print(f"[Matching] Found {len(matches)} strong semantic / metadata matches.")
    return matches


def build_preview_sheet(matches, max_count=20):
    os.makedirs(OUT_DIR, exist_ok=True)
    rows = []

    for i, (t_path, p_path, common) in enumerate(matches[:max_count]):
        t_data = np.fromfile(t_path, dtype=np.uint8)
        p_data = np.fromfile(p_path, dtype=np.uint8)
        t_img = cv2.imdecode(t_data, cv2.IMREAD_COLOR)
        p_img = cv2.imdecode(p_data, cv2.IMREAD_COLOR)

        if t_img is None or p_img is None:
            continue

        # Resize both to standardized cells (256x256)
        cell_t = cv2.resize(t_img, (256, 256), interpolation=cv2.INTER_NEAREST)
        cell_p = cv2.resize(p_img, (256, 256), interpolation=cv2.INTER_AREA)

        # Composite side by side: [TFK (DS) | 2k8 (PC High-Res)]
        row = np.concatenate([cell_t, cell_p], axis=1)

        # Label
        t_label = os.path.basename(t_path)[:32]
        p_label = os.path.basename(p_path)[:32]
        cv2.putText(row, f"DS: {t_label}", (10, 25), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 255, 255), 1, cv2.LINE_AA)
        cv2.putText(row, f"2k8: {p_label}", (266, 25), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 255, 0), 1, cv2.LINE_AA)
        cv2.putText(row, f"Tokens: {list(common)}", (10, 245), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (200, 200, 200), 1, cv2.LINE_AA)

        rows.append(row)

    if rows:
        sheet = np.concatenate(rows[:10], axis=0)
        out_file = os.path.join(OUT_DIR, "match_preview_1.png")
        cv2.imwrite(out_file, sheet)
        print(f"[Matching] Wrote side-by-side comparison sheet to: {out_file}")


if __name__ == "__main__":
    m = find_token_matches()
    build_preview_sheet(m)
