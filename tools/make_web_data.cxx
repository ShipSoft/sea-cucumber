// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
// =============================================================================
//  make_web_data -- produce the display files the web frontend consumes.
//
//  This is the C++ "producer" half of the ALICE-style split. It reuses the very
//  same geometry walk and event source the REve display uses, so the browser
//  shows the same data -- it only changes the OUTPUT: instead of REve elements,
//  it writes JSON.
//
//    geometry.json   tessellated meshes (vertices + triangle indices), colours
//                    and transparency resolved exactly as the REve path does
//    event_<i>.json  one file per event: hits (+ energy, pdg) and truth vertex
//    manifest.json   { nEvents, geometry, unit_mm_per_scene }
//
//  Tessellation: every TGeoShape can produce a triangle mesh through ROOT's
//  TBuffer3D (the same buffer the OpenGL viewer uses), so booleans, pcons, etc.
//  all work without special cases. We transform each mesh's vertices into the
//  world frame with the volume's matrix, and emit native millimetres -- the
//  frontend scales mm -> scene units itself (manifest.unit_mm_per_scene).
//
//  Usage:
//    make_web_data --geometry ship.db --data events.root [--view v.toml]
//                  [--out web/data] [--events all|<i>]
// =============================================================================

#include <TBuffer3D.h>
#include <TBuffer3DTypes.h>
#include <TGeoMatrix.h>
#include <TGeoShape.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ArgParse.h"
#include "GeoModelGeometrySource.h"
#include "IEventSource.h"
#include "RNTupleEventSource.h"
#include "UserConfig.h"
#include "ViewConfig.h"

namespace {

// Minimal JSON string escaping (names can contain '/', quotes are unlikely but
// handled). Avoids a JSON dependency for this write-only tool.
std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':
                o += "\\\"";
                break;
            case '\\':
                o += "\\\\";
                break;
            case '\n':
                o += "\\n";
                break;
            case '\t':
                o += "\\t";
                break;
            default:
                o += c;
        }
    }
    return o;
}

