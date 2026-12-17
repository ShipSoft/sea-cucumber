// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) CERN for the benefit of the SHiP Collaboration
// =============================================================================
//  GdmlGeometrySource.cxx -- GDML -> TGeo -> emitted shapes (see header).
//
//  Build dependency: ROOT Geom + Gdml (already required by sea_cucumber_core).
//
//  Two ROOT behaviours shape this file:
//
//   1. Constructing a TGeoManager DELETES the current gGeoManager, and a
//      TGeoManager's destructor deletes every shape registered with it. Shapes
//      the caller already holds are registered there, so a naive
//      TGeoManager::Import would free them under the caller's feet. We park
//      gGeoManager while parsing and restore it afterwards, and keep our own
//      manager alive privately for the process lifetime.
//
//   2. TGeoManager::Import only recognises GDML by a literal ".gdml" in the
//      path. We drive TGDMLParse directly, so a GDML file detected by content
//      (e.g. "detector.xml") loads too.
// =============================================================================

#include "GdmlGeometrySource.h"

#include <TGDMLParse.h>
#include <TGeoArb8.h>
#include <TGeoBBox.h>
#include <TGeoBoolNode.h>
#include <TGeoCompositeShape.h>
#include <TGeoCone.h>
#include <TGeoEltu.h>
#include <TGeoHalfSpace.h>
#include <TGeoHype.h>
#include <TGeoManager.h>
#include <TGeoMatrix.h>
#include <TGeoNode.h>
#include <TGeoPara.h>
#include <TGeoParaboloid.h>
#include <TGeoPcon.h>
#include <TGeoPgon.h>
#include <TGeoScaledShape.h>
#include <TGeoShape.h>
#include <TGeoShapeAssembly.h>
#include <TGeoSphere.h>
#include <TGeoTorus.h>
#include <TGeoTrd1.h>
#include <TGeoTrd2.h>
#include <TGeoTube.h>
#include <TGeoVolume.h>
#include <TGeoXtru.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <stdexcept>
#include <typeinfo>
#include <utility>
#include <vector>

namespace SHiP::display {

namespace {

// -----------------------------------------------------------------------------
//  Small helpers
// -----------------------------------------------------------------------------

// Copy of @p m with its translation multiplied by @p f (rotation, including any
// reflection, is dimensionless and kept as-is). A null matrix means identity.
TGeoHMatrix scaledTranslation(const TGeoMatrix* m, double f) {
    TGeoHMatrix out = m ? TGeoHMatrix(*m) : TGeoHMatrix();
    const Double_t* t = out.GetTranslation();
    Double_t st[3] = {t[0] * f, t[1] * f, t[2] * f};
    out.SetTranslation(st);
    return out;
}

// Shapes CloneScaledShape refused on purpose (and said why). The walk uses it
// so a deliberate refusal isn't reported a second time as "unsupported".
std::size_t gRefusals = 0;

void warnOnce(const std::string& what) {
    static std::set<std::string> warned;
    ++gRefusals;
    if (warned.insert(what).second) {
        std::cerr << "[GdmlGeometrySource] " << what << " -- volumes using it are skipped\n";
    }
}

void warnUnsupportedOnce(const TGeoShape* s) {
    static std::set<std::string> warned;
    const std::string type = s ? s->ClassName() : "<null>";
    if (warned.insert(type).second) {
        std::cerr << "[GdmlGeometrySource] cannot draw TGeo shape '" << type
                  << "' -- volumes using it are skipped\n";
    }
}

using Diag = std::array<double, 3>;  // a diagonal scale, one factor per axis

bool isUniform(const Diag& k) {
    const double tol = 1e-12 * std::max({std::abs(k[0]), std::abs(k[1]), std::abs(k[2])});
    return std::abs(k[0] - k[1]) <= tol && std::abs(k[0] - k[2]) <= tol;
}

bool mirrors(const Diag& k) { return k[0] * k[1] * k[2] < 0; }

TGeoShape* cloneDiag(const TGeoShape* s, const Diag& k);

// The scale an operand placed with rotation @p R (row-major) sees when its
// boolean is scaled by diag(@p k): S (R p + t) = R (R^T S R) p + S t. That is a
// TGeoScale on the operand only if R^T S R is diagonal -- always for a uniform
// scale, and for any scale when R just permutes / flips the axes.
bool scaleInOperandFrame(const Double_t* R, const Diag& k, Diag& out) {
    const double tol = 1e-9 * std::max({std::abs(k[0]), std::abs(k[1]), std::abs(k[2])});
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            double a = 0.0;
            for (int l = 0; l < 3; ++l) a += R[3 * l + i] * k[l] * R[3 * l + j];
            if (i == j) {
                out[i] = a;
            } else if (std::abs(a) > tol) {
                return false;
            }
        }
    }
    return true;
}

