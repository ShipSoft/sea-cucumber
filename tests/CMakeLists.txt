# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) CERN for the benefit of the SHiP Collaboration

add_executable(test_rntuple_roundtrip test_rntuple_roundtrip.cpp)
target_link_libraries(test_rntuple_roundtrip PRIVATE sea_cucumber_core)
add_test(NAME rntuple_roundtrip COMMAND test_rntuple_roundtrip)

add_executable(test_db_resolution test_db_resolution.cpp)
target_link_libraries(test_db_resolution PRIVATE sea_cucumber_core)
add_test(NAME db_resolution COMMAND test_db_resolution)

add_executable(test_unknown_fields test_unknown_fields.cpp)
target_link_libraries(test_unknown_fields PRIVATE sea_cucumber_core)
add_test(NAME unknown_fields COMMAND test_unknown_fields)

add_executable(test_gdml_geometry test_gdml_geometry.cpp)
target_link_libraries(test_gdml_geometry PRIVATE sea_cucumber_core)
add_test(NAME gdml_geometry COMMAND test_gdml_geometry)

add_executable(test_shape_mesh test_shape_mesh.cpp)
target_link_libraries(test_shape_mesh PRIVATE sea_cucumber_core)
add_test(NAME shape_mesh COMMAND test_shape_mesh)

# Command-line handling of make_web_data: a bad option value is a usage error
# (exit 2 with a message), not an uncaught exception. See expect_cli.cmake.
set(make_web_data_cli
    ${CMAKE_COMMAND}
    -DEXE=$<TARGET_FILE:make_web_data>
    -DEXPECT_CODE=2
)
set(expect_cli ${CMAKE_CURRENT_SOURCE_DIR}/expect_cli.cmake)
add_test(
    NAME cli_inspect_not_a_number
    COMMAND
        ${make_web_data_cli} "-DARGS=--inspect ship.gdml"
        "-DEXPECT_STDERR=--inspect expects .*'ship.gdml'.*Usage:" -P
        ${expect_cli}
)
add_test(
    NAME cli_inspect_trailing_garbage
    COMMAND
        ${make_web_data_cli} "-DARGS=--geometry x.gdml --inspect 4x"
        "-DEXPECT_STDERR=--inspect expects .*'4x'" -P ${expect_cli}
)
add_test(
    NAME cli_depth_not_a_number
    COMMAND
        ${make_web_data_cli} "-DARGS=--depth four"
        "-DEXPECT_STDERR=--depth expects .*'four'" -P ${expect_cli}
)
add_test(
    NAME cli_max_shapes_negative
    COMMAND
        ${make_web_data_cli} "-DARGS=--max-shapes -1"
        "-DEXPECT_STDERR=--max-shapes expects .*'-1'" -P ${expect_cli}
)
add_test(
    NAME cli_events_trailing_garbage
    COMMAND
        ${make_web_data_cli} "-DARGS=--events 3x"
        "-DEXPECT_STDERR=--events expects .*'3x'" -P ${expect_cli}
)
add_executable(test_name_pattern test_name_pattern.cpp)
target_link_libraries(test_name_pattern PRIVATE sea_cucumber_core)
add_test(NAME name_pattern COMMAND test_name_pattern)

add_executable(test_view_config test_view_config.cpp)
target_link_libraries(test_view_config PRIVATE sea_cucumber_core)
add_test(NAME view_config COMMAND test_view_config)

# Numeric flags that must be finite and positive are rejected at parse time,
# before any ROOT or geometry work, so these need no input files.
foreach(val nan inf 0 -1)
    add_test(
        NAME args_down_min_rejects_${val}
        COMMAND make_demo_event --down-min ${val}
    )
    set_tests_properties(
        args_down_min_rejects_${val}
        PROPERTIES PASS_REGULAR_EXPRESSION "needs a finite, positive value"
    )
endforeach()
foreach(val 0 -3)
    add_test(
        NAME args_events_rejects_${val}
        COMMAND make_demo_event --events ${val}
    )
    set_tests_properties(
        args_events_rejects_${val}
        PROPERTIES PASS_REGULAR_EXPRESSION "needs a finite, positive value"
    )
endforeach()

add_executable(test_user_config test_user_config.cpp)
target_link_libraries(test_user_config PRIVATE sea_cucumber_core)
add_test(NAME user_config COMMAND test_user_config)
