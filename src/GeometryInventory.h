// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef SHIPDISP_GEOMETRYINVENTORY_H
#define SHIPDISP_GEOMETRYINVENTORY_H

// =============================================================================
//  GeometryInventory.h -- `make_web_data --inspect`: list a geometry file's
//  volumes (name, count, depth, z span) from the shape-free scan, so view
//  configs and region windows can be written from fact rather than assumption.
//  Works on .db and .gdml alike (via MakeGeometrySource).
// =============================================================================

#include <string>

namespace SHiP::display {

/// Print the inventory of @p geometry to stdout, down to @p depth. @p match
/// (regex or glob, case-insensitive) filters names when non-empty. By default
/// one row per distinct name; @p all lists every instance instead.
/// Throws like IGeometrySource::scan() if the file can't be read.
void PrintGeometryInventory(const std::string& geometry, int depth, const std::string& match,
                            bool all);

}  // namespace SHiP::display

#endif  // SHIPDISP_GEOMETRYINVENTORY_H
