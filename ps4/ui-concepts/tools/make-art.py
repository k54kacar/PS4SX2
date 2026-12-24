#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0+
# (AI-assisted) Copies your own OPL artwork, made small, next to the concept page so it shows your library.
# Usage: python make-art.py <folder with ISOs> <OPL ART folder> <output folder, e.g. ui-concepts/art>
# The artwork is only read. The output is ignored by git: game artwork never goes into the repository.
import json, os, re, sys
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

isos, art, out = sys.argv[1:4]
KINDS = {"c": ("COV", None), "b": ("BG", None), "l": ("LGO", None), "s": ("SCR", None), "z": ("SCR2", None)}
for kind in KINDS:
    os.makedirs(os.path.join(out, kind), exist_ok=True)

def title(name):
    name = re.sub(r"\s*\((Europe|USA|En,|Japan|Fr|De)[^)]*\).*$", "", name).strip()
    return re.sub(r"\s+-\s+", ": ", name, count=1)

def ink(image):
    # The strongest colour of the cover, darkened enough for white text.
    small = image.convert("RGB").resize((24, 34))
    best, score = (70, 80, 95), 0
    counts = {}
    for r, g, b in small.crop((2, 6, 22, 32)).getdata():
        counts[(r // 32, g // 32, b // 32)] = counts.get((r // 32, g // 32, b // 32), 0) + 1
    for (r, g, b), n in counts.items():
        r, g, b = r * 32 + 16, g * 32 + 16, b * 32 + 16
        spread = max(r, g, b) - min(r, g, b)
        s = n ** 0.5 * (spread + 12)
        if s > score:
            best, score = (r, g, b), s
    light = 0.3 * best[0] + 0.59 * best[1] + 0.11 * best[2]
    k = min(1.0, 92 / max(light, 1))
    return "#%02x%02x%02x" % tuple(max(22, int(v * k)) for v in best)

def one(name):
    m = re.match(r"([A-Z]{4}_\d{3}\.\d{2})\.(.*)\.iso$", name, re.I)
    game = {"s": m.group(1) if m else re.sub(r"\W+", "_", name)[:24], "t": title(m.group(2) if m else name[:-4]), "art": ""}
    if m:
        for kind, (suffix, _) in KINDS.items():
            path = os.path.join(art, f"{game['s']}_{suffix}.png")
            try:
                with Image.open(path) as image:
                    image = image.convert("RGBA" if kind == "l" else "RGB")
                    image.save(os.path.join(out, kind, game["s"] + ".webp"), quality=84, method=4)
                    game["art"] += kind
                    if kind == "c":
                        game["ink"] = ink(image)
            except OSError:
                pass  # no artwork of this kind
    return game

names = sorted(n for n in os.listdir(isos) if n.lower().endswith(".iso"))
with ThreadPoolExecutor(8) as pool:
    games = list(pool.map(one, names))
with open(os.path.join(out, "library.js"), "w", encoding="utf-8") as f:
    f.write("window.ART_LIBRARY = " + json.dumps(games, ensure_ascii=False, separators=(",", ":")) + ";\n")
print(len(games), "games,", sum("c" in g["art"] for g in games), "covers,", sum("b" in g["art"] for g in games), "backgrounds")