// One boolean operand scaled by diag(@p k): a new shape and a new placement.
bool cloneOperand(const TGeoShape* shape, const TGeoMatrix* m, const Diag& k, TGeoShape*& outShape,
                  TGeoHMatrix*& outMatrix) {
    TGeoHMatrix placed = m ? TGeoHMatrix(*m) : TGeoHMatrix();
    Diag kop{};
    if (!scaleInOperandFrame(placed.GetRotationMatrix(), k, kop)) {
        warnOnce("<scaledSolid> with a non-uniform scale around a boolean with a rotated operand");
        return false;
    }
    outShape = cloneDiag(shape, kop);
    if (!outShape) return false;
    if (const auto* sc = dynamic_cast<const TGeoScaledShape*>(outShape)) {
        // A mirrored operand meshes inside out and breaks the CSG step.
        const Double_t* q = sc->GetScale()->GetScale();
        if (mirrors({q[0], q[1], q[2]})) {
            warnOnce("boolean with a mirrored (negative-scale) operand");
            DeleteShapeTree(outShape);
            outShape = nullptr;
            return false;
        }
    }
    const Double_t* t = placed.GetTranslation();
    const Double_t st[3] = {t[0] * k[0], t[1] * k[1], t[2] * k[2]};
    placed.SetTranslation(st);
    outMatrix = new TGeoHMatrix(placed);
    return true;
}

// Rebuild a boolean scaled by diag(@p k): scaled operands, scaled placements,
// and a bare TGeoCompositeShape on top -- never a scale wrapper around a
// boolean, which nothing downstream can mesh. Free the result with
// DeleteShapeTree: an operand may wrap a borrowed shape (see cloneDiag).
TGeoShape* cloneComposite(const TGeoCompositeShape* c, const Diag& k) {
    const TGeoBoolNode* node = c->GetBoolNode();
    if (!node) return nullptr;
    if (mirrors(k)) {
        // Mirroring every operand would turn them inside out for the CSG step.
        // Only a mirroring <scaledSolid> lands here. A mirrored placement (a
        // <physvol> with a negative <scale>, which is how ROOT's GDML writer
        // exports a reflection) is part of the node matrix, applied after the
        // CSG step, so such a boolean is drawn. If a mirroring <scaledSolid>
        // ever shows up, the fix is to fold |k| here and move the sign into
        // the emitted placement.
        warnOnce("<scaledSolid> with a negative scale around a boolean");
        return nullptr;
    }
    TGeoShape* left = nullptr;
    TGeoShape* right = nullptr;
    TGeoHMatrix* lm = nullptr;
    TGeoHMatrix* rm = nullptr;
    const bool ok = cloneOperand(node->GetLeftShape(), node->GetLeftMatrix(), k, left, lm) &&
                    cloneOperand(node->GetRightShape(), node->GetRightMatrix(), k, right, rm);

    TGeoBoolNode* out = nullptr;
    if (ok) {
        switch (node->GetBooleanOperator()) {
            case TGeoBoolNode::kGeoUnion:
                out = new TGeoUnion(left, right, lm, rm);
                break;
            case TGeoBoolNode::kGeoIntersection:
                out = new TGeoIntersection(left, right, lm, rm);
                break;
            case TGeoBoolNode::kGeoSubtraction:
                out = new TGeoSubtraction(left, right, lm, rm);
                break;
            default:
                break;
        }
    }
    if (!out) {
        DeleteShapeTree(left);
        DeleteShapeTree(right);
        delete lm;
        delete rm;
        return nullptr;
    }
    return new TGeoCompositeShape("", out);
}

