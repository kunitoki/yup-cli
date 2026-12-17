# ==============================================================================
#
#  Written by yup, the command line tool of YUP (https://github.com/kunitoki/yup-cli).
#  Do not edit it: `yup sync` writes it again.
#
#  It builds a project from its yup.lock alone. Include it before project(), to
#  get the YUP_* variables of the manifest, and call yup_bootstrap_dependencies()
#  after it, to add the framework and the packages the lock pins:
#
#      include (cmake/yup_bootstrap.cmake)
#
#      project (${YUP_PROJECT_NAME} VERSION ${YUP_PROJECT_VERSION})
#
#      yup_bootstrap_dependencies()
#
#      yup_standalone_app (
#          TARGET_NAME ${YUP_PROJECT_NAME}
#          TARGET_VERSION ${YUP_PROJECT_VERSION}
#          MODULES ${YUP_PROJECT_MODULES})
#
# ==============================================================================

include_guard (GLOBAL)

#==============================================================================

function (_yup_bootstrap_fail)
    list (JOIN ARGN "" text)
    message (FATAL_ERROR "yup: ${text}")
endfunction()

#==============================================================================
# Reads a value of a JSON document, an empty string when it is not there

function (_yup_bootstrap_json_get output json)
    string (JSON value ERROR_VARIABLE error GET "${json}" ${ARGN})
    if (error)
        set (value "")
    endif()

    set (${output} "${value}" PARENT_SCOPE)
endfunction()

#==============================================================================
# Reads an array of a JSON document as a list, an empty one when it is not there

function (_yup_bootstrap_json_list output json)
    set (items "")

    string (JSON count ERROR_VARIABLE error LENGTH "${json}" ${ARGN})
    if (NOT error AND count GREATER 0)
        math (EXPR last "${count} - 1")
        foreach (index RANGE ${last})
            string (JSON item GET "${json}" ${ARGN} ${index})
            list (APPEND items "${item}")
        endforeach()
    endif()

    set (${output} "${items}" PARENT_SCOPE)
endfunction()

#==============================================================================
# Sets YUP_<SECTION>_<KEY> for each key of a section of the lock: bundleId is BUNDLE_ID

