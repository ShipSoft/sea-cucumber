<!--
SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
SPDX-License-Identifier: LGPL-3.0-or-later
-->

# sea_cucumber manual

The SHiP event display. It reads a GeoModel geometry database and the official
SHiP RNTuple data model, and renders geometry and events two ways: the built-in
ROOT REve viewer, and a standalone web frontend (three.js) that you fully
control.

This manual covers everything: building, the command-line tools, the view
configuration, and the web interface.

Contact: Matei Climescu, matclim@cern.ch
rev 0.1, 10.09.2026

---

## 1. Concepts and architecture

sea_cucumber follows the ALICE O2 event-display pattern (arXiv:2503.00088): the
C++ side is the single source of truth — it loads the `.db`, reads the data
model, resolves colours, and tessellates geometry — and it *produces display
files*; a separate viewer *renders* them. Nothing about the physics or geometry
is re-interpreted at view time.

There are three ways to view:

- **REve** (`sea_cucumber`): the ROOT web viewer, launched from C++.
- **Web frontend** (`web/`): a static three.js page consuming produced JSON.
- **Inspection** (`--inspect`): a text dump of the geometry, no rendering.

The reusable core (`src/`) is split behind two interfaces so the pieces are
independently testable:

- `IEventSource` — yields an event's hits, MC particles, etc.
  (`RNTupleEventSource` reads the `events` RNTuple).
- `IGeometrySource` — emits geometry shapes (`GeoModelGeometrySource` walks the
  GeoModel `.db`; `CachedGeometrySource` replays a pre-built cache).

---

## 2. Building and running

sea_cucumber is a pixi workspace. All workflows go through pixi tasks:

| Task | What it does |
|------|--------------|
| `pixi run build` | Configure + compile (CMake + Ninja). |
| `pixi run test` | Build, then run the CTest suite. |
| `pixi run lint` | Run the pre-commit hooks (formatting, cpplint, REUSE…). |
| `pixi run run …` (alias `sc`) | Launch the REve display. |
| `pixi run web-data …` | Produce the web display files into `web/data`. |
| `pixi run web` | Serve `web/` at http://localhost:8080. |
| `pixi run geo-cache …` | Build a geometry cache to speed up REve start-up. |
| `pixi run clean` | Remove the build directory and geometry caches. |

### The REve display

```
pixi run sc --geometry files/ship_geometry.db --data files/llp_display.root \
            --view views/default.toml --event 16
```

Key flags: `--geometry <db>`, `--data <root>`, `--view <toml>`, `--event <i>`,
`--ntuple <name>`, `--scale <f>`, `--logo <dir>`, `--geo-cache <prefix>`.

### The web display

Two steps — produce the data, then serve it:

```
pixi run web-data --geometry files/ship_geometry.db --data files/llp_display.root \
                  --view views/default.toml
pixi run web        # open http://localhost:8080
```

`web-data` flags: `--geometry`, `--data`, `--view`, `--out <dir>` (default
`web/data`), `--events all|<i>`, `--depth <n>` (walk depth, default 4),
`--max-shapes <n>` (cap, default 20000).

An installed package (`pixi run install`, or the conda package) ships the page
under `<prefix>/share/sea_cucumber/web` without any display files. Point
`make_web_data` at that copy, then serve it (`<prefix>` is `$CONDA_PREFIX` for
the conda package):

```
make_web_data --geometry ship_geometry.db --data output.root --view views/default.toml \
              --out <prefix>/share/sea_cucumber/web/data
python -m http.server 8080 --directory <prefix>/share/sea_cucumber/web
```

When `--out` ends in `data`, `VERSION` goes into the directory above it, next
to `index.html`. If the prefix is read-only, copy the `web` directory somewhere
writable and use that path in both commands.

---

## 3. Inspecting the geometry

To find where subsystems sit in z (so you can set region windows), dump the
geometry without any data file:

```
pixi run sc --geometry files/ship_geometry.db --inspect 4
pixi run sc --geometry files/ship_geometry.db --inspect 6 --inspect-match "*snd*"
```

`--inspect [depth]` prints each volume name aggregated with its count and z
span. `--inspect-match <pat>` filters by name (regex or glob, e.g. `*snd*`).
`--inspect-all` lists every instance instead of aggregating. You can also read
names straight from the SQLite `.db`:

```
sqlite3 files/ship_geometry.db "SELECT name FROM LogVols ORDER BY name;"
```

---

## 4. The view configuration (`views/*.toml`)

The view config drives the REve display and seeds the web producer. Globals:

- `hit_scale` — mm → scene-unit scale.
- `ntuple` — RNTuple name (default `events`).
- `scan_depth` / `region_depth` — how deep the name-scan and region walks go.
- `region_exclude` — volume patterns dropped from region walks.

### `[geometry]`

`db_file`, `include`, `exclude` (regex or glob), `max_depth`, `stop_at_match`,
`default_color` (hex), `default_transparency`. Volumes matching a `[[style]]`
get that colour; unmatched volumes get a deterministic colour picked from the
shared fallback palette by hashing the name, identically in both displays.

### `[hits]` and `[decay]`

`[hits]`: `marker_style`, `marker_size`, `color_by_energy`, `color_low`,
`color_high`. Energy is encoded as marker size — `marker_size` is the lowest
bin, the highest renders at 2.8×.

`[decay]`: `draw`, `color`, `marker_style`, `marker_size` — the truth decay
vertex (the first MC particle with a mother).