TGeoShape* cloneXtru(const TGeoXtru* x, double f) {
    const Int_t nv = x->GetNvert();
    const Int_t nz = x->GetNz();
    if (nv < 3 || nz < 2) return nullptr;
    std::vector<Double_t> xv(nv), yv(nv);
    for (Int_t i = 0; i < nv; ++i) {
        xv[i] = x->GetX(i) * f;
        yv[i] = x->GetY(i) * f;
    }
    auto* out = new TGeoXtru(nz);
    if (!out->DefinePolygon(nv, xv.data(), yv.data())) {
        delete out;
        return nullptr;
    }
    // Section scale factors are dimensionless; offsets and z are lengths.
    for (Int_t iz = 0; iz < nz; ++iz) {
        out->DefineSection(iz, x->GetZ(iz) * f, x->GetXOffset(iz) * f, x->GetYOffset(iz) * f,
                           x->GetScale(iz));
    }
    return out;
}

// -----------------------------------------------------------------------------
//  Extents
// -----------------------------------------------------------------------------

// World z centre / half-extent of a volume's box (TGeo length units).
bool worldZExtent(const TGeoVolume* v, const TGeoHMatrix& toWorld, double& zc, double& dz) {
    return v && WorldZExtent(v->GetShape(), toWorld, zc, dz);
}

// An assembly's box is derived from its daughters; make sure it is current
// before anyone reads it.
void ensureAssemblyBBox(const TGeoVolume* v) {
    if (v && v->IsAssembly() && v->GetShape()) v->GetShape()->ComputeBBox();
}

// -----------------------------------------------------------------------------
//  Emitting walk -- the same options as GeoModelLoader.cxx's walk(), with
//  deliberate differences; keep them when changing either side:
//    * an include match on an <assembly> is handed down to its contents
//      (GeoModel has no assemblies);
//    * opt.icase is honoured here; the GeoModel walk always matches case-
//      sensitively (only its scan uses icase);
//    * assemblies don't count as a depth level (see the header).
// -----------------------------------------------------------------------------
struct WalkState {
    const std::vector<std::regex>& include;
    const std::vector<std::regex>& exclude;
    const GeoLoadOptions& opt;
    const GeoEmit& emit;
    double toMm;      // TGeo length unit -> mm
    double outScale;  // TGeo length unit -> emitted unit (mm * length_scale)
    std::size_t emitted = 0;
    std::size_t visited = 0;
    std::size_t pruned = 0;
    bool capped = false;
};

