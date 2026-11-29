# Implementation plan: level-based ground (terraces + stairs)

**Goal:** replace the smooth slope with clear, flat **levels** (terraces), like the real campus.
Each level is flat. Retaining walls separate the levels. You change level only by **stairs**
(footpaths) or **ramps** (roads).

**Current state (2026-11-29):**
- Smooth SRTM slope at true scale (1x). The "Ground slope" checkbox and `--slope X` stay as a
  fallback.
- The real campus falls about 13 m from the north-west (+6 m, Kriyakalpa) to the south-east
  (-7 m, RVU F Block).
- Already in place and reused here:
  - heightmap in `campus.json["terrain"]` (`tools/fetch_terrain.py`)
  - per-building base heights (`Campus::buildTerrain`, `baseTex`)
  - walk height (`Camera::groundY`)
  - height-aware picking, pins and tour
  - `subdivide()` in `Mesh.h`

## 1. Level data

- New `tools/make_levels.py`. It quantizes the smoothed SRTM heights into levels of `STEP`
  metres. The default is 1.5 m, which gives about 9 levels. 3 m gives about 5 levels, which is
  clearer.
- It writes `campus.json["levels"]`:
  `{"step": 1.5, "cell": 2, "x0", "z0", "nx", "nz", "id": [...]}`. This is a 2 m raster of level
  numbers, with 0 = campus centre.
- Clean-up: remove islands smaller than about 200 m². Snap each building footprint to one level
  (the level at its centroid) so no building straddles two levels.
- Hand corrections: optional `assets/campus/levels_override.json`, a list of
  `{polygon, level}` drawn on `maps/campus_map.png` (grid in metres). Overrides win over SRTM.
- **Check:** the 21 OSM `steps` ways should mostly cross level edges. Report the share of stairs
  that lie within 5 m of an edge. A low share means the step height or the edges are wrong.

## 2. Ground mesh

- Build the ground on the CPU from the raster instead of displacing it in the shader:
  - one flat quad per run of cells at the same level, merged row by row to keep the vertex
    count down
  - a vertical retaining-wall quad (stone/plaster colour, coping on top) wherever neighbouring
    cells have different levels
- Lawns, paths and parking (`buildAreas`, `buildRoads`):
  - subdivide to the 2 m cell size
  - lift each triangle by the level at its centroid (per triangle, so no piece slants across an
    edge)
- Trees: lift by the level at the instance position (`aInstance.xy`), not per vertex.
- Buildings: `base` = the building's level height, replacing today's lowest-corner height.
- The shader lift is kept only for the "smooth slope" fallback mode. In level mode
  `uTerrainScale = 0`, because the heights are baked into the meshes.

## 3. Stairs and ramps

- Where a footpath crosses a level edge, or an OSM `steps` way exists, replace the flat strip
  with a stair mesh:
  - risers of about 0.15 m, treads of about 0.30 m
  - side cheek walls
  - stairs centred on the crossing, oriented along the path
- Where a road crosses a level edge, add a ramp: blend the two levels over 8–10 m along the road.
  Retaining walls are cut out where the ramp passes.
- Walk mode:
  - `groundY` follows the stair or ramp profile, so you step up smoothly
  - walking off a retaining wall higher than 0.5 m is blocked except at stairs and ramps
    (extend `Campus::collides`)

## 4. UI

- "Ground" choice in Campus look: **Flat / Levels / Smooth slope**. The default is Levels.
- "Show levels" toggle: tint each level a slightly different shade for clarity, and show the
  level numbers on the minimap.
- Selected building panel: show "Level +3.0 m".

## 5. Validation

- `--ground levels` screenshots from orbit and walk mode, checked for gaps, z-fighting, and walls
  in the right places.
- Report the share of OSM stairs on level edges.
- Synthetic walk test: walk across a stair, then across a retaining wall. Eye height should step
  up on the stair, and the wall should block you.

## Open questions

1. Step height between levels: 1.5 m (more levels, closer to SRTM) or 3 m (fewer, clearer)?
2. Should the levels come only from SRTM, or will you mark them on `maps/campus_map.png`? SRTM
   is about ±3 m, so hand marks would be more accurate.
3. Retaining-wall look: plain plaster, stone, or the compound-wall style?

# Implementation plan: buildings modelled on their real architecture

**Goal:** each building should roughly look like the real one when viewed from the same spot:
shape, number of floors, colours, window pattern, roof, entrances.

**Current state:**
- Every building is its OSM footprint pushed straight up to one height.
- Only 30 of 95 buildings have a floor count; the rest use a default height (12 m for college
  buildings).
