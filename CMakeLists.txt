# ==============================================================================
#
#  This file is part of the YUP library.
#  Copyright (c) 2026 - kunitoki@gmail.com
#
#  YUP is an open source library subject to open-source licensing.
#
#  The code included in this file is provided under the terms of the ISC license
#  http://www.isc.org/downloads/software-support-policy/isc-license. Permission
#  to use, copy, modify, and/or distribute this software for any purpose with or
#  without fee is hereby granted provided that the above copyright notice and
#  this permission notice appear in all copies.
#
#  YUP IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
#  EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
#  DISCLAIMED.
#
# ==============================================================================

cmake_minimum_required (VERSION 3.31)

# ==== Prepare target: the VERSION file is the one place that tells the version of the tool
set (target_name yup_cli)
file (STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" target_version LIMIT_COUNT 1)
string (STRIP "${target_version}" target_version)
set_property (DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/VERSION")

if (NOT target_version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message (FATAL_ERROR "VERSION must be MAJOR.MINOR.PATCH, and it is '${target_version}'")
endif()

project (${target_name} VERSION ${target_version})

set (CMAKE_CXX_SCAN_FOR_MODULES 0)

option (YUP_CLI_BUILD_TESTS "Build the unit tests of the tool" ON)

# ==== Fetch YUP at a pinned commit (-DFETCHCONTENT_SOURCE_DIR_YUP=<dir> uses a local checkout instead)
# Not a cache variable, so that a build folder follows the pin when it moves: -DYUP_CLI_YUP_COMMIT=<commit> overrides it
if (NOT DEFINED YUP_CLI_YUP_COMMIT)
    set (YUP_CLI_YUP_COMMIT "21a44882c92fb5c28dd0a0a855e414b0205f82d5")
endif()

include (FetchContent)

# The source subdirectory has no CMakeLists.txt, so YUP is fetched without being added to the build:
# the tool adds only the modules it uses, as the tools of YUP do
FetchContent_Declare (yup
    GIT_REPOSITORY https://github.com/kunitoki/yup.git
    GIT_TAG ${YUP_CLI_YUP_COMMIT}
    SOURCE_SUBDIR cmake/tools)

FetchContent_MakeAvailable (yup)

# ==== Bootstrap YUP modules
include ("${yup_SOURCE_DIR}/cmake/yup.cmake")

yup_add_module ("${yup_SOURCE_DIR}/thirdparty/zlib" "" "Thirdparty")
yup_add_module ("${yup_SOURCE_DIR}/modules/yup_core" "" "Modules")
yup_add_module ("${yup_SOURCE_DIR}/modules/yup_yaml" "" "Modules")
add_library (yup::yup_core ALIAS yup_core)
add_library (yup::yup_yaml ALIAS yup_yaml)

# ==== Embed the CMake bootstrap the tool writes into projects, as the bytes of its text
set (bootstrap_file "${CMAKE_CURRENT_LIST_DIR}/cmake/yup_bootstrap.cmake")
set (generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_property (DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${bootstrap_file}")

file (READ "${bootstrap_file}" bootstrap_bytes HEX)
string (REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bootstrap_bytes "${bootstrap_bytes}")
file (CONFIGURE
    OUTPUT "${generated_dir}/yup_CliBootstrapData.h"
    CONTENT "static const unsigned char yupCliBootstrapData[] = { ${bootstrap_bytes} 0 };\n"
    @ONLY)

# ==== Library: the YUP modules and every source of the tool but its entry point, compiled once.
#      The tool and its unit tests link it, and get its include folders and definitions from it
set (library_target_name ${target_name}_library)
set (entry_point "${CMAKE_CURRENT_LIST_DIR}/source/main.cpp")

file (GLOB sources "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
list (REMOVE_ITEM sources "${entry_point}")
file (GLOB headers "${CMAKE_CURRENT_LIST_DIR}/source/*.h")

yup_standalone_app (
    TARGET_NAME ${library_target_name}
    TARGET_VERSION ${target_version}
    TARGET_IDE_GROUP "Tools"
    TARGET_CONSOLE ON
    TARGET_STATIC_LIBRARY ON
    DEFINITIONS
        YUP_CLI_VERSION="${target_version}"
    MODULES
        yup::yup_core
        yup::yup_yaml)

source_group (TREE ${CMAKE_CURRENT_LIST_DIR}/ FILES ${sources} ${headers})
target_sources (${library_target_name} PRIVATE ${sources} ${headers})
target_include_directories (${library_target_name} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/source" "${generated_dir}")

# ==== Tool
yup_standalone_app (
    TARGET_NAME ${target_name}
    TARGET_PRODUCT_NAME yup
    TARGET_VERSION ${target_version}
    TARGET_IDE_GROUP "Tools"
    TARGET_APP_NAMESPACE "audio.yup"
    TARGET_CONSOLE ON
    MODULES
        ${library_target_name})

source_group (TREE ${CMAKE_CURRENT_LIST_DIR}/ FILES ${entry_point})
target_sources (${target_name} PRIVATE ${entry_point})

# ==== Unit tests
if (YUP_CLI_BUILD_TESTS)
    set (gtest_force_shared_crt ON CACHE BOOL "" FORCE)

    FetchContent_Declare (googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.17.0
        GIT_SHALLOW ON)

    FetchContent_MakeAvailable (googletest)

    set (tests_target_name ${target_name}_tests)

    yup_standalone_app (
        TARGET_NAME ${tests_target_name}
        TARGET_VERSION ${target_version}
        TARGET_IDE_GROUP "Tests"
        TARGET_APP_NAMESPACE "audio.yup"
        TARGET_CONSOLE ON
        DEFINITIONS
            YUP_CLI_TEST_ROOT="${CMAKE_CURRENT_LIST_DIR}"
            YUP_CLI_TEST_YUP_ROOT="${yup_SOURCE_DIR}"
        MODULES
            ${library_target_name}
            GTest::gtest
            GTest::gtest_main)

    file (GLOB test_sources "${CMAKE_CURRENT_LIST_DIR}/tests/unit/*.cpp")
    source_group (TREE ${CMAKE_CURRENT_LIST_DIR}/ FILES ${test_sources})
    target_sources (${tests_target_name} PRIVATE ${test_sources})
endif()
