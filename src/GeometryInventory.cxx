// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
// =============================================================================
//  GeometryInventory.cxx -- see header.
// =============================================================================

#include "GeometryInventory.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include "GeometryCommon.h"
#include "GeometrySourceFactory.h"

namespace SHiP::display {

void PrintGeometryInventory(const std::string& geometry, int depth, const std::string& match,
                            bool all) {
    GeoLoadOptions io;
    io.max_depth = depth;
    io.stop_at_match = false;
    io.icase = true;
    io.length_scale = 1.0;  // report native millimetres
    struct Agg {
        std::size_t count = 0;
        double zlo = 1e30, zhi = -1e30;
        int minDepth = 1 << 30;
    };
    std::map<std::string, Agg> agg;
    struct Row {
        std::string name;
        double z, dz;
        int depth;
    };
    std::vector<Row> rows;

    std::regex filter;
    const bool useFilter = !match.empty();
    if (useFilter) filter = CompileNamePattern(match, true);

    double gLo = 1e30, gHi = -1e30;
    const auto inspectSrc = MakeGeometrySource(geometry, io);
    const std::size_t visited =
        inspectSrc->scan([&](const std::string& n, double z, double dz, int d) {
            if (useFilter && !std::regex_search(n, filter)) return;
            auto& a = agg[n];
            ++a.count;
            a.minDepth = std::min(a.minDepth, d);
            const double half = (dz >= 0) ? dz : 0.0;
            a.zlo = std::min(a.zlo, z - half);
            a.zhi = std::max(a.zhi, z + half);
            if (dz >= 0) {
                gLo = std::min(gLo, z - dz);
                gHi = std::max(gHi, z + dz);
            }
            if (all) rows.push_back({n, z, dz, d});
        });

    std::cout << "\n=== geometry inventory: " << inspectSrc->describe() << " (depth <= " << depth
              << ", " << visited << " volumes visited";
    if (useFilter) std::cout << ", filter \"" << match << "\"";
    std::cout << ") ===\n"
              << "  copy a name (or a wildcard over it) into a region's `exclude` to hide "
                 "it\n\n";

    if (all) {
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.z < b.z; });
        std::printf("%-56s %5s %12s %12s %12s\n", "volume", "depth", "z centre", "z min", "z max");
        for (const auto& r : rows) {
            if (r.dz >= 0) {
                std::printf("%-56s %5d %12.1f %12.1f %12.1f\n", r.name.substr(0, 56).c_str(),
                            r.depth, r.z, r.z - r.dz, r.z + r.dz);
            } else {
                std::printf("%-56s %5d %12.1f %12s %12s\n", r.name.substr(0, 56).c_str(), r.depth,
                            r.z, "?", "?");
            }
        }
    } else {
        // Aggregated: one row per distinct NAME, which is what you actually
        // need in order to write an `exclude` pattern.
        std::vector<std::pair<std::string, Agg>> list(agg.begin(), agg.end());
        std::sort(list.begin(), list.end(),
                  [](const auto& a, const auto& b) { return a.second.zlo < b.second.zlo; });
        std::printf("%-56s %8s %5s %12s %12s\n", "volume name", "count", "depth", "z min", "z max");
        for (const auto& [name, a] : list) {
            std::printf("%-56s %8zu %5d %12.1f %12.1f\n", name.substr(0, 56).c_str(), a.count,
                        a.minDepth, a.zlo, a.zhi);
        }
        std::cout << "\n  " << list.size() << " distinct volume names ("
                  << "--inspect-all lists every instance)\n";
    }
    if (gHi > gLo) {
        std::cout << "  overall measured z span: [" << gLo << ", " << gHi << "] mm\n";
    }
    std::cout << std::endl;
}

}  // namespace SHiP::display