### `[[region]]` — zoom views

Each region is a windowed sub-view. Selection is **per axis** and independent of
the camera:

- `xmin`/`xmax`, `ymin`/`ymax`, `zmin`/`zmax` — any subset; a volume/hit is kept
  only if inside every axis window that is set.
- `match` — derive a z window by volume name instead of hardcoding it.
- `camera` — `"side"`/`"zy"` (looking along x), `"top"`/`"xz"` (along y),
  `"front"`/`"xy"` (along z, beam's-eye), `"3d"`. The plane names work in either
  order, and raw ROOT enum names are also accepted. The browser reads the same
  names.
- `exclude`/`include` — drop/restrict volumes in THIS view only.
- `max_shapes`, `max_transparency`, `margin_frac`.
- `recenter` (+ `offset_x/y/z`) — centre the region on its window so the camera
  frames it (Eve7 auto-fits about the origin).
- `hit_marker_size`, `draw_decay`, `decay_clip`, `decay_marker_size` — per-view
  event styling.

Camera and window are independent: a side view is normally a z slab, a front
view an x or y slab. A mismatch is a warning, not an error — whatever windows
you supplied are used, z preferred.

---

## 5. The web frontend

Layout: a control **sidebar** (left), the **main** 3D view (centre), and any
number of **floating views** you create.

### Sidebar controls

The Show toggles (geometry / hits / decay vertex) and the hit-size slider act on
the **selected view**, or the main view if none is selected. Each view keeps its
own settings, and a new view inherits them from the view it was created from.
Camera buttons (3D / Side / Front / Top) reorient the selected view (else main).
Clicking the main view deselects.

### Creating views

- **+ New view** — a floating panel showing the full detector, inheriting the
  current view's display options. Resize by the corner, move by the title bar,
  rename by double-clicking the title, close with ×.
- **Select view location** — click it, then drag a rectangle on any view (the
  "mother"). A new child view is created showing that boxed region. Orient the
  mother first (Side/Front/Top): the two on-screen axes become the window, the
  axis into the screen stays unconstrained. Select the mother first so you know
  which panel you are drawing on; dragging on the main view uses the full
  detector.

### View context menu (right-click a view)

- **Resize numerically…** — set an exact pixel width/height (current shown).
- **Stack left / right / top / bottom** — move the view to that edge, keeping
  its other coordinate, stopping on collision with another view. Chain them
  (e.g. right then bottom) to tile into a corner.
- **Lock window** — strip the chrome for a clean display: thin seamless border,
  no shadow, frozen position, hidden close button (title stays). Right-click a
  locked view for **Unlock**.
- **Set boundary colours…** — a colour picker with a hex field; applied live,
  persists across lock/unlock, with **Restore default**.

### Saving your setup

- **Save setup** downloads `sea_cucumber_setup.json`: every view's name,
  position, size, region window, camera, display options, lock state, and border
  colour (but never the event — a setup is layout only).
- **Load setup** reads such a file back and rebuilds the arrangement.
- On start-up the frontend auto-loads `configs/sea_cucumber_default_setup.json`
  if present; edit that file to change the default layout.

### Colours

Dark-earth background, blue-dominant detector geometry (with cream and muted
purple mixed in), darker-pink hits, lighter-pink decay vertex, cream text.
Detector colour comes from the producer; hit/vertex colours are set in
`web/js/main.js`.

### Assets

- `web/logo/sc.png` — square logo (sidebar + tab icon); auto-copied from the
  repo `logo/` by the producer.
- `web/fonts/mononoki-Regular.woff2` — the wordmark font (SIL OFL, from
  github.com/madmalik/mononoki). Falls back to system monospace if absent.

---

## 6. The geometry cache

Reading a ~1M-volume `.db` takes seconds on every launch. The cache converts it
once to a ROOT file the display loads quickly:

```
pixi run geo-cache --geometry files/ship_geometry.db --view views/default.toml
pixi run sc --geo-cache geocache --geometry files/ship_geometry.db \
            --data files/llp_display.root --view views/default.toml
```

`geo-cache` writes `geocache.main.root` (envelopes) and `geocache.region.root`
(deep walk). With `--geo-cache`, the display skips the GeoModel read entirely.

---

## 7. Versioning

The version lives in `pixi.toml` (`[workspace] version`, per the ShipSoft pixi
convention, readable with `pixi workspace version get`), in the CMake
`project()` version, and in `CITATION.cff`. CMake stops at configure time if
`pixi.toml` or `CITATION.cff` differs from `project()`. The web producer bakes
the CMake version in at build time and writes it next to the served page
(`web/VERSION`); the frontend shows it under the wordmark. To release, bump
all three in step (and the conda recipe in `ship-conda-recipes` when
publishing).

---

## 8. Troubleshooting

- **Web page shows chrome but no 3D** — check the browser console (F12).
  three.js is vendored under `web/vendor/three/` (no network needed), so the
  usual cause is missing or stale `web/data/` files — re-run
  `pixi run web-data …`.
- **A region view is empty** — its window may not intersect this geometry;
  verify with `--inspect` and adjust `zmin/zmax`.
- **Hits float away from the geometry** — the data and the loaded `.db` may be
  from different detector layouts; check their z ranges match.
- **REve right-click menu empty** — the navigator dictionary must be compiled
  into the executable, not the static library (see `CMakeLists.txt`).