// Tessellate one shape and append its world-frame mesh to `out` as a JSON
// object. Returns false if the shape yielded no triangles.
bool writeMesh(std::ofstream& out, const std::string& name, TGeoShape* shape, const TGeoHMatrix& g,
               const std::string& colorHex, int transparency, bool first) {
    if (!shape) return false;

    // Use MakeBuffer3D(), NOT GetBuffer3D(): the latter fills a shared static
    // buffer via the geometry painter and dereferences painter/manager state
    // that a standalone shape doesn't have (it segfaults in FillBuffer3D even
    // for a plain box). MakeBuffer3D() allocates and fills its own buffer with
    // no painter dependency -- this is how extracted shapes are tessellated
    // without an active TGeoManager. We own the returned buffer.
    std::unique_ptr<TBuffer3D> buf(shape->MakeBuffer3D());
    if (!buf) return false;
    const TBuffer3D& b = *buf;
    const UInt_t nPts = b.NbPnts();
    const UInt_t nPols = b.NbPols();
    if (nPts == 0 || nPols == 0) return false;

    // Points are a flat [x0,y0,z0,x1,...] array in the shape's local frame; move
    // each into the world frame with the volume matrix.
    std::vector<double> vx;
    vx.reserve(nPts * 3);
    for (UInt_t i = 0; i < nPts; ++i) {
        Double_t local[3] = {b.fPnts[3 * i], b.fPnts[3 * i + 1], b.fPnts[3 * i + 2]};
        Double_t world[3];
        g.LocalToMaster(local, world);
        vx.push_back(world[0]);
        vx.push_back(world[1]);
        vx.push_back(world[2]);
    }

    // Triangulate. fPols is: [colour, nSegs, seg0, seg1, ..., colour, nSegs, ...].
    // A polygon's segments form a closed loop but are NOT given head-to-tail,
    // so we must reconstruct the vertex order by walking the edges as a graph:
    // each segment is an edge between two point indices, every vertex in a
    // simple polygon has exactly two incident edges, so we start anywhere and
    // follow "the neighbour we didn't just come from" until the loop closes.
    std::vector<int> idx;
    const Int_t* segs = b.fSegs;
    const Int_t* pols = b.fPols;
    UInt_t q = 0;
    for (UInt_t p = 0; p < nPols; ++p) {
        const Int_t nSeg = pols[q + 1];
        // Edges of this polygon (pairs of point indices).
        std::vector<std::pair<int, int>> edges;
        edges.reserve(nSeg);
        for (Int_t s = 0; s < nSeg; ++s) {
            const Int_t segIdx = pols[q + 2 + s];
            edges.emplace_back(segs[3 * segIdx + 1], segs[3 * segIdx + 2]);
        }
        q += 2 + nSeg;

        // Walk the edges into an ordered loop.
        std::vector<int> loop;
        loop.reserve(nSeg);
        std::vector<char> used(edges.size(), 0);
        // Start from the first edge.
        loop.push_back(edges[0].first);
        int cur = edges[0].second;
        used[0] = 1;
        loop.push_back(cur);
        for (Int_t step = 1; step < nSeg; ++step) {
            bool found = false;
            for (std::size_t e = 0; e < edges.size(); ++e) {
                if (used[e]) continue;
                int nxt = -1;
                if (edges[e].first == cur)
                    nxt = edges[e].second;
                else if (edges[e].second == cur)
                    nxt = edges[e].first;
                if (nxt >= 0) {
                    used[e] = 1;
                    cur = nxt;
                    found = true;
                    break;
                }
            }
            if (!found) break;               // open/broken polygon; stop
            if (cur == loop.front()) break;  // closed the loop
            loop.push_back(cur);
        }

        // Fan-triangulate the ordered loop, skipping degenerate triangles.
        for (std::size_t t = 1; t + 1 < loop.size(); ++t) {
            const int a = loop[0], c1 = loop[t], c2 = loop[t + 1];
            if (a == c1 || c1 == c2 || a == c2) continue;
            idx.push_back(a);
            idx.push_back(c1);
            idx.push_back(c2);
        }
    }
    if (idx.empty()) return false;

    if (!first) out << ",\n";
    out << "  {\"name\":\"" << jsonEscape(name) << "\",\"color\":\"" << colorHex
        << "\",\"transparency\":" << transparency << ",\"vertices\":[";
    for (std::size_t i = 0; i < vx.size(); ++i) {
        if (i) out << ',';
        out << vx[i];
    }
    out << "],\"indices\":[";
    for (std::size_t i = 0; i < idx.size(); ++i) {
        if (i) out << ',';
        out << idx[i];
    }
    out << "]}";
    return true;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string geometry, dataFile, viewFile, configFile, outDir = "web/data", eventsArg = "all";
    bool noConfig = false;
    int webDepth = 4;                  // deeper than the envelope pass
    std::size_t webMaxShapes = 20000;  // keep geometry.json a sane size
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto nxt = [&]() { return SHiP::display::args::NextValue(argc, argv, i, a.c_str()); };
        if (a == "--geometry")
            geometry = nxt();
        else if (a == "--data")
            dataFile = nxt();
        else if (a == "--view")
            viewFile = nxt();
        else if (a == "--config") {
            configFile = nxt();
            // An explicit `--config ""` would otherwise read as "unset" and fall
            // back to the config search; only the flag can tell the two apart.
            if (configFile.empty()) {
                std::cerr << "empty value for --config\n";
                return 2;
            }
        } else if (a == "--no-config")
            noConfig = true;
        else if (a == "--out")
            outDir = nxt();
        else if (a == "--events")
            eventsArg = nxt();
        else if (a == "--depth") {
            webDepth = SHiP::display::args::ParseNumber<int>(nxt(), "--depth");
            // A negative depth switches GeoModelLoader's bound off altogether,
            // which is how a typo turns into an unbounded walk.
            if (webDepth < 0) {
                std::cerr << "error: --depth cannot be negative\n";
                return 2;
            }
        } else if (a == "--max-shapes")
            webMaxShapes = SHiP::display::args::ParseNumber<std::size_t>(nxt(), "--max-shapes");
        else if (a == "-h" || a == "--help") {
            std::cout << "Usage: make_web_data --geometry ship.db --data events.root "
                         "[--view v.toml] [--config c.toml] [--no-config] "
                         "[--out web/data] [--events all|<i>] "
                         "[--depth 4] [--max-shapes 20000]\n"
                         "  --config     user config to apply over the view's [ui] block;\n"
                         "               without it the usual paths are searched\n"
                         "               ($SEA_CUCUMBER_CONFIG, ./sea_cucumber.toml,\n"
                         "               $XDG_CONFIG_HOME/sea_cucumber/config.toml, ...)\n"
                         "  --no-config  skip that search entirely\n";
            return 0;
        } else {
            std::cerr << "error: unknown option '" << a << "' (see --help)\n";
            return 2;
        }
    }

    // The user config can supply --view / --geometry, so it is read first; an
    // explicit flag still wins. Its [ui] block then lands on top of the view
    // config, and make_web_data bakes the result into manifest.json.
    SHiP::display::UserDefaults defaults;
    SHiP::display::ViewConfig view;
    try {
        defaults = SHiP::display::LoadUserDefaults(configFile, noConfig);
        if (viewFile.empty()) viewFile = defaults.view;
        view = SHiP::display::LoadViewConfig(viewFile);
        SHiP::display::ApplyUserConfig(configFile, view, noConfig);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 2;
    }
    if (geometry.empty()) geometry = defaults.geometry;
    if (geometry.empty() || dataFile.empty()) {
        std::cerr << "error: --geometry and --data are required\n";
        return 2;
    }

    // Best-effort: copy the square logo next to the served page so the sidebar
    // and favicon find it at web/logo/sc.png, and mirror the repo's configs/
    // under web/configs. The sources are relative to the CWD (the repo root in
    // the pixi tasks); missing sources are silently skipped, like before.
    namespace fs = std::filesystem;
    {
        // outDir is typically web/data, so the web root is its parent.
        fs::path webRoot = fs::path(outDir).lexically_normal();
        // lexically_normal keeps a trailing separator ("web/data/"), which
        // leaves filename() empty; drop it so the "data" check still matches.
        if (webRoot.filename().empty()) webRoot = webRoot.parent_path();
        if (webRoot.filename() == "data") webRoot = webRoot.parent_path();
        std::error_code ec;
        fs::create_directories(webRoot / "logo", ec);
        fs::copy_file("logo/sc.png", webRoot / "logo" / "sc.png",
                      fs::copy_options::overwrite_existing, ec);
        // Copy view-setup configs (default_setup etc.) so the served copy under
        // web/configs stays in sync with the repo's configs/.
        fs::create_directories(webRoot / "configs", ec);
        for (fs::directory_iterator it("configs", ec), end; it != end; it.increment(ec)) {
            if (it->path().extension() == ".json") {
                fs::copy_file(it->path(), webRoot / "configs" / it->path().filename(),
                              fs::copy_options::overwrite_existing, ec);
            }
        }
    }
    {
        std::error_code ec;
        fs::create_directories(outDir, ec);
        // The throwing overload would take the tool down on an unreadable
        // path; a failed status lookup is just as much a "cannot use it".
        if (!fs::is_directory(outDir, ec) || ec) {
            std::cerr << "error: cannot create output dir '" << outDir << "'\n";
            return 1;
        }
    }

    // --- geometry.json ------------------------------------------------------
    // Walk exactly as the display's main pass does (envelopes), honouring the
    // view's geometry include/exclude/depth so the browser shows the same set.
    // Walk deeper than the REve "envelope" pass: for the web view we want real
    // detector geometry, not just the outer shells. Descend past envelopes
    // (stop_at_match = false) to a bounded depth, drop the big cavern/world
    // shells, and cap the shape count so the JSON stays a sane size.
    SHiP::display::GeoLoadOptions opt;
    opt.include = view.geometry.include;
    opt.exclude = view.geometry.exclude;
    if (view.has_region_exclude)
        opt.exclude.insert(opt.exclude.end(), view.region_exclude.begin(),
                           view.region_exclude.end());
    opt.exclude.insert(opt.exclude.end(), {"Cavern", "World", "Rock", "Hall"});
    opt.max_depth = webDepth;
    opt.stop_at_match = false;
    opt.max_shapes = webMaxShapes;
    opt.length_scale = 1.0;  // emit native millimetres; the frontend scales

    const std::string geoPath = outDir + "/geometry.json";
    std::ofstream gj(geoPath);
    if (!gj) {
        std::cerr << "error: cannot write '" << geoPath << "'\n";
        return 1;
    }
    gj << "{\"meshes\":[\n";
    std::size_t nMesh = 0, nSkipped = 0;
    bool firstMesh = true;
    try {
        SHiP::display::GeoModelGeometrySource src(geometry, opt);
        src.provide([&](const std::string& name, TGeoShape* shape, const TGeoHMatrix& g, int) {
            // Colour: an explicit per-volume style rule from the config wins;
            // otherwise ViewConfig's shared fallback palette (the same hash
            // the REve display uses, so the two displays agree).
            const SHiP::display::SubsystemStyle* st = view.styleForVolume(name);
            const std::string color = st ? st->color : view.fallbackColorForVolume(name);
            const int transp = st ? st->transparency : view.geometry.default_transparency;
            if (writeMesh(gj, name, shape, g, color, transp, firstMesh)) {
                firstMesh = false;
                ++nMesh;
            } else {
                ++nSkipped;
            }
            delete shape;  // emit contract transfers ownership to us here
        });
    } catch (const std::exception& e) {
        std::cerr << "error: geometry walk failed: " << e.what() << "\n";
        return 1;
    }
    gj << "\n]}\n";
    gj.close();
    std::cout << "[make_web_data] geometry.json: " << nMesh << " meshes (" << nSkipped
              << " empty/skipped)\n";

    // --- events -------------------------------------------------------------
    SHiP::display::RNTupleEventSource source(dataFile, view.ntuple);
    const std::int64_t nEv = source.numEvents();
    std::int64_t lo = 0, hi = nEv;
    if (eventsArg != "all") {
        const std::int64_t one =
            SHiP::display::args::ParseNumber<std::int64_t>(eventsArg, "--events");
        // Bound the index before `one + 1`, which overflows at INT64_MAX, and
        // so that an index past the end reports itself instead of quietly
        // writing no event at all.
        if (one < 0 || one >= nEv) {
            std::cerr << "error: --events " << one << " is outside [0, " << nEv << ")\n";
            return 2;
        }
        lo = one;
        hi = one + 1;
    }
    std::int64_t written = 0;
    for (std::int64_t i = lo; i < hi && i < nEv; ++i) {
        if (!source.loadEvent(i)) continue;
        const std::string ep = outDir + "/event_" + std::to_string(i) + ".json";
        std::ofstream ej(ep);
        if (!ej) {
            std::cerr << "warning: cannot write '" << ep << "'\n";
            continue;
        }
        ej << "{\"event\":" << i << ",\"hits\":[";
        const auto& hits = source.hits();
        for (std::size_t h = 0; h < hits.size(); ++h) {
            const auto& sh = hits[h];
            if (h) ej << ',';
            ej << "{\"x\":" << sh.position[0] << ",\"y\":" << sh.position[1]
               << ",\"z\":" << sh.position[2] << ",\"e\":" << sh.energy_deposit
               << ",\"pdg\":" << sh.pdg_code << "}";
        }
        ej << "]";

        // Truth decay vertex: first MC particle that has a mother.
        const auto& mc = source.mcParticles();
        for (const auto& p : mc) {
            if (p.mother_id >= 0) {
                ej << ",\"vertex\":{\"x\":" << p.vertex[0] << ",\"y\":" << p.vertex[1]
                   << ",\"z\":" << p.vertex[2] << "}";
                break;
            }
        }
        ej << "}\n";
        ++written;
    }
    std::cout << "[make_web_data] wrote " << written << " event file(s)\n";

    // --- manifest.json ------------------------------------------------------
    // Include the region definitions so the web client can build the three zoom
    // panels (Spectrometer / Calorimeter / SND), mirroring the REve views.
    // Only explicit windows are emitted; name-derived (`match`) regions would
    // need the geometry scan and are left for the client to ignore for now.
    const std::string mp = outDir + "/manifest.json";
    std::ofstream mj(mp);
    // The browser's scene scale is its own, not the REve hit_scale: saved
    // setups store camera positions in scene units, so changing it would
    // reframe every existing setup.
    mj << "{\"nEvents\":" << nEv << ",\"geometry\":\"geometry.json\","
       << "\"unit_mm_per_scene\":1000,\"ui\":{\"font_scale\":" << view.ui_font_scale;
    if (view.ui_sidebar_width >= 0) mj << ",\"sidebar_width\":" << view.ui_sidebar_width;
    if (!view.ui_color_scheme.empty())
        mj << ",\"color_scheme\":\"" << jsonEscape(view.ui_color_scheme) << "\"";
    mj << ",\"fonts\":{";
    {
        bool firstF = true;
        for (const auto& [k, v] : view.ui_fonts) {
            if (!firstF) mj << ",";
            firstF = false;
            mj << "\"" << jsonEscape(k) << "\":" << v;
        }
    }
    mj << "}},\"regions\":[";
    bool firstR = true;
    for (const auto& r : view.regions) {
        if (!r.hasAnyWindow()) continue;  // client can't place a match-only region
        if (!firstR) mj << ",";
        firstR = false;
        mj << "{\"name\":\"" << jsonEscape(r.name) << "\",\"camera\":\"" << jsonEscape(r.camera)
           << "\",\"window\":{";
        static const char* kAx[3] = {"x", "y", "z"};
        bool firstAx = true;
        for (int ax = 0; ax < 3; ++ax) {
            if (!r.has_window[ax]) continue;
            if (!firstAx) mj << ",";
            firstAx = false;
            mj << "\"" << kAx[ax] << "\":[" << r.wmin[ax] << "," << r.wmax[ax] << "]";
        }
        mj << "}";  // close window
        // Optional panel layout (% of the viewport). Emitted only when set, so the client
        // can fall back to a default cascade otherwise.
        if (r.panel_x >= 0 || r.panel_y >= 0 || r.panel_w >= 0 || r.panel_h >= 0) {
            mj << ",\"panel\":{";
            bool firstP = true;
            auto emitP = [&](const char* k, double val) {
                if (val < 0) return;
                if (!firstP) mj << ",";
                firstP = false;
                mj << "\"" << k << "\":" << val;
            };
            emitP("x", r.panel_x);
            emitP("y", r.panel_y);
            emitP("w", r.panel_w);
            emitP("h", r.panel_h);
            mj << "}";
        }
        mj << "}";  // close region
    }
    mj << "]}\n";
    mj.close();
    std::cout << "[make_web_data] manifest.json: " << nEv << " events, geometry.json, "
              << "regions emitted\n"
              << "[make_web_data] done -> " << outDir << " (serve with: pixi run web)\n";
    return 0;
}
