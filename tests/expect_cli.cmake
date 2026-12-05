# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) CERN for the benefit of the SHiP Collaboration

# Run a tool and check how it handles its command line:
#   cmake -DEXE=<tool> -DARGS="<args>" -DEXPECT_CODE=<n> -DEXPECT_STDERR=<regex>
#         -P expect_cli.cmake
# Fails if the exit code differs (an uncaught exception shows up here as a
# signal instead of a number) or stderr does not match EXPECT_STDERR.

separate_arguments(args UNIX_COMMAND "${ARGS}")
execute_process(
    COMMAND "${EXE}" ${args}
    RESULT_VARIABLE code
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
)
if(NOT code STREQUAL "${EXPECT_CODE}")
    message(
        FATAL_ERROR
        "expected exit code ${EXPECT_CODE}, got '${code}'\nstderr:\n${err}"
    )
endif()
if(NOT err MATCHES "${EXPECT_STDERR}")
    message(FATAL_ERROR "stderr does not match '${EXPECT_STDERR}':\n${err}")
endif()
