<!-- SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration -->
<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
# Changelog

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
- Standalone REve event display reading the official SHiP data model (RNTuple)
  and GeoModel `.db` geometry.
- `IEventSource` / `RNTupleEventSource`: tolerant reader of the `events` ntuple
  (mcParticles, simHits, simParticles, recParticles, simResult).
- `IGeometrySource` / `GeoModelGeometrySource`: GeoModel `.db` provider mirroring
  aegir, with aegir-style DB resolution and a `SHiPGeometryService` seam.
- `GeoModelLoader`: GeoModel world -> TGeo/REve shape translation.
- TOML view config; pixi build/test/lint tasks.
- `make_web_data --inspect [depth]` (with `--inspect-match`, `--inspect-all`):
  the geometry inventory, moved from the removed REve display.

### Removed
- The ROOT REve display (`sea_cucumber` executable, `EventNavigator` and its
  dictionary, the `run` task), the geometry cache (`make_geometry_cache`,
  `GeometryCache`, `--geo-cache`, the `geo-cache` task) that only served it,
  and the REve camera-debugging views (`views/cameras.toml`, `views/debug.toml`).
  The web frontend is the display; `pixi run demo` now produces web data.
  Region keys only REve used are still parsed but have no effect.

### Fixed
- Emitted boolean shapes no longer leak their operands and matrices: sources
  emit fully-owned shape trees and callers free them with `DeleteShapeTree`
  (`~TGeoBoolNode` frees neither). Affects `.db` and GDML input alike.
- `make_web_data` no longer drops boolean volumes (`TGeoCompositeShape`) from
  `geometry.json`: `TGeoCompositeShape::MakeBuffer3D()` returns nullptr, so they
  are now meshed with ROOT's CSG library (`RCsg`), as ROOT's viewers do.
  Meshing lives in `ShapeMesh` with a new `test_shape_mesh` test.
- `RNTupleEventSource` no longer aborts on files containing fields it does not
  display (e.g. aegir's `event_header`): each displayed collection is read
  through its own `RNTupleView`, so other fields are never reconstructed and
  need no dictionary (#35).
