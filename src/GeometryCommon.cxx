// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
// =============================================================================
//  GeometryCommon.cxx -- see header.
// =============================================================================

#include "GeometryCommon.h"

#include <TGeoBBox.h>
#include <TGeoBoolNode.h>
#include <TGeoCompositeShape.h>
#include <TGeoManager.h>
#include <TGeoMatrix.h>
#include <TGeoScaledShape.h>
#include <TGeoShape.h>
#include <TObjArray.h>

#include <cmath>
#include <cstdlib>  // std::getenv
#include <filesystem>
#include <iostream>
#include <unordered_set>

namespace SHiP::display {

std::regex CompileNamePattern(const std::string& pattern, bool icase) {
    const auto flags =
        icase ? (std::regex::ECMAScript | std::regex::icase) : std::regex::ECMAScript;
    try {
        return std::regex(pattern, flags);
    } catch (const std::regex_error&) {
        // Not a regex -- treat it as a glob ("*ms*" -> ".*ms.*").
        std::string re;
        re.reserve(pattern.size() * 2);
        for (const char ch : pattern) {
            switch (ch) {
                case '*':
                    re += ".*";
                    break;
                case '?':
                    re += '.';
                    break;
                case '.':
                case '+':
                case '(':
                case ')':
                case '[':
                case ']':
                case '{':
                case '}':
                case '^':
                case '$':
                case '|':
                case '\\':
                    re += '\\';
                    re += ch;
                    break;
                default:
                    re += ch;
            }
        }
        try {
            return std::regex(re, flags);
        } catch (const std::regex_error& e) {
            std::cerr << "[sea_cucumber] unusable name pattern '" << pattern << "' (" << e.what()
                      << ") -- it will match nothing\n";
            return std::regex("(?!)");  // never matches
        }
    }
}

std::vector<std::regex> CompileNamePatterns(const std::vector<std::string>& patterns, bool icase) {
    std::vector<std::regex> out;
    out.reserve(patterns.size());
    for (const auto& s : patterns) out.emplace_back(CompileNamePattern(s, icase));
    return out;
}

bool MatchesAnyPattern(const std::string& name, const std::vector<std::regex>& patterns) {
    for (const auto& p : patterns) {
        if (std::regex_search(name, p)) return true;
    }
    return false;
}

std::string ResolveGeometryPath(const std::string& file) {
    namespace fs = std::filesystem;
    if (!file.empty() && file.front() == '/') return file;  // absolute
    if (fs::is_regular_file(file)) return file;             // CWD

    if (const char* root = std::getenv("SHIPGEOMETRY_ROOT")) {
        const fs::path cand = fs::path(root) / "share" / "geometry" / file;
        if (fs::is_regular_file(cand)) return cand.string();
    }
    return file;  // unchanged -> the caller's open emits the not-found error
}

bool WorldZExtent(const TGeoShape* shape, const TGeoHMatrix& toWorld, double& zc, double& dz) {
    const auto* bb = dynamic_cast<const TGeoBBox*>(shape);
    if (!bb) return false;
    const double dx = bb->GetDX(), dy = bb->GetDY(), dzl = bb->GetDZ();
    if (!(std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dzl))) return false;
    if (dx < 0 || dy < 0 || dzl < 0) return false;  // run-time/undefined shape
    Double_t o[3] = {0, 0, 0};
    if (const Double_t* org = bb->GetOrigin()) {
        o[0] = org[0];
        o[1] = org[1];
        o[2] = org[2];
    }
    Double_t w[3];
    toWorld.LocalToMaster(o, w);
    const Double_t* R = toWorld.GetRotationMatrix();  // row-major 3x3
    zc = w[2];
    dz = std::abs(R[6]) * dx + std::abs(R[7]) * dy + std::abs(R[8]) * dzl;
    return true;
}

namespace {
std::unordered_set<const TGeoShape*>& borrowedShapes() {
    static std::unordered_set<const TGeoShape*> borrowed;
    return borrowed;
}

void deleteMatrix(TGeoMatrix* m) {
    if (!m || m == gGeoIdentity) return;
    if (m->IsRegistered() && gGeoManager) {
        // ~TGeoMatrix would do this too, but with a warning for every matrix.
        // Only clear the flag if it really was in this manager's list, so a
        // mismatch (another manager current) still gets ROOT's warning.
        if (gGeoManager->GetListOfMatrices()->Remove(m)) {
            m->ResetBit(TGeoMatrix::kGeoRegistered);
        }
    }
    delete m;
}
}  // namespace

void MarkBorrowedShape(const TGeoShape* shape) {
    if (shape) borrowedShapes().insert(shape);
}

void DeleteShapeTree(TGeoShape* shape) {
    if (!shape || borrowedShapes().count(shape)) return;
    if (auto* c = dynamic_cast<TGeoCompositeShape*>(shape)) {
        TGeoShape* left = nullptr;
        TGeoShape* right = nullptr;
        TGeoMatrix* lm = nullptr;
        TGeoMatrix* rm = nullptr;
        if (TGeoBoolNode* node = c->GetBoolNode()) {
            left = node->GetLeftShape();
            right = node->GetRightShape();
            lm = node->GetLeftMatrix();
            rm = node->GetRightMatrix();
        }
        delete c;  // deletes the TGeoBoolNode, and nothing below it
        DeleteShapeTree(left);
        if (right != left) DeleteShapeTree(right);
        deleteMatrix(lm);
        if (rm != lm) deleteMatrix(rm);
        return;
    }
    if (auto* sc = dynamic_cast<TGeoScaledShape*>(shape)) {
        TGeoShape* inner = sc->GetShape();
        TGeoScale* scale = sc->GetScale();
        delete sc;  // ~TGeoScaledShape frees neither
        DeleteShapeTree(inner);
        deleteMatrix(scale);
        return;
    }
    delete shape;
}

}  // namespace SHiP::display