- Every building gets the same flat roof with parapet, and one shared `facade.png` window cell.
- Water tanks, solar panels and porches are generic and random.

## A. Photos (input)

- The RVCE site blocks automated download (HTTP 403), so download the photos by hand.
- Save them as `assets/photos/<index>_<name>.jpg`, with the index from `maps/campus_map.png`.
  Several per building is fine (`13_front.jpg`, `13_side.jpg`).
- Wanted: one straight-on shot of the main facade, plus one wide or corner shot that shows the
  massing and roof.
- Priority: the named department blocks, Admin, Library, the auditorium/gymnasium and the main
  gate first. Hostels and outbuildings later.

## B. Per-building description: `assets/campus/overrides.json`

Keyed by building index. Every field is optional; missing fields keep today's behaviour.

```json
{ "13": {
    "floors": 4, "floorHeight": 3.6,
    "wallColor": "#d9c7a5", "trimColor": "#8a4b38", "plinthColor": "#7a6f66",
    "windows": { "style": "grid|ribbon|curtain|none", "perFloor": 0, "width": 1.5,
                 "sunshade": true, "frameColor": "#ffffff" },
    "roof": { "type": "flat|gable|hip|dome|sawtooth", "pitch": 25, "ridge": "long|short",
              "parapet": 0.9, "color": "#9a9a95" },
    "parts": [ { "split": [[x0, z0], [x1, z1]], "side": "left", "floors": 2 } ],
    "entrances": [ { "edge": 3, "at": 0.5, "type": "porch|portico|canopy", "columns": 4 } ],
    "towers": [ { "at": [x, z], "size": [4, 6], "extraFloors": 1 } ],
    "facade": "facade_13.png",
    "rooftop": "auto|none"
} }
```

What the fields mean:
- **parts:** wings with different heights. A split line cuts the footprint, and each side gets its
  own floor count (e.g. a 4-storey block with a 2-storey annex). OSM `building:part` ways are
  used when the data has them.
- **entrances:** porch, portico or canopy on a given footprint edge (edge index plus position
  along it), with columns for porticoes.
- **towers:** stair or lift cores that rise above the roof.
- **facade:** a window cell cropped from that building's photo, in the same format as
  `facade.png` (alpha 0 = plaster, about 0.6 = frame, 1 = glass).

## C. Renderer changes (`src/Campus.h`, shaders)

1. **Load overrides:** read `overrides.json` in `Campus::load`, then height = floors ×
   floorHeight + 1 m.
2. **Wings:** split the footprint along each `parts` line (polygon clip against a half-plane) and
   extrude each piece to its own height. Walls between two wings are only drawn where the wings'
   heights differ.
3. **Roofs:**
   - flat: today's roof, with the parapet height and colour from the overrides
   - gable / hip: for rectangle-like footprints, use the oriented bounding box and ridge
     direction. Other shapes fall back to flat with a warning.
   - dome: a half-sphere built by revolving a profile, on a drum
   - sawtooth: repeated tilted strips (workshops)
4. **Windows:** a per-building window style, colour and size. Store these in extra rows of
   `baseTex` (row 0 = base height, rows 1–3 = window style and colours), read by building id in
   the shader. No new vertex attributes.
5. **Per-building facade photos:** a `GL_TEXTURE_2D_ARRAY` with one layer per building that has
   a `facade` image (layer 0 = the generic `facade.png`). The layer index goes in `baseTex`.
6. **Entrances and towers:** generated meshes (slab, columns, steps) using the same id, so hover
   and selection still work.
7. **Landmarks:** for the 3–5 buildings whose look a description can't capture (e.g. the main
   gate arch, Admin block front, auditorium), add a small `.obj` loader (about 60 lines, no new
   dependency). It places a hand-made model on the footprint and hides the generated mesh.

## D. Workflow per building

1. Look at its photos and fill in its `overrides.json` entry.
2. Render a screenshot from roughly the photo's viewpoint (`--mode walk`, `--target`, `--cam`).
3. Compare side by side (floors, colour, windows, roof, entrances) and adjust until it matches.

## E. Validation

- A side-by-side sheet (photo | render) for each finished building, saved in `maps/compare/`.
- Checklist per building: floor count, wing heights, wall colour, window pattern, roof type,
  entrance position.
- Performance: frame rate at least 60 FPS in orbit mode, and the facade texture array under
  64 MB.

## Open questions (architecture)

1. Which buildings first? Say if you want a different order from section A.
2. Is it fine to use the RVCE photos themselves as facade textures, or only as references for
   colours and windows? This is a rights question for your project.
3. Should landmark models be hand-made in Blender (more accurate, more effort) or built from
   the overrides only?
