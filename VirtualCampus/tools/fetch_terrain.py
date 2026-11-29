"""Add real ground heights to campus.json (the campus slopes; the OSM data has no elevation).

    python tools/fetch_terrain.py [campus.json]

Samples SRTM 30 m elevation on a 25 m grid around the campus from the public OpenTopoData API
(100 points per request, 1 request per second), smooths it (SRTM is noisy and includes some
building/tree height), and stores it as campus.json["terrain"]:
    {"x0", "z0", "cell", "nx", "nz", "h": [nz rows of nx heights, metres, 0 = campus centre]}
Grid point (i, k) is at x = x0 + i * cell, z = z0 + k * cell (x east, z south, like the rest).
"""
import json
import math
import sys
import time
import urllib.request

path = sys.argv[1] if len(sys.argv) > 1 else "assets/campus/campus.json"
CELL, MARGIN, SIGMA = 25.0, 150.0, 2.0          # metres, metres, grid cells (Gaussian smoothing)
API = "https://api.opentopodata.org/v1/srtm30m?locations="

j = json.load(open(path, encoding="utf-8"))
lat0, lon0 = j["origin"]["lat"], j["origin"]["lon"]
m_lat, m_lon = 110540.0, 111320.0 * math.cos(math.radians(lat0))   # same projection as osm_to_campus.py

pts = j["boundary"] + [p for b in j["buildings"] for p in b["outer"]] + [p for r in j["roads"] for p in r["path"]]
x0 = math.floor((min(p[0] for p in pts) - MARGIN) / CELL) * CELL
z0 = math.floor((min(p[1] for p in pts) - MARGIN) / CELL) * CELL
nx = int(math.ceil((max(p[0] for p in pts) + MARGIN - x0) / CELL)) + 1
nz = int(math.ceil((max(p[1] for p in pts) + MARGIN - z0) / CELL)) + 1
grid = [(x0 + i * CELL, z0 + k * CELL) for k in range(nz) for i in range(nx)]
print(f"{nx} x {nz} = {len(grid)} points, {math.ceil(len(grid) / 100)} requests")

raw = []
for s in range(0, len(grid), 100):
    locs = "|".join(f"{lat0 - z / m_lat:.6f},{lon0 + x / m_lon:.6f}" for x, z in grid[s:s + 100])
    for attempt in range(5):
        try:
            with urllib.request.urlopen(urllib.request.Request(API + locs, headers={"User-Agent": "campus-terrain"}), timeout=60) as r:
                res = json.load(r)["results"]
            break
        except Exception as e:                       # rate limit or network hiccup: back off and retry
            print("retry:", e); time.sleep(3 + attempt * 3)
    else:
        sys.exit("elevation API failed")
    raw += [r["elevation"] for r in res]
    time.sleep(1.1)

good = [h for h in raw if h is not None]
fill = sum(good) / len(good)
h = [[raw[k * nx + i] if raw[k * nx + i] is not None else fill for i in range(nx)] for k in range(nz)]

# separable Gaussian blur, edges clamped
R = int(3 * SIGMA)
w = [math.exp(-(d * d) / (2 * SIGMA * SIGMA)) for d in range(-R, R + 1)]
blur = lambda row: [sum(w[d + R] * row[min(max(i + d, 0), len(row) - 1)] for d in range(-R, R + 1)) / sum(w) for i in range(len(row))]
h = [blur(row) for row in h]
h = [list(c) for c in zip(*[blur(list(col)) for col in zip(*h)])]

# 0 = ground at the campus centre (bilinear, like the renderer)
fx, fz = (0 - x0) / CELL, (0 - z0) / CELL
i, k = int(fx), int(fz); tx, tz = fx - i, fz - k
ref = (h[k][i] * (1 - tx) + h[k][i + 1] * tx) * (1 - tz) + (h[k + 1][i] * (1 - tx) + h[k + 1][i + 1] * tx) * tz
h = [[round(v - ref, 2) for v in row] for row in h]

j["terrain"] = {"x0": x0, "z0": z0, "cell": CELL, "nx": nx, "nz": nz, "h": h,
                "source": "SRTM 30 m (NASA) via OpenTopoData, Gaussian-smoothed"}
json.dump(j, open(path, "w", encoding="utf-8"), separators=(",", ":"))
flat = [v for row in h for v in row]
print(f"terrain {min(flat):+.1f} .. {max(flat):+.1f} m relative to the campus centre -> {path}")