// @p inherited: the parent was an assembly that matched `include`, so its
// children count as matched too (an assembly is the GDML way of naming a
// subsystem envelope that has no solid of its own).
void walk(const TGeoVolume* vol, const TGeoHMatrix& parentToWorld, int depth, bool inherited,
          WalkState& st) {
    if (!vol || st.capped) return;
    if (st.opt.max_depth >= 0 && depth > st.opt.max_depth) return;

    const Int_t nChild = vol->GetNdaughters();
    for (Int_t i = 0; i < nChild; ++i) {
        if (st.emitted >= st.opt.max_shapes) {
            if (!st.capped) {
                std::cerr << "[GdmlGeometrySource] hit max_shapes=" << st.opt.max_shapes
                          << " -- stopping (tighten include/exclude regexes)\n";
                st.capped = true;
            }
            return;
        }

        const TGeoNode* node = vol->GetNode(i);
        const TGeoVolume* child = node ? node->GetVolume() : nullptr;
        if (!child) continue;
        TGeoHMatrix childToWorld(parentToWorld);
        childToWorld.Multiply(node->GetMatrix());

        const std::string name = child->GetName();
        const bool assembly = child->IsAssembly();
        ++st.visited;

        // Cheap z gate first, exactly as the GeoModel walk: a volume whose
        // bounding box misses the window cannot contain anything inside it,
        // so the whole subtree is pruned. Assemblies are never pruned by box
        // (their box is derived, and they are cheap to walk through).
        bool inZ = true;
        if (st.opt.use_z_window) {
            double zc = 0, dz = 0;
            if (!assembly && worldZExtent(child, childToWorld, zc, dz)) {
                zc *= st.toMm;
                dz *= st.toMm;
                if (zc + dz < st.opt.z_window_min || zc - dz > st.opt.z_window_max) {
                    ++st.pruned;
                    continue;  // skip this volume AND its whole subtree
                }
            }
            const double zOrigin = childToWorld.GetTranslation()[2] * st.toMm;
            inZ = (zOrigin >= st.opt.z_window_min && zOrigin <= st.opt.z_window_max);
        }

        const bool incl = inherited || st.include.empty() || MatchesAnyPattern(name, st.include);
        const bool excl = !st.exclude.empty() && MatchesAnyPattern(name, st.exclude);
        if (excl) continue;  // prune: neither emit nor descend into the subtree

        if (assembly) {
            // Nothing to draw; walk through, handing the match down. Same
            // depth: an assembly only groups volumes, so it doesn't use up a
            // level (see the header).
            walk(child, childToWorld, depth, incl, st);
            continue;
        }

        if (incl && inZ) {
            const std::size_t refusalsBefore = gRefusals;
            TGeoShape* shape = CloneScaledShape(child->GetShape(), st.outScale);
            if (shape) {
                const TGeoHMatrix global = scaledTranslation(&childToWorld, st.outScale);
                st.emit(name + "#" + std::to_string(i), shape, global, depth);
                ++st.emitted;
            } else if (gRefusals == refusalsBefore) {
                warnUnsupportedOnce(child->GetShape());  // not already explained
            }
            if (st.opt.stop_at_match) continue;  // envelope: don't descend
        }
        walk(child, childToWorld, depth + 1, false, st);
    }
}

// -----------------------------------------------------------------------------
//  Shape-free scan -- GeoModelLoader.cxx's scanWalk(), except that a volume's
//  z is the centre of its bounding box rather than its origin (so [z-dz, z+dz]
//  is the true span, also for assemblies and off-centre booleans), and that
//  assemblies don't count as a depth level.
// -----------------------------------------------------------------------------
void scanWalk(const TGeoVolume* vol, const TGeoHMatrix& parentToWorld, int depth,
              const GeoLoadOptions& opt, const std::vector<std::regex>& include,
              const std::vector<std::regex>& exclude, const GeoScan& scan, double toMm,
              std::size_t& visited) {
    if (!vol) return;
    if (opt.max_depth >= 0 && depth > opt.max_depth) return;

    const Int_t nChild = vol->GetNdaughters();
    for (Int_t i = 0; i < nChild; ++i) {
        const TGeoNode* node = vol->GetNode(i);
        const TGeoVolume* child = node ? node->GetVolume() : nullptr;
        if (!child) continue;
        TGeoHMatrix childToWorld(parentToWorld);
        childToWorld.Multiply(node->GetMatrix());
        const std::string name = child->GetName();
        ++visited;

        if (!exclude.empty() && MatchesAnyPattern(name, exclude)) continue;  // prune subtree
        const bool matched = include.empty() || MatchesAnyPattern(name, include);
        if (matched) {
            ensureAssemblyBBox(child);
            // Report the box centre (not the volume origin) so [z-dz, z+dz]
            // is the true span even for off-centre boxes such as assemblies.
            double zc = 0, dz = 0;
            if (worldZExtent(child, childToWorld, zc, dz)) {
                scan(name, zc * toMm, dz * toMm, depth);
            } else {
                scan(name, childToWorld.GetTranslation()[2] * toMm, -1.0, depth);
            }
            if (opt.stop_at_match) continue;
        }
        // Assemblies don't use up a level (see the header).
        const int childDepth = child->IsAssembly() ? depth : depth + 1;
        scanWalk(child, childToWorld, childDepth, opt, include, exclude, scan, toMm, visited);
    }
}