function (_yup_bootstrap_export_section lock section)
    string (JSON count ERROR_VARIABLE error LENGTH "${lock}" ${section})
    if (error OR count EQUAL 0)
        return()
    endif()

    string (TOUPPER "${section}" prefix)
    math (EXPR last "${count} - 1")

    foreach (index RANGE ${last})
        string (JSON key MEMBER "${lock}" ${section} ${index})
        string (JSON type TYPE "${lock}" ${section} "${key}")

        if (type STREQUAL "ARRAY")
            _yup_bootstrap_json_list (value "${lock}" ${section} "${key}")
        else()
            string (JSON value GET "${lock}" ${section} "${key}")
        endif()

        string (REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" name "${key}")
        string (TOUPPER "${name}" name)

        set (YUP_${prefix}_${name} "${value}" PARENT_SCOPE)
    endforeach()
endfunction()

#==============================================================================
# The commit and the tree hash a folder of .yup was fetched at

function (_yup_bootstrap_read_stamp file output_commit output_tree_hash)
    set (commit "")
    set (tree_hash "")

    if (EXISTS "${file}")
        file (READ "${file}" stamp)
        _yup_bootstrap_json_get (commit "${stamp}" commit)
        _yup_bootstrap_json_get (tree_hash "${stamp}" treeHash)
    endif()

    set (${output_commit} "${commit}" PARENT_SCOPE)
    set (${output_tree_hash} "${tree_hash}" PARENT_SCOPE)
endfunction()

function (_yup_bootstrap_write_stamp file commit tree_hash)
    file (WRITE "${file}" "{\n  \"commit\": \"${commit}\",\n  \"treeHash\": \"${tree_hash}\"\n}\n")
endfunction()

#==============================================================================
# Makes a folder the checkout of one commit of a repository, with the line endings it is committed with

function (_yup_bootstrap_git folder)
    execute_process (
        COMMAND "${GIT_EXECUTABLE}" -C "${folder}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output)

    if (NOT result EQUAL 0)
        list (JOIN ARGN " " arguments)
        _yup_bootstrap_fail ("git ${arguments} failed:\n${output}")
    endif()
endfunction()

function (_yup_bootstrap_checkout repository commit folder)
    find_package (Git QUIET)
    if (NOT GIT_EXECUTABLE)
        _yup_bootstrap_fail ("git is needed to fetch ${repository}")
    endif()

    file (REMOVE_RECURSE "${folder}")
    file (MAKE_DIRECTORY "${folder}")

    _yup_bootstrap_git ("${folder}" init --quiet)
    _yup_bootstrap_git ("${folder}" config core.autocrlf false)
    _yup_bootstrap_git ("${folder}" config core.eol lf)
    _yup_bootstrap_git ("${folder}" fetch --quiet --depth 1 "${repository}" "${commit}")
    _yup_bootstrap_git ("${folder}" -c advice.detachedHead=false checkout --quiet FETCH_HEAD)
endfunction()

#==============================================================================
# The tree hash of a module folder: the SHA-256 of a line "<SHA-256 of the file>  <path>" for
# each of its files, sorted by path

function (_yup_bootstrap_tree_hash folder output)
    file (GLOB_RECURSE paths LIST_DIRECTORIES false RELATIVE "${folder}" "${folder}/*")
    list (FILTER paths EXCLUDE REGEX "(^|/)\\.git/")
    list (FILTER paths EXCLUDE REGEX "(^|/)(\\.DS_Store|Thumbs\\.db|desktop\\.ini)$")
    list (SORT paths COMPARE STRING CASE SENSITIVE)

    set (lines "")
    foreach (path IN LISTS paths)
        file (SHA256 "${folder}/${path}" hash)
        string (APPEND lines "${hash}  ${path}\n")
    endforeach()

    string (SHA256 hash "${lines}")
    set (${output} "sha256-${hash}" PARENT_SCOPE)
endfunction()

#==============================================================================
# Adds the framework and the packages of yup.lock, fetching what .yup does not have yet. It gives
# the CMake files of the packages that have one, for the caller to include, dependencies first

function (_yup_bootstrap_add_dependencies output_cmake_files)
    get_filename_component (root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set (store "${root}/.yup")

    file (READ "${root}/yup.lock" lock)

    if (NOT EXISTS "${store}/.gitignore")
        file (WRITE "${store}/.gitignore" "*\n")
    endif()

    # ==== The framework
    _yup_bootstrap_json_get (framework_source "${lock}" yup source)
    _yup_bootstrap_json_get (framework_version "${lock}" yup version)

    if (framework_source STREQUAL "path")
        _yup_bootstrap_json_get (framework_path "${lock}" yup path)
        get_filename_component (framework "${framework_path}" ABSOLUTE BASE_DIR "${root}")
    else()
        _yup_bootstrap_json_get (framework_git "${lock}" yup git)
        _yup_bootstrap_json_get (framework_commit "${lock}" yup commit)
        set (framework "${store}/yup")

        _yup_bootstrap_read_stamp ("${store}/yup.json" stamp_commit stamp_tree_hash)
        if (NOT stamp_commit STREQUAL framework_commit OR NOT EXISTS "${framework}/CMakeLists.txt")
            message (STATUS "yup: fetching YUP ${framework_version}")
            _yup_bootstrap_checkout ("${framework_git}" "${framework_commit}" "${framework}")
            _yup_bootstrap_write_stamp ("${store}/yup.json" "${framework_commit}" "")
        endif()
    endif()

    if (NOT EXISTS "${framework}/CMakeLists.txt")
        _yup_bootstrap_fail ("${framework} is not a checkout of YUP")
    endif()

    # A project sets the options of YUP before calling this: only what a project never wants is turned off
    foreach (option YUP_BUILD_EXAMPLES YUP_BUILD_TESTS)
        if (NOT DEFINED ${option})
            set (${option} OFF)
        endif()
    endforeach()

    # Only what the targets of the project need of the framework is built, not everything it has
    add_subdirectory ("${framework}" "${CMAKE_BINARY_DIR}/_yup/framework" EXCLUDE_FROM_ALL)

    # ==== The packages
    set (names "")

    string (JSON count ERROR_VARIABLE error LENGTH "${lock}" packages)
    if (NOT error AND count GREATER 0)
        math (EXPR last "${count} - 1")

        foreach (index RANGE ${last})
            _yup_bootstrap_json_get (name "${lock}" packages ${index} name)
            _yup_bootstrap_json_get (source "${lock}" packages ${index} source)
            _yup_bootstrap_json_get (package_${name}_vendor "${lock}" packages ${index} vendor)
            _yup_bootstrap_json_get (package_${name}_cmake "${lock}" packages ${index} cmake)
            _yup_bootstrap_json_list (package_${name}_dependencies "${lock}" packages ${index} dependencies)
            list (APPEND names "${name}")

            if (source STREQUAL "path")
                _yup_bootstrap_json_get (path "${lock}" packages ${index} path)
                get_filename_component (package_${name}_folder "${path}" ABSOLUTE BASE_DIR "${root}")
                continue()
            endif()

            _yup_bootstrap_json_get (git "${lock}" packages ${index} git)
            _yup_bootstrap_json_get (commit "${lock}" packages ${index} commit)
            _yup_bootstrap_json_get (subdir "${lock}" packages ${index} subdir)
            _yup_bootstrap_json_get (tree_hash "${lock}" packages ${index} treeHash)

            set (folder "${store}/packages/${name}")
            set (package_${name}_folder "${folder}")

            _yup_bootstrap_read_stamp ("${folder}.json" stamp_commit stamp_tree_hash)
            if (stamp_commit STREQUAL commit AND stamp_tree_hash STREQUAL tree_hash AND IS_DIRECTORY "${folder}")
                continue()
            endif()

            message (STATUS "yup: fetching ${name}")
            set (checkout "${store}/tmp/${name}")
            _yup_bootstrap_checkout ("${git}" "${commit}" "${checkout}")

            if (NOT IS_DIRECTORY "${checkout}/${subdir}")
                _yup_bootstrap_fail ("${git} has no folder ${subdir} at ${commit}")
            endif()

            file (REMOVE_RECURSE "${folder}")
            file (COPY "${checkout}/${subdir}/" DESTINATION "${folder}" PATTERN ".git" EXCLUDE)
            file (REMOVE_RECURSE "${checkout}")

            _yup_bootstrap_tree_hash ("${folder}" fetched_tree_hash)
            if (NOT fetched_tree_hash STREQUAL tree_hash)
                file (REMOVE_RECURSE "${folder}")
                _yup_bootstrap_fail ("${name} is not what yup.lock pins: its tree hash is ${fetched_tree_hash} and not ${tree_hash}")
            endif()

            _yup_bootstrap_write_stamp ("${folder}.json" "${commit}" "${tree_hash}")
        endforeach()
    endif()

    # ==== A package is added after the packages it depends on
    set (waiting ${names})
    set (ordered "")

    while (waiting)
        set (added "")

        foreach (name IN LISTS waiting)
            set (is_ready ON)

            foreach (dependency IN LISTS package_${name}_dependencies)
                if (dependency IN_LIST waiting AND NOT dependency IN_LIST added AND NOT dependency STREQUAL name)
                    set (is_ready OFF)
                endif()
            endforeach()

            if (is_ready)
                list (APPEND added "${name}")
            endif()
        endforeach()

        if (NOT added)
            _yup_bootstrap_fail ("the packages ${waiting} depend on each other")
        endif()

        list (APPEND ordered ${added})
        list (REMOVE_ITEM waiting ${added})
    endwhile()

    foreach (name IN LISTS ordered)
        yup_add_module ("${package_${name}_folder}" "" "Packages")
        add_library (${package_${name}_vendor}::${name} ALIAS ${name})
    endforeach()

    # ==== The CMake file of the packages that have one: docs/design/module-cmake.md
    set (cmake_files "")
    foreach (name IN LISTS ordered)
        if (package_${name}_cmake)
            list (APPEND cmake_files "${package_${name}_folder}/${package_${name}_cmake}")
        endif()
    endforeach()

    set (${output_cmake_files} "${cmake_files}" PARENT_SCOPE)

    # ==== What the project links exists
    _yup_bootstrap_json_list (direct "${lock}" dependencies)

    string (JSON count ERROR_VARIABLE error LENGTH "${lock}" groups)
    if (NOT error AND count GREATER 0)
        math (EXPR last "${count} - 1")
        foreach (index RANGE ${last})
            string (JSON group MEMBER "${lock}" groups ${index})
            _yup_bootstrap_json_list (group_dependencies "${lock}" groups "${group}")
            list (APPEND direct ${group_dependencies})
        endforeach()
    endif()

    foreach (name IN LISTS direct)
        if (NOT TARGET ${name})
            _yup_bootstrap_fail ("${name} is neither a module of YUP ${framework_version} nor a package of yup.lock: run `yup sync`")
        endif()
    endforeach()
endfunction()

#==============================================================================
# What a project calls after project(). It is a macro for what has to happen in the scope of the
# project: the languages of Apple platforms, which the modules of YUP are written in but that only
# the project can enable for its targets, and the CMake files of the packages

macro (yup_bootstrap_dependencies)
    if (APPLE)
        enable_language (OBJC OBJCXX)
    endif()

    # Makefiles and Ninja build one configuration, chosen when configuring. Without one neither
    # NDEBUG nor a debug macro is defined, which the VST3 SDK refuses to compile: build Debug then
    get_property (_yup_bootstrap_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

    if (NOT _yup_bootstrap_is_multi_config AND NOT CMAKE_BUILD_TYPE)
        set (CMAKE_BUILD_TYPE "Debug" CACHE STRING "The configuration to build: Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
        message (STATUS "yup: no CMAKE_BUILD_TYPE was given, building Debug")
    endif()

    unset (_yup_bootstrap_is_multi_config)

    _yup_bootstrap_add_dependencies (_yup_bootstrap_cmake_files)

    foreach (_yup_bootstrap_cmake_file IN LISTS _yup_bootstrap_cmake_files)
        include ("${_yup_bootstrap_cmake_file}")
    endforeach()

    unset (_yup_bootstrap_cmake_file)
    unset (_yup_bootstrap_cmake_files)
endmacro()

# Whether a module brings in yup_gui, directly or through another module.
function (yup_module_requires_gui module output)
    set (pending "${module}")
    set (visited "")
    while (NOT "${pending}" STREQUAL "")
        list (POP_FRONT pending current)
        if (NOT TARGET "${current}" OR current IN_LIST visited)
            continue()
        endif()
        list (APPEND visited "${current}")
        get_target_property (name "${current}" NAME)
        if (name STREQUAL "yup_gui")
            set (${output} ON PARENT_SCOPE)
            return()
        endif()
        get_property (dependencies TARGET "${current}" PROPERTY YUP_MODULE_DEPENDENCIES)
        list (APPEND pending ${dependencies})
    endwhile()
    set (${output} OFF PARENT_SCOPE)
endfunction()

# The module tests provide an ordinary main(), including for Windows GUI targets.
function (yup_module_test_target target module)
    yup_module_requires_gui ("${module}" gui)
    set (console ON)
    if (gui)
        set (console OFF)
    endif()

    yup_standalone_app (
        TARGET_NAME ${target}
        TARGET_VERSION ${YUP_PROJECT_VERSION}
        TARGET_CONSOLE ${console}
        MODULES ${module})

    if (gui AND MSVC)
        target_link_options (${target} PRIVATE /ENTRY:mainCRTStartup)
    endif()
endfunction()

#==============================================================================
# Read the lock, and set the variables of the project

get_filename_component (_yup_bootstrap_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

if (NOT EXISTS "${_yup_bootstrap_root}/yup.lock")
    _yup_bootstrap_fail ("there is no yup.lock in ${_yup_bootstrap_root}: run `yup sync`")
endif()

file (READ "${_yup_bootstrap_root}/yup.lock" _yup_bootstrap_lock)

_yup_bootstrap_json_get (_yup_bootstrap_text "${_yup_bootstrap_lock}" lockVersion)
if (NOT _yup_bootstrap_text STREQUAL "1")
    _yup_bootstrap_fail ("yup.lock has the version '${_yup_bootstrap_text}', which this bootstrap can't read: update yup, then run `yup sync`")
endif()

# A build never uses a lock that the manifest has moved away from
if (EXISTS "${_yup_bootstrap_root}/yup.yaml")
    file (READ "${_yup_bootstrap_root}/yup.yaml" _yup_bootstrap_manifest)
    string (REPLACE "\r\n" "\n" _yup_bootstrap_manifest "${_yup_bootstrap_manifest}")
    string (SHA256 _yup_bootstrap_manifest "${_yup_bootstrap_manifest}")

    _yup_bootstrap_json_get (_yup_bootstrap_text "${_yup_bootstrap_lock}" manifestHash)
    if (NOT _yup_bootstrap_text STREQUAL "sha256-${_yup_bootstrap_manifest}")
        if (YUP_ALLOW_STALE_LOCK)
            message (WARNING "yup: yup.yaml changed since yup.lock was written: run `yup sync`")
        else()
            _yup_bootstrap_fail ("yup.yaml changed since yup.lock was written: run `yup sync`, or configure with -DYUP_ALLOW_STALE_LOCK=ON")
        endif()
    endif()
endif()

foreach (_yup_bootstrap_text IN ITEMS project app plugin custom)
    _yup_bootstrap_export_section ("${_yup_bootstrap_lock}" ${_yup_bootstrap_text})
endforeach()

_yup_bootstrap_json_list (YUP_PROJECT_MODULES "${_yup_bootstrap_lock}" dependencies)

string (JSON _yup_bootstrap_count ERROR_VARIABLE _yup_bootstrap_error LENGTH "${_yup_bootstrap_lock}" groups)
if (NOT _yup_bootstrap_error AND _yup_bootstrap_count GREATER 0)
    math (EXPR _yup_bootstrap_count "${_yup_bootstrap_count} - 1")

    foreach (_yup_bootstrap_index RANGE ${_yup_bootstrap_count})
        string (JSON _yup_bootstrap_text MEMBER "${_yup_bootstrap_lock}" groups ${_yup_bootstrap_index})
        string (TOUPPER "${_yup_bootstrap_text}" _yup_bootstrap_manifest)
        _yup_bootstrap_json_list (YUP_PROJECT_MODULES_${_yup_bootstrap_manifest} "${_yup_bootstrap_lock}" groups "${_yup_bootstrap_text}")
    endforeach()
endif()

unset (_yup_bootstrap_root)
unset (_yup_bootstrap_lock)
unset (_yup_bootstrap_text)
unset (_yup_bootstrap_manifest)
unset (_yup_bootstrap_count)
unset (_yup_bootstrap_error)
unset (_yup_bootstrap_index)
