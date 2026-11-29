"""Render a large top-down 2D map of the campus for hand annotation (levels, stairs).

    python tools/campus_map.py [campus.json] [out.png] [px_per_metre]

Muted colours, so hand-drawn shading and lines stand out. The grid is in world metres
(x = east, z = south, origin = campus.json "origin"), so anything drawn on the map can be
mapped back into the 3D scene. Buildings are numbered by their index in campus.json.
"""
import json
import sys
from PIL import Image, ImageDraw, ImageFont

src = sys.argv[1] if len(sys.argv) > 1 else "assets/campus/campus.json"
out = sys.argv[2] if len(sys.argv) > 2 else "maps/campus_map.png"
S = float(sys.argv[3]) if len(sys.argv) > 3 else 8.0           # pixels per metre
M = 30                                                          # margin, metres

j = json.load(open(src, encoding="utf-8"))
pts = [p for p in j["boundary"]] + [p for b in j["buildings"] for p in b["outer"]]
x0, x1 = min(p[0] for p in pts) - M, max(p[0] for p in pts) + M
z0, z1 = min(p[1] for p in pts) - M, max(p[1] for p in pts) + M
W, H = int((x1 - x0) * S), int((z1 - z0) * S)
px = lambda p: ((p[0] - x0) * S, (p[1] - z0) * S)               # world (x, z) -> image (north up)


def font(size, bold=False):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/arialbd.ttf" if bold else "C:/Windows/Fonts/arial.ttf", size)
    except OSError:
        return ImageFont.load_default(size)


img = Image.new("RGB", (W, H), (250, 250, 247))
d = ImageDraw.Draw(img)

# grid: thin every 10 m, darker every 50 m with coordinate labels
f_grid = font(int(S * 2.2))
for gx in range(int(x0 // 10 * 10), int(x1) + 1, 10):
    major = gx % 50 == 0
    d.line([px((gx, z0)), px((gx, z1))], fill=(205, 205, 200) if major else (232, 232, 228), width=2 if major else 1)
    if major:
        d.text((px((gx, z0))[0] + 4, 4), f"x={gx}", fill=(150, 150, 150), font=f_grid)
for gz in range(int(z0 // 10 * 10), int(z1) + 1, 10):
    major = gz % 50 == 0
    d.line([px((x0, gz)), px((x1, gz))], fill=(205, 205, 200) if major else (232, 232, 228), width=2 if major else 1)
    if major:
        d.text((4, px((x0, gz))[1] + 4), f"z={gz}", fill=(150, 150, 150), font=f_grid)

# areas, campus wall
area_col = {"green": (226, 236, 222), "pitch": (214, 230, 210), "scrub": (230, 234, 220), "parking": (232, 232, 236)}
for a in j["areas"]:
    if len(a["outer"]) > 2:
        d.polygon([px(p) for p in a["outer"]], fill=area_col.get(a["type"], (235, 235, 235)))
d.line([px(p) for p in j["boundary"] + j["boundary"][:1]], fill=(120, 120, 120), width=int(S * 0.6))

# roads and paths (existing OSM stairs in orange, so new ones can be told apart)
steps = []
for r in j["roads"]:
    path = [px(p) for p in r["path"]]
    if len(path) < 2:
        continue
    if r["type"] == "steps":
        steps.append(path)
    elif r["type"] in ("footway", "path", "pedestrian"):
        d.line(path, fill=(200, 190, 175), width=max(2, int(S * 1.5)))
    else:
        d.line(path, fill=(200, 200, 200), width=max(3, int(S * r.get("width", 5))), joint="curve")
for path in steps:
    d.line(path, fill=(235, 140, 40), width=max(3, int(S * 1.8)))

# buildings: pale fill, dark outline, number + name
f_num, f_name = font(int(S * 3.2), bold=True), font(int(S * 2.0))
for i, b in enumerate(j["buildings"]):
    d.polygon([px(p) for p in b["outer"]], fill=(242, 238, 230) if b["inCampus"] else (238, 238, 238),
              outline=(70, 70, 70), width=max(2, int(S * 0.35)))
    for h in b.get("holes", []):
        d.polygon([px(p) for p in h], fill=(250, 250, 247), outline=(70, 70, 70), width=max(1, int(S * 0.25)))
for i, b in enumerate(j["buildings"]):
    cx = sum(p[0] for p in b["outer"]) / len(b["outer"])
    cz = sum(p[1] for p in b["outer"]) / len(b["outer"])
    x, y = px((cx, cz))
    d.text((x, y), str(i), fill=(30, 30, 30), font=f_num, anchor="mm")
    if b["inCampus"] and b.get("name"):
        d.text((x, y + S * 3.2), b.get("short") or b["name"], fill=(60, 60, 60), font=f_name, anchor="ma")

# north arrow, scale bar, legend
f_big = font(int(S * 4), bold=True)
ax, ay = W - S * 14, S * 16
d.polygon([(ax, ay - S * 9), (ax - S * 3, ay), (ax + S * 3, ay)], fill=(60, 60, 60))
d.text((ax, ay + S * 1), "N", fill=(60, 60, 60), font=f_big, anchor="ma")
bx, by = S * 10, H - S * 10
d.rectangle([bx, by, bx + 50 * S, by + S * 1.2], fill=(60, 60, 60))
d.text((bx, by - S * 1), "0", fill=(60, 60, 60), font=f_grid, anchor="lb")
d.text((bx + 50 * S, by - S * 1), "50 m", fill=(60, 60, 60), font=f_grid, anchor="mb")
legend = ["Orange lines = stairs already in OpenStreetMap",
          "Mark levels: shade or circle areas, write a relative height (e.g. +1.5 m)",
          "Mark stairs: draw a line along the stair, arrow pointing up",
          "Numbers = building index in campus.json; grid in metres (x east, z south)"]
for k, t in enumerate(legend):
    d.text((S * 70, H - S * (16 - k * 3.2)), t, fill=(80, 80, 80), font=f_grid)

import os
os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
img.save(out, optimize=True)
print(f"{out}: {W}x{H} px, {S:g} px/m, x {x0:.0f}..{x1:.0f} m, z {z0:.0f}..{z1:.0f} m")
