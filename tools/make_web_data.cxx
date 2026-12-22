// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
// =============================================================================
//  make_web_data -- produce the display files the web frontend consumes.
//
//  This is the C++ "producer" half of the ALICE-style split: it walks the
//  geometry (GeoModel .db or GDML) and reads the RNTuple event data, and writes
//  JSON for the browser.
//
//    geometry.json   tessellated meshes (vertices + triangle indices), colours
//                    and transparency resolved from the view config
//    event_<i>.json  one file per event: hits (+ energy, pdg) and truth vertex
//    manifest.json   { nEvents, geometry, unit_mm_per_scene }
//
//  Tessellation: plain shapes (boxes, tubes, pcons, ...) produce a polygon mesh
//  through ROOT's TBuffer3D (the same buffer the OpenGL viewer uses). Booleans
//  (TGeoCompositeShape) have no buffer of their own; they are meshed with
//  ROOT's CSG library (RootCsg), the way ROOT's own viewers do. We transform
//  each mesh's vertices into the world frame with the volume's matrix, and emit
//  native millimetres -- the frontend scales mm -> scene units itself
//  (manifest.unit_mm_per_scene).
//
//  Usage:
//    make_web_data --geometry ship.db|ship.gdml --data events.root [--view v.toml]
//                  [--out web/data] [--events all|<i>]
//    make_web_data --geometry ship.db|ship.gdml --inspect [depth]
//                  [--inspect-match <pat>] [--inspect-all]
//        list the geometry's volumes (name, count, z span) and exit
// =============================================================================

#include <TGeoMatrix.h>
#include <TGeoShape.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "ArgParse.h"
#include "GeometryCommon.h"
#include "GeometryInventory.h"
#include "GeometrySourceFactory.h"
#include "IEventSource.h"
#include "RNTupleEventSource.h"
#include "ShapeMesh.h"
#include "UserConfig.h"
#include "ViewConfig.h"

namespace {

constexpr const char* kUsage =
    "Usage: make_web_data --geometry ship.db|ship.gdml --data events.root "
    "[--view v.toml] [--config c.toml] [--no-config] [--out web/data] "
    "[--events all|<i>] [--depth 4] [--max-shapes 20000]\n"
    "       make_web_data --geometry ship.db|ship.gdml --inspect [depth] "
    "[--inspect-match <pat>] [--inspect-all]\n"
    "           list the geometry's volumes (name, count, z span) and exit; "
    "<pat> is a regex or glob, e.g. \"*snd*\"\n"
    "  --config     user config to apply over the view's [ui] block;\n"
    "               without it the usual paths are searched\n"
    "               ($SEA_CUCUMBER_CONFIG, ./sea_cucumber.toml,\n"
    "               $XDG_CONFIG_HOME/sea_cucumber/config.toml, ...)\n"
    "  --no-config  skip that search entirely\n";

// Parse all of @p s as an integer of type T; @p out is left alone on failure.
// Rejects an empty token, trailing characters ("4x"), a value out of range
// and, for an unsigned T, a minus sign.
template <typename T>
bool parseInteger(const std::string& s, T& out) {
    const char* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, out);
    return ec == std::errc() && ptr == end;
}

