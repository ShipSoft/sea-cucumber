// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) CERN for the benefit of the SHiP Collaboration
#ifndef SHIPDISP_IGEOMETRYSOURCE_H
#define SHIPDISP_IGEOMETRYSOURCE_H

// =============================================================================
//  IGeometrySource.h
//
//  Provider abstraction for detector geometry, mirroring aegir's
//  `IGeometrySource` provider pattern (builtin / GDML / GeoModel). The display
//  core asks a provider to emit shapes, or to scan names and positions, and
//  stays agnostic of the backend.
//
//  Implementations: GeoModelGeometrySource (.db), GdmlGeometrySource (.gdml)
//  and CachedGeometrySource (a display cache). Build a live-file provider with
//  MakeGeometrySource (GeometrySourceFactory.h), the one place that picks the
//  backend; callers never dispatch on the format themselves.
// =============================================================================

#include <cstddef>
#include <string>

#include "GeometryCommon.h"  // GeoEmit, GeoScan, GeoLoadOptions

namespace SHiP::display {

class IGeometrySource {
   public:
    virtual ~IGeometrySource() = default;

    /// Emit all selected shapes for this geometry through @p emit.
    /// Returns the number of shapes emitted. Throws on unrecoverable load
    /// errors (missing/corrupt geometry input).
    virtual std::size_t provide(const GeoEmit& emit) = 0;

    /// Shape-free reconnaissance: report (name, world z, z half-extent, depth)
    /// in millimetres through @p scan, without building display shapes. Live
    /// files honour the source's include/exclude/max_depth/stop_at_match and
    /// ignore max_shapes and the z window; a cache reports every shape it holds.
    /// Returns the number of volumes visited. Throws like provide().
    virtual std::size_t scan(const GeoScan& scan) = 0;

    /// One line for logs, e.g. "GDML 'files/ship.gdml'".
    virtual std::string describe() const = 0;
};

}  // namespace SHiP::display

#endif  // SHIPDISP_IGEOMETRYSOURCE_H
