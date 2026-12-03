// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) CERN for the benefit of the SHiP Collaboration
#ifndef SHIPDISP_GEOMETRYSOURCEFACTORY_H
#define SHIPDISP_GEOMETRYSOURCEFACTORY_H

// =============================================================================
//  GeometrySourceFactory.h
//
//  One place that turns a `--geometry <file>` argument into the right
//  IGeometrySource, so the tools never hard-code a backend:
//
//    GeoModel SQLite  (.db)    -> GeoModelGeometrySource
//    GDML             (.gdml)  -> GdmlGeometrySource
//
//  The format is chosen by extension first (.gdml / .db / .sqlite, case
//  insensitive) and, for anything else, by sniffing the file's first bytes
//  ("SQLite format 3" vs an XML document). Unknown files default to GeoModel,
//  which keeps the historical behaviour and its error message.
//
//  The path is resolved once, here (ResolveGeometryPath: absolute as-is, then
//  the CWD, then $SHIPGEOMETRY_ROOT/share/geometry/), and the file is sniffed
//  once, here. This is the only place that dispatches on the format: callers
//  use the returned source's provide() / scan() / describe().
// =============================================================================

#include <memory>
#include <string>

#include "GeometryCommon.h"  // GeoLoadOptions
#include "IGeometrySource.h"

namespace SHiP::display {

enum class GeometryFormat { GeoModelDb, Gdml };

/// Decide the format of @p path (see header comment). Does not resolve the
/// path. Exposed for tests; tools should call MakeGeometrySource.
GeometryFormat DetectGeometryFormat(const std::string& path);

/// Build the provider for @p file (bare name or path, .db or .gdml).
std::unique_ptr<IGeometrySource> MakeGeometrySource(const std::string& file, GeoLoadOptions opt);

}  // namespace SHiP::display

#endif  // SHIPDISP_GEOMETRYSOURCEFACTORY_H
