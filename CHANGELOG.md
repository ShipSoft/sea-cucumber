<!-- SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration -->
<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
# Changelog

## [Unreleased]
### Added
- User TOML config for appearance defaults, found along the usual paths
  (`--config`, `$SEA_CUCUMBER_CONFIG`, the CWD, `$XDG_CONFIG_HOME`,
  `$XDG_CONFIG_DIRS`, `$CONDA_PREFIX`) and layered over the view config's
  `[ui]` block; `--no-config` opts out.
- Web frontend: "Set as default" and "Revert" under Colour scheme, remembering
  the scheme, text sizes and menu width in the browser.

## [0.1.0] - unreleased
### Added
- GDML geometry input. `--geometry` now accepts a `.gdml` file as well as a
  GeoModel `.db` in `make_web_data` and `make_demo_event`.
  `GdmlGeometrySource` parses with `TGDMLParse`, emits in mm under the same
  include/exclude/depth/z-window rules as the GeoModel walk, treats matching
  `<assembly>`s as envelopes (without counting them as a depth level), and
  leaves any existing `gGeoManager` untouched, also when parsing fails.
  `MakeGeometrySource` picks the backend by extension, then by file content,
  and is the only place that does. `IGeometrySource` gains `scan()` and
  `describe()`. Types shared by all backends move to `GeometryCommon.h`, and
  `ResolveGeometryDbPath` becomes `ResolveGeometryPath`. A `<scaledSolid>`
  around a boolean is folded into a plain boolean (mirroring or unrepresentable
  scales are skipped with a warning). New `test_gdml_geometry` test.
- Web event display reading the official SHiP data model (RNTuple) and a
  GeoModel `.db` or GDML geometry: `make_web_data` writes the display files
  that the three.js frontend in `web/` renders.
- `IEventSource` / `RNTupleEventSource`: tolerant reader of the `events` ntuple
  (mcParticles, simHits, simParticles, recParticles, simResult).
- `IGeometrySource` / `GeoModelGeometrySource`: GeoModel `.db` provider mirroring
  aegir, with aegir-style DB resolution and a `SHiPGeometryService` seam.
- `GeoModelLoader`: GeoModel world -> TGeo shape translation.
- TOML view config; pixi build/test/lint tasks.
- `make_web_data --inspect [depth]` (with `--inspect-match`, `--inspect-all`):
  lists the geometry's volumes (name, count, z span) and exits.

### Fixed
- Emitted boolean shapes no longer leak their operands and matrices: callers
  free emitted shape trees with `DeleteShapeTree` (`~TGeoBoolNode` frees
  neither), which leaves alone the shapes of the cached GDML world that a tree
  may borrow. Affects `.db` and GDML input alike.
- `make_web_data` no longer drops boolean volumes (`TGeoCompositeShape`) from
  `geometry.json`: `TGeoCompositeShape::MakeBuffer3D()` returns nullptr, so they
  are now meshed with ROOT's CSG library (`RCsg`), as ROOT's viewers do.
  Meshing lives in `ShapeMesh` with a new `test_shape_mesh` test.
- `RNTupleEventSource` no longer aborts on files containing fields it does not
  display (e.g. aegir's `event_header`): each displayed collection is read
  through its own `RNTupleView`, so other fields are never reconstructed and
  need no dictionary (#35).
