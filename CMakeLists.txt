# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) CERN for the benefit of the SHiP Collaboration
#
# sea_cucumber -- web event display for the SHiP experiment: a C++ producer
# (make_web_data) writes JSON that the browser frontend in web/ renders.
# Reads the official RNTuple event data model and GeoModel .db or GDML geometry,
# mirroring aegir's dependency set (ROOT 6.40+, SHiPDataModel, GeoModel).
#
# Recommended build is via pixi (see pixi.toml):
#     pixi run build && pixi run test && pixi run lint

cmake_minimum_required(VERSION 3.21) # matches the pixi.toml pin
project(sea_cucumber VERSION 0.1.0 LANGUAGES CXX)

# pixi.toml and CITATION.cff carry the version too (docs/manual.md,
# "Versioning"); stop if either has drifted from project().
string(REPLACE "." "\\." _version_regex "${PROJECT_VERSION}")
foreach(_file IN ITEMS pixi.toml CITATION.cff)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${_file})
        file(
            STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_file}
            _version_line
            REGEX "^version[ ]*[:=]"
            LIMIT_COUNT 1
        )
        if(NOT _version_line MATCHES "[:=] *\"?${_version_regex}\"?$")
            message(
                FATAL_ERROR
                "${_file} has '${_version_line}', but project() has ${PROJECT_VERSION}"
            )
        endif()
    endif()
endforeach()

set(CMAKE_CXX_STANDARD 23) # matches the SHiP EDM (root_cxx_standard==23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(
    SHIP_USE_GEOMETRY_SERVICE
    "Load .db via SHiPGeometryService (aegir way)"
    OFF
)
option(SEA_CUCUMBER_BUILD_TESTS "Build the CTest suite" ON)

# Warnings for every target in this project (tools included, not just the
# core library). Directory-scoped, so the tests/ subdirectory inherits it too.
add_compile_options(-Wall -Wextra -Wpedantic)

# --- ROOT: RNTuple needs 6.40+ and the ROOTNTuple component (per aegir) ------
find_package(
    ROOT
    6.40
    CONFIG
    REQUIRED
    COMPONENTS Core RIO Tree Hist MathCore Geom Gdml ROOTNTuple RCsg
)

# --- Official SHiP event data model (dictionary classes) ---------------------
find_package(SHiPDataModel CONFIG REQUIRED)

# --- GeoModel: read the .db (GMDBManager + ReadGeoModel) ---------------------
find_package(GeoModelCore CONFIG REQUIRED) # GeoModelKernel
find_package(GeoModelIO CONFIG REQUIRED) # GeoModelDBManager, GeoModelRead

# --- View-config parser ------------------------------------------------------
find_package(tomlplusplus CONFIG REQUIRED)

# --- library with the reusable core (so tests can link it too) ---------------
add_library(
    sea_cucumber_core
    STATIC
    src/RNTupleEventSource.cxx
    src/GeoModelLoader.cxx
    src/GeoModelGeometrySource.cxx
    src/GdmlGeometrySource.cxx
    src/GeometrySourceFactory.cxx
    src/GeometryCommon.cxx
    src/GeometryInventory.cxx
    src/ShapeMesh.cxx
    src/ViewConfig.cxx
)

target_include_directories(
    sea_cucumber_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(
    sea_cucumber_core
    PUBLIC
        ROOT::Core
        ROOT::RIO
        ROOT::Tree
        ROOT::Hist
        ROOT::MathCore
        ROOT::Geom
        ROOT::Gdml
        ROOT::ROOTNTuple
        ROOT::RCsg # meshes boolean shapes for geometry.json (ShapeMesh)
        SHiP::DataModel
        GeoModelCore::GeoModelKernel
        GeoModelIO::GeoModelDBManager
        GeoModelIO::GeoModelRead
        tomlplusplus::tomlplusplus
)

if(SHIP_USE_GEOMETRY_SERVICE)
    target_compile_definitions(
        sea_cucumber_core
        PUBLIC SHIP_USE_GEOMETRY_SERVICE
    )
    # find_package(SHiPGeometryService CONFIG REQUIRED)
    # target_link_libraries(sea_cucumber_core PUBLIC SHiP::GeometryService)
endif()

# --- demo-event generator (writes a synthetic events RNTuple) ----------------
add_executable(make_demo_event tools/make_demo_event.cxx)
target_link_libraries(make_demo_event PRIVATE sea_cucumber_core)

# --- web producer: geometry.json + event_<i>.json for the frontend ------------
add_executable(make_web_data tools/make_web_data.cxx)
target_link_libraries(make_web_data PRIVATE sea_cucumber_core)
# Single source for the version shown by the web page: the project version.
target_compile_definitions(
    make_web_data
    PRIVATE SEA_CUCUMBER_VERSION="${PROJECT_VERSION}"
)

# --- install -----------------------------------------------------------------
include(GNUInstallDirs)
install(
    TARGETS make_demo_event make_web_data
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(
    DIRECTORY views/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/sea_cucumber/views
)
install(
    DIRECTORY logo/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/sea_cucumber/logo
    OPTIONAL
)
# The static web frontend (three.js vendored). Generated files (web/data,
# web/VERSION, and the web/configs that `pixi run web-data` writes) stay out: run make_web_data with
# --out <prefix>/share/sea_cucumber/web/data before serving the installed
# copy (docs/manual.md, "The web display").
install(
    DIRECTORY web/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/sea_cucumber/web
    PATTERN "data" EXCLUDE
    PATTERN "configs" EXCLUDE
    PATTERN "VERSION" EXCLUDE
)

# --- tests -------------------------------------------------------------------
if(
    SEA_CUCUMBER_BUILD_TESTS
    AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt
)
    enable_testing()
    add_subdirectory(tests)
elseif(SEA_CUCUMBER_BUILD_TESTS)
    message(
        WARNING
        "tests/ not found -- skipping the test suite "
        "(re-extract the full archive to enable `pixi run test`)"
    )
endif()