// A bad option value is a usage error, like a missing --geometry: name the
// flag and the value, print the usage and return 2 (main's exit code).
int badValue(const std::string& flag, const std::string& value, const char* want) {
    std::cerr << "error: " << flag << " expects " << want << ", got '" << value << "'\n" << kUsage;
    return 2;
}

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

    // Local-frame triangles (booleans go through CSG; see ShapeMesh.h).
    std::vector<double> vx;
    std::vector<int> idx;
    if (!SHiP::display::TessellateShape(shape, vx, idx)) return false;

    // Move every vertex into the world frame with the volume matrix.
    for (std::size_t i = 0; i + 2 < vx.size(); i += 3) {
        const Double_t local[3] = {vx[i], vx[i + 1], vx[i + 2]};
        Double_t world[3];
        g.LocalToMaster(local, world);
        vx[i] = world[0];
        vx[i + 1] = world[1];
        vx[i + 2] = world[2];
    }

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
    std::string geometry, dataFile, viewFile, configFile, outDir = "web/data";
    bool noConfig = false;
    std::int64_t eventIndex = -1;      // --events <i>; -1 = all
    int webDepth = 4;                  // deeper than the envelope pass; -1 = unlimited
    std::size_t webMaxShapes = 20000;  // keep geometry.json a sane size
    int inspectDepth = -1;             // >=0 => print a geometry inventory and exit
    std::string inspectMatch;          // optional name filter for --inspect
    bool inspectAll = false;           // list every instance instead of aggregating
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
        else if (a == "--events") {
            const std::string v = nxt();
            if (v == "all")
                eventIndex = -1;
            else if (!parseInteger(v, eventIndex) || eventIndex < 0)
                return badValue(a, v, "'all' or an event index >= 0");
        } else if (a == "--depth") {
            const std::string v = nxt();
            if (!parseInteger(v, webDepth))
                return badValue(a, v, "an integer depth (-1 = no limit)");
        } else if (a == "--max-shapes") {
            const std::string v = nxt();
            if (!parseInteger(v, webMaxShapes)) return badValue(a, v, "a shape count >= 0");
        } else if (a == "--inspect-match")
            inspectMatch = nxt();
        else if (a == "--inspect-all")
            inspectAll = true;
        else if (a == "--inspect") {
            // Optional depth; defaults to 2 when the next token is another flag
            // or there is none.
            inspectDepth = 2;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const std::string v = nxt();
                if (!parseInteger(v, inspectDepth))
                    return badValue(a, v, "a depth >= 0 (is --geometry missing?)");
            }
        } else if (a == "-h" || a == "--help") {
            std::cout << kUsage;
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
        const auto configs = SHiP::display::ResolveUserConfigFiles(configFile, noConfig);
        defaults = SHiP::display::LoadUserDefaults(configs);
        if (viewFile.empty()) viewFile = defaults.view;
        view = SHiP::display::LoadViewConfig(viewFile);
        SHiP::display::ApplyUserConfig(configs, view);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 2;
    }
    if (geometry.empty()) geometry = defaults.geometry;

    if (!geometry.empty() && inspectDepth >= 0) {
        try {
            SHiP::display::PrintGeometryInventory(geometry, inspectDepth, inspectMatch, inspectAll);
        } catch (const std::exception& e) {
            std::cerr << "error: " << e.what() << "\n";
            return 1;
        }
        return 0;
    }
    if (geometry.empty() || dataFile.empty()) {
        std::cerr << "error: --geometry and --data are required (--inspect needs only "
                     "--geometry)\n";
        return 2;
    }

    // Best-effort: copy the square logo next to the served page so the sidebar
    // and favicon find it at web/logo/sc.png, and mirror the repo's configs/
    // under web/configs. The sources are relative to the CWD (the repo root in
    // the pixi tasks); missing sources are silently skipped, like before.
    namespace fs = std::filesystem;
    {
        // outDir is typically web/data, so the web root is its parent. Only
        // trailing separators and the final "data" are stripped: collapsing
        // ".." lexically would go wrong when a component is a symlink, so the
        // rest is left for the OS to resolve.
        std::string root = outDir;
        while (root.size() > 1 && root.back() == '/') root.pop_back();
        fs::path webRoot = root;
        if (webRoot.filename() == "data") webRoot = webRoot.parent_path();
        if (webRoot.empty()) webRoot = ".";
        // Like `cp -f`: a destination that can't be overwritten (read-only,
        // say) is removed and the copy retried, unless it is the source.
        auto const copyForced = [](fs::path const& from, fs::path const& to) {
            std::error_code ec;
            if (fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec) || !ec) return;
            if (!fs::exists(from, ec) || fs::equivalent(from, to, ec)) return;
            fs::remove(to, ec);
            fs::copy_file(from, to, ec);
        };
        std::error_code ec;
        fs::create_directories(webRoot / "logo", ec);
        copyForced("logo/sc.png", webRoot / "logo" / "sc.png");
        // Copy view-setup configs (default_setup etc.) so the served copy under
        // web/configs stays in sync with the repo's configs/.
        fs::create_directories(webRoot / "configs", ec);
        for (fs::directory_iterator it("configs", ec), end; it != end; it.increment(ec)) {
            if (it->path().extension() == ".json") {
                copyForced(it->path(), webRoot / "configs" / it->path().filename());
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
    // Honour the view's geometry include/exclude, but walk deeper than the
    // envelope level: for the web view we want real detector geometry, not
    // just the outer shells. Descend past envelopes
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
        const auto src = SHiP::display::MakeGeometrySource(geometry, opt);
        src->provide([&](const std::string& name, TGeoShape* shape, const TGeoHMatrix& g, int) {
            // Colour: an explicit per-volume style rule from the config wins;
            // otherwise ViewConfig's fallback palette, hashed by name.
            const SHiP::display::SubsystemStyle* st = view.styleForVolume(name);
            const std::string color = st ? st->color : view.fallbackColorForVolume(name);
            const int transp = st ? st->transparency : view.geometry.default_transparency;
            if (writeMesh(gj, name, shape, g, color, transp, firstMesh)) {
                firstMesh = false;
                ++nMesh;
            } else {
                ++nSkipped;
            }
            SHiP::display::DeleteShapeTree(shape);  // the emitted tree is ours to free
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
    if (eventIndex >= 0) {
        // An index past the end reports itself instead of quietly writing no
        // event at all (eventIndex >= 0 is checked while parsing, and the
        // bound also keeps `eventIndex + 1` from overflowing).
        if (eventIndex >= nEv) {
            std::cerr << "error: --events " << eventIndex << " is outside [0, " << nEv << ")\n";
            return 2;
        }
        lo = eventIndex;
        hi = eventIndex + 1;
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
    // panels (Spectrometer / Calorimeter / SND).
    // Only explicit windows are emitted; name-derived (`match`) regions would
    // need the geometry scan and are left for the client to ignore for now.
    const std::string mp = outDir + "/manifest.json";
    std::ofstream mj(mp);
    // The browser's scene scale is its own, not the view config's hit_scale:
    // saved setups store camera positions in scene units, so changing it would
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
