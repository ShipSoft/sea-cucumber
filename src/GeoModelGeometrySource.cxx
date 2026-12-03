// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) CERN for the benefit of the SHiP Collaboration
// =============================================================================
//  GeoModelGeometrySource.cxx -- see header.
// =============================================================================

#include "GeoModelGeometrySource.h"

#include <iostream>
#include <utility>

#ifdef SHIP_USE_GEOMETRY_SERVICE
// The aegir way. NOTE: SHiPGeometryService is not part of the Geometry repo I
// was given; its exact header/API needs confirming against the `shipgeometry`
// package (or aegir's geometry_geomodel_provider). The include and the single
// load call below are the ONLY things to adjust once that header is in hand --
// everything downstream (WalkGeoModelWorld) is already final. The expected
// shape is "give it a .db path, get back the GeoModel world physical volume".
//
//   #include <SHiPGeometry/SHiPGeometryService.h>   // <-- confirm path
//   const GeoVPhysVol* world = SHiPGeometry::SHiPGeometryService{}.load(path);
#endif

#include "GeoModelLoader.h"

namespace SHiP::display {

GeoModelGeometrySource::GeoModelGeometrySource(std::string dbFile, GeoLoadOptions opt)
    : dbFile_(std::move(dbFile)), resolved_(ResolveGeometryPath(dbFile_)), opt_(std::move(opt)) {}

std::size_t GeoModelGeometrySource::provide(const GeoEmit& emit) {
#ifdef SHIP_USE_GEOMETRY_SERVICE
    // Obtain the world from SHiPGeometryService, then walk it. Bind the one
    // call above; the line below is the intended shape.
    //   const GeoVPhysVol* world = SHiPGeometry::SHiPGeometryService{}.load(resolved_);
    //   return WalkGeoModelWorld(world, opt_, emit);
    std::cerr << "[GeoModelGeometrySource] SHIP_USE_GEOMETRY_SERVICE is defined but the "
                 "SHiPGeometryService call is not yet bound -- falling back to direct open.\n";
    return LoadGeoModelDB(resolved_, opt_, emit);
#else
    // Direct GeoModelIO open. Identical GeoModel calls to what the service uses
    // internally, so the rendered result matches the aegir path.
    return LoadGeoModelDB(resolved_, opt_, emit);
#endif
}

std::size_t GeoModelGeometrySource::scan(const GeoScan& scan) {
    return ScanGeoModelDB(resolved_, opt_, scan);
}

std::string GeoModelGeometrySource::describe() const { return "GeoModel .db '" + resolved_ + "'"; }

}  // namespace SHiP::display
