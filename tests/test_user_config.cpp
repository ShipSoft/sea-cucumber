// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) CERN for the benefit of the SHiP Collaboration
// =============================================================================
//  Checks the user-config search path: the order of the candidates, which of
//  them actually get applied, and that a user config layers onto a view config
//  per key rather than wholesale.
//
//  Every relevant environment variable is pinned to a scratch directory first.
//  Without that the test would pick up the developer's real ~/.config and the
//  CONDA_PREFIX pixi always sets, and fail on one machine but not another.
// =============================================================================

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

#include "UserConfig.h"
#include "ViewConfig.h"

namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

void write(const fs::path& p, const std::string& body) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream(p) << body;
}

/// Restore the working directory however we leave main(). The candidate list
/// includes ./sea_cucumber.toml, so the test has to own its CWD; a stray config
/// in whatever directory ctest ran from would otherwise change the answer.
struct CwdGuard {
    fs::path saved = fs::current_path();
    ~CwdGuard() {
        std::error_code ec;
        fs::current_path(saved, ec);
    }
};

/// A scratch directory of our own, removed again however we leave main().
/// The name carries the pid and a random suffix, and create_directory() only
/// succeeds for the caller that made it, so two runs on one host never share
/// (or delete) each other's fixtures.
struct ScratchDir {
    fs::path path;
    ScratchDir() {
        std::random_device rd;
        // Absolute because main() changes directory and UserConfigCandidates()
        // ignores a relative XDG_CONFIG_HOME; a relative TMPDIR comes back as is.
        const fs::path base = fs::absolute(fs::temp_directory_path());
        for (int attempt = 0; attempt < 100; ++attempt) {
            const fs::path candidate =
                base / ("sc_user_config-" + std::to_string(getpid()) + "-" + std::to_string(rd()));
            if (fs::create_directory(candidate)) {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("could not create a scratch directory in " + base.string());
    }
    ~ScratchDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
};

/// Index of `needle` in `hay`, or -1. Used to assert relative precedence
/// without hard-coding the full candidate list.
int indexOf(const std::vector<std::string>& hay, const std::string& needle) {
    for (std::size_t i = 0; i < hay.size(); ++i) {
        if (hay[i] == needle) return static_cast<int>(i);
    }
    return -1;
}
}  // namespace

int main() {
    using SHiP::display::ApplyUserConfig;
    using SHiP::display::LoadUserDefaults;
    using SHiP::display::ResolveUserConfigFiles;
    using SHiP::display::UserConfigCandidates;

    // Declared before the CwdGuard so the guard leaves the directory before
    // the scratch tree is removed.
    const ScratchDir scratch;
    const fs::path& root = scratch.path;
    const CwdGuard cwd;
    fs::create_directories(root / "cwd");
    fs::current_path(root / "cwd");
    const fs::path home = root / "home";
    const fs::path xdgHome = root / "xdg";
    const fs::path sysA = root / "etc-a";
    const fs::path sysB = root / "etc-b";
    const fs::path prefix = root / "prefix";

    setenv("HOME", home.c_str(), 1);
    setenv("XDG_CONFIG_HOME", xdgHome.c_str(), 1);
    setenv("XDG_CONFIG_DIRS", (sysA.string() + ":" + sysB.string()).c_str(), 1);
    setenv("CONDA_PREFIX", prefix.c_str(), 1);
    unsetenv("SEA_CUCUMBER_CONFIG");

    const std::string userCfg = (xdgHome / "sea_cucumber" / "config.toml").string();
    const std::string sysACfg = (sysA / "sea_cucumber" / "config.toml").string();
    const std::string sysBCfg = (sysB / "sea_cucumber" / "config.toml").string();
    const std::string prefixCfg = (prefix / "share" / "sea_cucumber" / "config.toml").string();
    const std::string localCfg = "sea_cucumber.toml";

    // --- candidate order (pure string work, nothing is opened) --------------
    {
        const auto c = UserConfigCandidates("/tmp/explicit.toml");
        // Lowest precedence first, so a later index wins.
        check(indexOf(c, prefixCfg) >= 0, "CONDA_PREFIX candidate present");
        check(indexOf(c, sysBCfg) > indexOf(c, prefixCfg), "XDG_CONFIG_DIRS beats CONDA_PREFIX");
        check(indexOf(c, sysACfg) > indexOf(c, sysBCfg), "earlier XDG_CONFIG_DIRS entry wins");
        check(indexOf(c, userCfg) > indexOf(c, sysACfg), "XDG_CONFIG_HOME beats XDG_CONFIG_DIRS");
        check(indexOf(c, localCfg) > indexOf(c, userCfg), "CWD beats XDG_CONFIG_HOME");
        check(indexOf(c, "/tmp/explicit.toml") == static_cast<int>(c.size()) - 1,
              "--config has the last word");
    }

    // XDG_CONFIG_HOME unset falls back to $HOME/.config.
    {
        unsetenv("XDG_CONFIG_HOME");
        const auto c = UserConfigCandidates("");
        check(indexOf(c, (home / ".config" / "sea_cucumber" / "config.toml").string()) >= 0,
              "$HOME/.config fallback");
        // A relative XDG_CONFIG_HOME must be ignored, per the spec.
        setenv("XDG_CONFIG_HOME", "relative/path", 1);
        const auto c2 = UserConfigCandidates("");
        check(indexOf(c2, "relative/path/sea_cucumber/config.toml") < 0,
              "relative XDG_CONFIG_HOME ignored");
        setenv("XDG_CONFIG_HOME", xdgHome.c_str(), 1);
    }

    // --- resolution: only existing files, still lowest-first ----------------
    write(sysACfg, "[ui]\ncolor_scheme = \"apprentice\"\n");
    write(userCfg, "[ui]\ncolor_scheme = \"dracula\"\n");
    {
        const auto files = ResolveUserConfigFiles("");
        check(files.size() == 2, "two configs found");
        check(!files.empty() && files.front() == sysACfg, "system config applied first");
        check(!files.empty() && files.back() == userCfg, "user config applied last");
    }

    // An explicit --config that is not there is a mistake worth stopping for.
    {
        bool threw = false;
        try {
            ResolveUserConfigFiles((root / "nope.toml").string());
        } catch (const std::exception&) {
            threw = true;
        }
        check(threw, "missing --config throws");
    }

    // So is an explicit --config that --no-config would ignore.
    {
        bool threw = false;
        try {
            ResolveUserConfigFiles(userCfg, /*skip=*/true);
        } catch (const std::exception&) {
            threw = true;
        }
        check(threw, "--config with --no-config throws");
    }

    // A stale $SEA_CUCUMBER_CONFIG only warns, and the rest still applies.
    {
        setenv("SEA_CUCUMBER_CONFIG", (root / "gone.toml").c_str(), 1);
        const auto files = ResolveUserConfigFiles("");
        check(files.size() == 2, "missing $SEA_CUCUMBER_CONFIG falls through");
        unsetenv("SEA_CUCUMBER_CONFIG");
    }

    // --- layering onto a view config ----------------------------------------
    const fs::path viewFile = root / "view.toml";
    write(viewFile,
          "[ui]\n"
          "font_scale = 1.0\n"
          "color_scheme = \"ship_original\"\n"
          "sidebar_width = 232\n"
          "[ui.fonts]\n"
          "menu = 13\n"
          "brand = 15\n");
    // The user config sets some of those keys and one table it may not touch.
    write(userCfg,
          "[ui]\n"
          "color_scheme = \"dracula\"\n"
          "[ui.fonts]\n"
          "menu = 16\n"
          "[geometry]\n"
          "db_file = \"not_yours.db\"\n");
    fs::remove(sysACfg);
    {
        SHiP::display::ViewConfig view = SHiP::display::LoadViewConfig(viewFile.string());
        const std::string dbBefore = view.geometry.db_file;
        ApplyUserConfig(ResolveUserConfigFiles(""), view);
        check(view.ui_color_scheme == "dracula", "user config overrides the view's color_scheme");
        check(view.ui_fonts["menu"] == 16, "user config overrides one font category");
        check(view.ui_fonts["brand"] == 15, "font categories merge per key");
        check(view.ui_font_scale == 1.0, "untouched [ui] keys keep the view's value");
        check(view.ui_sidebar_width == 232, "untouched sidebar_width keeps the view's value");
        check(view.geometry.db_file == dbBefore, "a user config may not set [geometry]");
    }

    // --no-config skips the search entirely.
    {
        SHiP::display::ViewConfig view = SHiP::display::LoadViewConfig(viewFile.string());
        ApplyUserConfig(ResolveUserConfigFiles("", /*skip=*/true), view);
        check(view.ui_color_scheme == "ship_original", "--no-config leaves the view config alone");
    }

    // [defaults] is read separately, before the view config loads.
    {
        write(userCfg, "[defaults]\nview = \"v.toml\"\ngeometry = \"g.db\"\n");
        const auto d = LoadUserDefaults(ResolveUserConfigFiles(""));
        const fs::path dir = fs::path(userCfg).parent_path();
        check(d.view == (dir / "v.toml").string(), "relative view is taken from the config's dir");
        check(d.geometry == "g.db", "geometry that is not beside the config stays as written");
        write(dir / "g.db", "x");
        check(LoadUserDefaults(ResolveUserConfigFiles("")).geometry == (dir / "g.db").string(),
              "relative geometry beside the config is found");
        write(userCfg, "[defaults]\nview = \"/abs/v.toml\"\ngeometry = \"/abs/g.db\"\n");
        const auto abs = LoadUserDefaults(ResolveUserConfigFiles(""));
        check(abs.view == "/abs/v.toml" && abs.geometry == "/abs/g.db",
              "absolute paths stay as written");
        check(LoadUserDefaults(ResolveUserConfigFiles("", /*skip=*/true)).view.empty(),
              "--no-config skips [defaults]");
    }

    // A [defaults] that is not a table is ignored with a warning, as for [ui].
    {
        write(userCfg, "defaults = \"v.toml\"\n");
        std::ostringstream err;
        auto* const old = std::cerr.rdbuf(err.rdbuf());
        const auto d = LoadUserDefaults(ResolveUserConfigFiles(""));
        std::cerr.rdbuf(old);
        check(d.view.empty() && d.geometry.empty(), "non-table [defaults] is ignored");
        check(err.str().find("[defaults] is not a table") != std::string::npos,
              "non-table [defaults] is reported");
    }

    // A malformed config is skipped without taking the earlier layers with it.
    {
        write(userCfg, "this is not = = toml\n");
        SHiP::display::ViewConfig view = SHiP::display::LoadViewConfig(viewFile.string());
        ApplyUserConfig(ResolveUserConfigFiles(""), view);
        check(view.ui_color_scheme == "ship_original", "unparsable config is skipped");
    }

    fs::current_path(cwd.saved);

    if (failures == 0) std::cout << "test_user_config: OK\n";
    return failures == 0 ? 0 : 1;
}