// -----------------------------------------------------------------------------
//  Parsed-world cache
// -----------------------------------------------------------------------------
struct GdmlHolder {
    // Owns the parsed volumes and shapes. Never read and never deleted: it is
    // kept here only so the world stays reachable (e.g. from a debugger) for
    // the process lifetime that the cache promises.
    TGeoManager* manager = nullptr;
    GdmlWorld world;
};

std::map<std::string, GdmlHolder>& gdmlCache() {
    static std::map<std::string, GdmlHolder> cache;
    return cache;
}

// Exact copy of a plain (non-boolean, non-scaled) shape with every length times
// @p f, or nullptr for types without a dedicated case.
TGeoShape* cloneUniform(const TGeoShape* s, double f) {
    if (!s) return nullptr;
    const std::type_info& t = typeid(*s);  // exact type: subclasses need their own case

    if (t == typeid(TGeoBBox)) {
        const auto* b = static_cast<const TGeoBBox*>(s);
        const Double_t* o = b->GetOrigin();
        Double_t so[3] = {o[0] * f, o[1] * f, o[2] * f};
        return new TGeoBBox(b->GetDX() * f, b->GetDY() * f, b->GetDZ() * f, so);
    }
    if (t == typeid(TGeoTube)) {
        const auto* x = static_cast<const TGeoTube*>(s);
        return new TGeoTube(x->GetRmin() * f, x->GetRmax() * f, x->GetDz() * f);
    }
    if (t == typeid(TGeoTubeSeg)) {
        const auto* x = static_cast<const TGeoTubeSeg*>(s);
        return new TGeoTubeSeg(x->GetRmin() * f, x->GetRmax() * f, x->GetDz() * f, x->GetPhi1(),
                               x->GetPhi2());
    }
    if (t == typeid(TGeoCtub)) {
        const auto* x = static_cast<const TGeoCtub*>(s);
        const Double_t* lo = x->GetNlow();  // unit normals: dimensionless
        const Double_t* hi = x->GetNhigh();
        return new TGeoCtub(x->GetRmin() * f, x->GetRmax() * f, x->GetDz() * f, x->GetPhi1(),
                            x->GetPhi2(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    }
    if (t == typeid(TGeoEltu)) {
        const auto* x = static_cast<const TGeoEltu*>(s);
        return new TGeoEltu(x->GetA() * f, x->GetB() * f, x->GetDz() * f);
    }
    if (t == typeid(TGeoHype)) {
        const auto* x = static_cast<const TGeoHype*>(s);
        return new TGeoHype(x->GetRmin() * f, x->GetStIn(), x->GetRmax() * f, x->GetStOut(),
                            x->GetDz() * f);
    }
    if (t == typeid(TGeoCone)) {
        const auto* x = static_cast<const TGeoCone*>(s);
        return new TGeoCone(x->GetDz() * f, x->GetRmin1() * f, x->GetRmax1() * f, x->GetRmin2() * f,
                            x->GetRmax2() * f);
    }
    if (t == typeid(TGeoConeSeg)) {
        const auto* x = static_cast<const TGeoConeSeg*>(s);
        return new TGeoConeSeg(x->GetDz() * f, x->GetRmin1() * f, x->GetRmax1() * f,
                               x->GetRmin2() * f, x->GetRmax2() * f, x->GetPhi1(), x->GetPhi2());
    }
    if (t == typeid(TGeoPcon)) {
        const auto* x = static_cast<const TGeoPcon*>(s);
        const Int_t nz = x->GetNz();
        auto* p = new TGeoPcon(x->GetPhi1(), x->GetDphi(), nz);
        for (Int_t i = 0; i < nz; ++i)
            p->DefineSection(i, x->GetZ(i) * f, x->GetRmin(i) * f, x->GetRmax(i) * f);
        return p;
    }
    if (t == typeid(TGeoPgon)) {
        const auto* x = static_cast<const TGeoPgon*>(s);
        const Int_t nz = x->GetNz();
        auto* p = new TGeoPgon(x->GetPhi1(), x->GetDphi(), x->GetNedges(), nz);
        for (Int_t i = 0; i < nz; ++i)
            p->DefineSection(i, x->GetZ(i) * f, x->GetRmin(i) * f, x->GetRmax(i) * f);
        return p;
    }
    if (t == typeid(TGeoTrd1)) {
        const auto* x = static_cast<const TGeoTrd1*>(s);
        return new TGeoTrd1(x->GetDx1() * f, x->GetDx2() * f, x->GetDy() * f, x->GetDz() * f);
    }
    if (t == typeid(TGeoTrd2)) {
        const auto* x = static_cast<const TGeoTrd2*>(s);
        return new TGeoTrd2(x->GetDx1() * f, x->GetDx2() * f, x->GetDy1() * f, x->GetDy2() * f,
                            x->GetDz() * f);
    }
    if (t == typeid(TGeoPara)) {
        const auto* x = static_cast<const TGeoPara*>(s);
        return new TGeoPara(x->GetX() * f, x->GetY() * f, x->GetZ() * f, x->GetAlpha(),
                            x->GetTheta(), x->GetPhi());
    }
    if (t == typeid(TGeoTrap)) {
        const auto* x = static_cast<const TGeoTrap*>(s);
        return new TGeoTrap(x->GetDz() * f, x->GetTheta(), x->GetPhi(), x->GetH1() * f,
                            x->GetBl1() * f, x->GetTl1() * f, x->GetAlpha1(), x->GetH2() * f,
                            x->GetBl2() * f, x->GetTl2() * f, x->GetAlpha2());
    }
    if (t == typeid(TGeoGtra)) {
        const auto* x = static_cast<const TGeoGtra*>(s);
        return new TGeoGtra(x->GetDz() * f, x->GetTheta(), x->GetPhi(), x->GetTwistAngle(),
                            x->GetH1() * f, x->GetBl1() * f, x->GetTl1() * f, x->GetAlpha1(),
                            x->GetH2() * f, x->GetBl2() * f, x->GetTl2() * f, x->GetAlpha2());
    }
    if (t == typeid(TGeoArb8)) {
        const auto* x = static_cast<const TGeoArb8*>(s);
        // GetVertices() is non-const in TGeo but only returns a pointer.
        const Double_t* src = const_cast<TGeoArb8*>(x)->GetVertices();
        Double_t v[16];
        for (int i = 0; i < 16; ++i) v[i] = src[i] * f;
        return new TGeoArb8(x->GetDz() * f, v);
    }
    if (t == typeid(TGeoSphere)) {
        const auto* x = static_cast<const TGeoSphere*>(s);
        return new TGeoSphere(x->GetRmin() * f, x->GetRmax() * f, x->GetTheta1(), x->GetTheta2(),
                              x->GetPhi1(), x->GetPhi2());
    }
    if (t == typeid(TGeoTorus)) {
        const auto* x = static_cast<const TGeoTorus*>(s);
        return new TGeoTorus(x->GetR() * f, x->GetRmin() * f, x->GetRmax() * f, x->GetPhi1(),
                             x->GetDphi());
    }
    if (t == typeid(TGeoParaboloid)) {
        const auto* x = static_cast<const TGeoParaboloid*>(s);
        return new TGeoParaboloid(x->GetRlo() * f, x->GetRhi() * f, x->GetDz() * f);
    }
    if (t == typeid(TGeoXtru)) {
        if (TGeoShape* out = cloneXtru(static_cast<const TGeoXtru*>(s), f)) return out;
        // fall through to the generic copy
    }

    return nullptr;  // no exact copy for this type: the caller borrows the original
}

// Copy of @p s scaled by diag(@p k). Booleans come back as bare
// TGeoCompositeShapes (see cloneComposite); scale wrappers are folded into the
// scale; everything else is an exact copy (wrapped in a TGeoScale only when the
// scale is non-uniform or mirrors) or, for types with no exact copy, the
// borrowed original wrapped in a TGeoScale (below).
TGeoShape* cloneDiag(const TGeoShape* s, const Diag& k) {
    if (!s) return nullptr;
    if (const auto* c = dynamic_cast<const TGeoCompositeShape*>(s)) return cloneComposite(c, k);
    if (const auto* sc = dynamic_cast<const TGeoScaledShape*>(s)) {
        // GDML ellipsoids, elliptical cones and <scaledSolid>s. Diagonal scales
        // commute, so fold this one into k and copy the inner shape.
        const Double_t* q = sc->GetScale()->GetScale();
        return cloneDiag(sc->GetShape(), {k[0] * q[0], k[1] * q[1], k[2] * q[2]});
    }
    const std::type_info& t = typeid(*s);
    if (t == typeid(TGeoHalfSpace) || t == typeid(TGeoShapeAssembly)) {
        return nullptr;  // infinite / no solid of its own: nothing to draw
    }
    if (isUniform(k) && k[0] > 0) {
        if (TGeoShape* exact = cloneUniform(s, k[0])) return exact;
    } else if (TGeoShape* base = cloneUniform(s, 1.0)) {
        return new TGeoScaledShape(base, new TGeoScale(k[0], k[1], k[2]));
    }
    // No exact copy (tessellated solids, twisted shapes, a degenerate xtru):
    // wrap the ORIGINAL, which the cached world keeps alive, and mark it
    // borrowed so DeleteShapeTree frees only the wrapper. Copying instead would
    // leak: a new TGeoTessellated builds a search structure its destructor
    // never frees (ROOT 6.40).
    MarkBorrowedShape(s);
    return new TGeoScaledShape(const_cast<TGeoShape*>(s), new TGeoScale(k[0], k[1], k[2]));
}

}  // namespace

// =============================================================================
//  Public entry points
// =============================================================================

TGeoShape* CloneScaledShape(const TGeoShape* s, double f) { return cloneDiag(s, {f, f, f}); }

GdmlWorld GetCachedGdmlWorld(const std::string& gdml_path) {
    auto& cache = gdmlCache();
    if (auto it = cache.find(gdml_path); it != cache.end()) return it->second.world;
    if (!std::filesystem::is_regular_file(gdml_path)) return {};

    // See the file header: park the caller's gGeoManager so constructing ours
    // does not delete it (and every shape registered with it). The guard puts
    // it back on every exit, exceptions included. It is declared BEFORE the
    // manager so it runs AFTER the manager is deleted on failure: TGeoManager's
    // destructor resets gGeoManager itself.
    // gGeoIdentity is saved too: the TGeoManager constructor replaces it and a
    // failed load's destructor nulls it, which would break any later TGeoBoolNode
    // built with null matrices.
    struct RestoreGeoManager {
        TGeoManager* savedManager;
        TGeoIdentity* savedIdentity;
        ~RestoreGeoManager() {
            gGeoManager = savedManager;
            gGeoIdentity = savedIdentity;
        }
    } restore{gGeoManager, gGeoIdentity};
    gGeoManager = nullptr;

    std::unique_ptr<TGeoManager> manager(new TGeoManager("sea_cucumber_gdml", gdml_path.c_str()));
    TGeoVolume* world = nullptr;
    {
        TGDMLParse parser;  // reads gGeoManager's default units in its ctor
        world = parser.GDMLReadFile(gdml_path.c_str());
    }

    GdmlWorld out;
    if (world) {
        manager->SetTopVolume(world);
        // "nv": no voxels -- nothing here navigates. CheckGeometry() still runs,
        // fixing run-time shapes and computing assembly boxes.
        manager->CloseGeometry("nv");
        out.world = world;
        // TGDMLParse converts every length into the process-wide default unit.
        out.mm_per_unit = (TGeoManager::GetDefaultUnits() == TGeoManager::kG4Units) ? 1.0 : 10.0;
        cache.emplace(gdml_path, GdmlHolder{manager.get(), out});
        manager.release();  // owned by the cache for the process lifetime
    }
    return out;
}

std::size_t WalkGdmlWorld(const GdmlWorld& world, const GeoLoadOptions& opt, const GeoEmit& emit) {
    if (!world.world) throw std::runtime_error("GdmlGeometrySource: null world volume");

    const auto incl = CompileNamePatterns(opt.include, opt.icase);
    const auto excl = CompileNamePatterns(opt.exclude, opt.icase);
    WalkState st{incl, excl, opt, emit, world.mm_per_unit, world.mm_per_unit * opt.length_scale};

    walk(world.world, TGeoHMatrix(), 0, false, st);

    if (opt.verbose && st.emitted == 0) {
        std::cerr << "[GdmlGeometrySource] 0 shapes matched out of " << st.visited
                  << " volumes visited.\n"
                     "[GdmlGeometrySource] include patterns: ";
        for (const auto& s : opt.include) std::cerr << "'" << s << "' ";
        std::cerr << "\n[GdmlGeometrySource] (empty include => match all; list the GDML "
                     "volume names with --inspect)\n";
    } else if (opt.verbose) {
        std::cout << "[GdmlGeometrySource] emitted " << st.emitted << " shapes (" << st.visited
                  << " volumes visited, " << st.pruned << " subtrees pruned by z)\n";
    }
    return st.emitted;
}

std::size_t LoadGdml(const std::string& gdml_path, const GeoLoadOptions& opt, const GeoEmit& emit) {
    const GdmlWorld w = GetCachedGdmlWorld(gdml_path);
    if (!w.world) {
        throw std::runtime_error("GdmlGeometrySource: cannot open/parse GDML '" + gdml_path + "'");
    }
    return WalkGdmlWorld(w, opt, emit);
}

std::size_t ScanGdml(const std::string& gdml_path, const GeoLoadOptions& opt, const GeoScan& scan) {
    const GdmlWorld w = GetCachedGdmlWorld(gdml_path);
    if (!w.world) {
        throw std::runtime_error("GdmlGeometrySource: cannot open/parse GDML '" + gdml_path + "'");
    }
    const auto incl = CompileNamePatterns(opt.include, opt.icase);
    const auto excl = CompileNamePatterns(opt.exclude, opt.icase);
    std::size_t visited = 0;
    scanWalk(w.world, TGeoHMatrix(), 0, opt, incl, excl, scan, w.mm_per_unit, visited);
    return visited;
}

GdmlGeometrySource::GdmlGeometrySource(std::string gdmlFile, GeoLoadOptions opt)
    : gdmlFile_(std::move(gdmlFile)),
      resolved_(ResolveGeometryPath(gdmlFile_)),
      opt_(std::move(opt)) {}

std::size_t GdmlGeometrySource::provide(const GeoEmit& emit) {
    return LoadGdml(resolved_, opt_, emit);
}

std::size_t GdmlGeometrySource::scan(const GeoScan& scan) {
    return ScanGdml(resolved_, opt_, scan);
}

std::string GdmlGeometrySource::describe() const { return "GDML '" + resolved_ + "'"; }

}  // namespace SHiP::display
