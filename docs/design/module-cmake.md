# Modules with CMake support (v1)

Some modules are more than sources to compile. `yup_cmajor` is the model: next
to its C++ it needs a CMake function the project calls
(`yup_add_cmajor_patch`), a script that runs when building, and a tool that
script downloads. `yup_dsp_jit` adds one more need: a tool built for the host
from sources.

A module of the framework keeps that CMake code in the `cmake/` folder of YUP,
which is always loaded. A module from a registry, a git repository or a path
ships it in its own folder and declares it. This page is the contract.

## What a module declares

```yaml
module:
  summary: Runs Faust programs as YUP audio processors
  categories: [dsp]
  platforms: [mac, windows, linux]
  cmake: cmake/acme_faust.cmake
  example: example
```

| Key of `module` | Meaning |
| --- | --- |
| `cmake` | The CMake file of the module, relative to its folder. It is included in every project that uses the module. |
| `example` | A folder with a `CMakeLists.txt` that uses the module. Required with `cmake`, so that its functions are built by the registry checks, optional otherwise. |

Everything the CMake file needs (other `.cmake` files, scripts, templates, the
sources of a tool) is in the module folder, so it is fetched, pinned and hashed
with the module.

## The CMake file

It is included once, after the framework and every package are added, in
dependency order. It defines what a project calls:

```cmake
include_guard (GLOBAL)

set (ACME_FAUST_TOOL "" CACHE FILEPATH "The faust executable (empty builds the pinned one)")

# acme_faust_add_program (<library_name> SOURCE <file.dsp>)
function (acme_faust_add_program library_name)
    ...
    add_custom_command (
        OUTPUT "${header_path}"
        COMMAND "${CMAKE_COMMAND}" -DSOURCE=${source_path} -DOUTPUT=${header_path}
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/acme_faust_generate.cmake"
        DEPENDS "${source_path}"
        VERBATIM)

    add_library (${library_name} INTERFACE)
    target_include_directories (${library_name} INTERFACE "${output_dir}")
endfunction()
```

and the project:

```cmake
yup_bootstrap_dependencies()

acme_faust_add_program (my_reverb SOURCE dsp/reverb.dsp)
target_link_libraries (${YUP_PROJECT_NAME} PRIVATE my_reverb)
```

Rules, so that modules never step on each other or on the project:

- It starts with `include_guard (GLOBAL)`.
- Functions and macros are named after the module: `acme_faust_...`, or
  `_acme_faust_...` for the ones a project should not call.
- Options and cache variables are named after it in uppercase: `ACME_FAUST_...`.
- Including it only defines things. It creates no target, changes no global
  flag or policy, runs no process and downloads nothing: the work is done by its
  functions, and preferably when building, as `yup_add_cmajor_patch` does.
- It finds its files with `CMAKE_CURRENT_LIST_DIR` and
  `CMAKE_CURRENT_FUNCTION_LIST_DIR`, never through the layout of a project.
- It calls only the public CMake API of YUP, the functions named `yup_...`.
- What a build step downloads is a pinned version, checked against a SHA-256
  written in the module.

`yup module check` enforces the first three and the existence of the files. The
others are for the review of the module.

## Tools built for the host

A module can ship the sources of a tool and have it built for the host by the
first build that needs it, as the YDSP compiler is. This needs one function of
YUP to be public, in the place of the three private copies it has today for the
YDSP compiler, the shader bundler and the YUI tool:

```cmake
yup_add_host_tool (<target>
    SOURCE_DIR       <folder with the CMakeLists.txt of the tool>
    EXECUTABLE_NAME  <name>
    OUTPUT_VARIABLE  <variable receiving the path of the executable>)
```

The tool is configured with the path of the framework and of the packages of
the project, so that it builds with the same sources. A module using it states
the YUP release that introduces the function as the lowest of its `yup` range.

## In the lock and the bootstrap

A package with CMake support has one more key:

```json
{
  "name": "acme_faust",
  "source": "registry",
  "cmake": "cmake/acme_faust.cmake"
}
```

`yup_bootstrap_dependencies()` adds every package with `yup_add_module`, then
includes the `cmake` file of each, dependencies first. A build therefore needs
nothing but the lock to know which CMake code it runs, and that code is covered
by the commit and the tree hash of the package.

## In the registry

- A version file has the same `cmake` and `example` keys, and the index repeats
  `cmake`, so that the CLI and the website can tell before anything is fetched.
- The checks build the `example` of the version on every platform it lists: the
  test project adds it with `add_subdirectory` after the dependencies, and
  builds the targets it defines.
- Every version is approved by a registry maintainer, like any other change.
  For the first version of a module that has `cmake`, and for each later one
  that changes it, the maintainer reads the CMake code.

## What a user is told

The CMake code of a module runs when a project is configured, with the rights
of whoever configures it, exactly as its C++ runs with the application. The
tools make that visible instead of pretending otherwise:

- `yup add` and `yup update` say when a package has, or gains, CMake support.
- `yup list` and `yup info` mark the packages that have it.
- The website shows it on the page of the module.
- `yup sync --locked` in CI guarantees that only the locked, hashed code runs.
