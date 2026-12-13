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

# ==== Prepare target
set (target_name yup_cli)
set (target_version "0.1.0")

project (${target_name} VERSION ${target_version})

# ==== Fetch YUP at a pinned commit (-DFETCHCONTENT_SOURCE_DIR_YUP=<dir> uses a local checkout instead)
set (YUP_CLI_YUP_COMMIT "d138723b07ba66edc5152fb3712aa33b97a53dec" CACHE STRING "The commit of YUP the tool is built with")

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
add_library (yup::yup_core ALIAS yup_core)

# ==== Prepare target
yup_standalone_app (
    TARGET_NAME ${target_name}
    TARGET_PRODUCT_NAME yup
    TARGET_VERSION ${target_version}
    TARGET_IDE_GROUP "Tools"
    TARGET_APP_NAMESPACE "audio.yup"
    TARGET_CONSOLE ON
    MODULES
        yup::yup_core)

# ==== Prepare sources
file (GLOB sources "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
source_group (TREE ${CMAKE_CURRENT_LIST_DIR}/ FILES ${sources})
target_sources (${target_name} PRIVATE ${sources})
target_compile_definitions (${target_name} PRIVATE YUP_CLI_VERSION="${target_version}")
