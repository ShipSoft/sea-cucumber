// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef SHIPDISP_GEOMETRYCOMMON_H
#define SHIPDISP_GEOMETRYCOMMON_H

// =============================================================================
//  GeometryCommon.h
//
//  Types and helpers shared by every geometry backend (GeoModel .db, GDML) and
//  by their callers, so none of them has to include another backend's header
//  to get them:
//
//    * GeoLoadOptions -- what to select and how to scale it;
//    * GeoEmit / GeoScan -- the provide() and scan() callbacks;
//    * CompileNamePattern(s) / MatchesAnyPattern -- regex-or-glob name matching;
//    * ResolveGeometryPath -- the aegir file-lookup convention;
//    * WorldZExtent -- a placed shape's world z span, for scans;
//    * DeleteShapeTree -- frees an emitted shape, booleans included.
//
//  Nothing here depends on GeoModel. The only ROOT types are forward-declared.
// =============================================================================

#include <cstddef>
#include <functional>
#include <regex>
#include <string>
#include <vector>

class TGeoShape;
class TGeoHMatrix;

namespace SHiP::display {

struct GeoLoadOptions {
    // ECMAScript regexes.  A volume is a candidate iff it matches at least
    // one `include` pattern (or `include` is empty, which means MATCH ALL --
    // note this differs from the prototype's TOML, where empty meant "load
    // nothing"; match-all is the friendlier default for a general display).
    std::vector<std::string> include;
    // Optional veto: a volume matching any `exclude` pattern is dropped even
    // if it matched `include`.  Handy to blacklist a dense subsystem.
    std::vector<std::string> exclude;

    // Traversal depth cap (root world = depth 0).  -1 = unlimited.
    int max_depth = -1;

    // If true, a matched volume is emitted and NOT descended into (envelope
    // behaviour -- what you almost always want for dense subsystems).  If
    // false, matched volumes are emitted AND their children still visited.
    bool stop_at_match = true;

    // Hard cap on emitted shapes; loading stops once reached (with a warning
    // to std::cerr).  Guards against an over-broad include pattern melting
    // the web client.
    std::size_t max_shapes = 200000;

    // If true, print the first handful of volume names encountered when the
    // include pattern matches nothing -- the same diagnostic the prototype
    // prints, so it's obvious what to put in the regex.
    bool verbose = true;

    // Optional z gate (millimetres, GeoModel world frame). When enabled, only
    // volumes whose origin lies inside [z_window_min, z_window_max] are
    // CONVERTED and emitted; the walk still descends through volumes outside
    // it, because a parent envelope may sit at z~0 while its children are far
    // downstream. On a ~1M-volume geometry this is the difference between
    // building a million TGeoShapes and building a few thousand.
    // Match volume names case-insensitively (geometries are inconsistent about
    // capitalisation, e.g. "neutrino_detector" vs "NeutrinoDetector").
    bool icase = false;

    bool use_z_window = false;
    double z_window_min = 0.0;
    double z_window_max = 0.0;

    // Length scale applied to every emitted dimension and translation, in
    // mm/scene-unit. The display sets this to its single mm->scene factor
    // (e.g. 0.01) so geometry shares one uniform scale with the hits and no
    // per-element rescaling happens at render time. Default 1.0 = native mm.
    double length_scale = 1.0;
};

// Callback signature.  `shape` is a TGeoShape tree built for this emit, with
// lengths in mm * length_scale; OWNERSHIP IS TRANSFERRED to the callback, which
// frees it with DeleteShapeTree (plain `delete` leaks a boolean's operands, and
// freeing the nodes by hand would also free borrowed shapes the tree may wrap,
// see MarkBorrowedShape).
// `global` is the volume's transform in the same units.  `name` is the
// logical-volume name with a copy index suffix appended for uniqueness.
// `depth` is the tree depth (the world's children are at 0).
using GeoEmit = std::function<void(const std::string& name, TGeoShape* shape,
                                   const TGeoHMatrix& global, int depth)>;

// Shape-free scan callback: one call per reported volume with its world z
// centre (mm), z half-extent (mm, or -1 when it can't be measured) and depth.
// See IGeometrySource::scan().
using GeoScan = std::function<void(const std::string& name, double z_mm, double dz_mm, int depth)>;

// Compile a volume-name pattern.
//
// Patterns are ECMAScript regexes, matched as substrings (so "ms" already means
// "contains ms"). If a pattern is NOT a valid regex -- the common case being
// glob syntax like "*ms*", where a leading '*' is a regex error -- it is
// translated from glob (* -> .*, ? -> .) and compiled again. That way both
// styles work and neither surprises the user.
std::regex CompileNamePattern(const std::string& pattern, bool icase = true);

// Compile every pattern in @p patterns with CompileNamePattern.
std::vector<std::regex> CompileNamePatterns(const std::vector<std::string>& patterns, bool icase);

// True if @p name matches (regex_search) at least one of @p patterns.
bool MatchesAnyPattern(const std::string& name, const std::vector<std::regex>& patterns);

// Resolve a geometry file (.db, .gdml, ...) the aegir way: absolute -> as-is;
// else CWD; else $SHIPGEOMETRY_ROOT/share/geometry/<file>. Returns @p file
// unchanged if nothing matched, so the caller's open emits the not-found error.
std::string ResolveGeometryPath(const std::string& file);

// World-frame z centre and z half-extent of @p shape's bounding box placed with
// @p toWorld, in the shape's own length unit. Uses the box origin, so off-centre
// boxes (booleans, assemblies, asymmetric pcons) are handled, and the rotation,
// so a tilted box reports its true z span. Returns false if the shape has no
// usable box (null, run-time or not a TGeoBBox).
bool WorldZExtent(const TGeoShape* shape, const TGeoHMatrix& toWorld, double& zc, double& dz);

// Free a shape handed to a GeoEmit callback, and everything under it.
//
// `delete shape` is not enough for booleans: ~TGeoCompositeShape deletes its
// TGeoBoolNode, but ~TGeoBoolNode leaves the operand shapes and matrices
// alone, and ~TGeoScaledShape leaves its inner shape and TGeoScale alone. Every
// source builds the emitted tree for that emit, apart from borrowed shapes it
// may wrap (see below), so this frees all of it except gGeoIdentity and borrowed
// shapes, unregistering matrices quietly first. Call it with the same gGeoManager
// current as when the tree was built: registered matrices are removed from the
// current manager's list.
void DeleteShapeTree(TGeoShape* shape);

// Mark @p shape as borrowed: it belongs to a geometry that lives for the whole
// process (e.g. a cached GDML world) and may appear inside emitted trees,
// which DeleteShapeTree then leaves alone. Used where copying a shape is not
// possible without leaking (TGeoTessellated, whose destructor in ROOT 6.40
// does not free the search structure every new instance builds).
void MarkBorrowedShape(const TGeoShape* shape);

}  // namespace SHiP::display

#endif  // SHIPDISP_GEOMETRYCOMMON_H
