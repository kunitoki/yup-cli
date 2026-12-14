# /// script
# requires-python = ">=3.11"
# ///
# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Builds a real project through cmake/yup_bootstrap.cmake, with a real checkout of YUP.

It is slow, since it compiles yup_core: `just test` does not run it, `just test_bootstrap` does.

Run with: uv run tests/test_bootstrap.py /path/to/yup /path/to/a/checkout/of/YUP
"""

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

BINARY = str(Path(sys.argv.pop(1)).resolve())
FRAMEWORK = Path(sys.argv.pop(1)).resolve()

MANIFEST = """manifest: 1

project:
  name: Demo
  version: 0.3.0
  bundleId: com.example.demo

plugin:
  isSynth: true
  formats: [clap, vst3]

custom:
  greeting: hello

yup:
  path: {framework}

dependencies:
  yup_core:
  acme_hello: {{ path: ../acme_hello }}
  acme_tools: {{ git: {tools}, subdir: acme_tools }}

groups:
  test:
    yup_events:
"""

CMAKELISTS = """cmake_minimum_required (VERSION 3.31)

include (cmake/yup_bootstrap.cmake)

project (${YUP_PROJECT_NAME} VERSION ${YUP_PROJECT_VERSION})

yup_bootstrap_dependencies()

foreach (target acme::acme_hello acme::acme_tools yup::yup_core)
    if (NOT TARGET ${target})
        message (FATAL_ERROR "${target} is missing")
    endif()
endforeach()

# What the module acme_tools brings: a function, defined by its CMake file
acme_tools_add_greeting (greeting TEXT "${YUP_CUSTOM_GREETING}")

yup_standalone_app (
    TARGET_NAME ${YUP_PROJECT_NAME}
    TARGET_VERSION ${YUP_PROJECT_VERSION}
    TARGET_CONSOLE ON
    MODULES ${YUP_PROJECT_MODULES})

target_sources (${YUP_PROJECT_NAME} PRIVATE source/main.cpp)
target_link_libraries (${YUP_PROJECT_NAME} PRIVATE greeting)
target_compile_definitions (${YUP_PROJECT_NAME} PRIVATE DEMO_VERSION="${YUP_PROJECT_VERSION}")

file (WRITE "${CMAKE_BINARY_DIR}/variables.txt"
    "name=${YUP_PROJECT_NAME}\\n"
    "bundle=${YUP_PROJECT_BUNDLE_ID}\\n"
    "synth=${YUP_PLUGIN_IS_SYNTH}\\n"
    "formats=${YUP_PLUGIN_FORMATS}\\n"
    "modules=${YUP_PROJECT_MODULES}\\n"
    "test=${YUP_PROJECT_MODULES_TEST}\\n")
"""

MAIN = """#include <yup_core/yup_core.h>

#include <acme_hello/acme_hello.h>
#include <acme_tools/acme_tools.h>

#include <greeting.h>

#include <iostream>

int main()
{
    std::cout << acme::hello() << " " << acme::shout (ACME_GREETING) << " " << DEMO_VERSION << std::endl;
    return 0;
}
"""


def declaration(name, description):
    return (
        "/*\n  BEGIN_YUP_MODULE_DECLARATION\n\n"
        f"    ID:               {name}\n"
        "    vendor:           acme\n"
        "    version:          1.0.0\n"
        f"    name:             {name}\n"
        f"    description:      {description}\n"
        "    license:          ISC\n\n"
        "    dependencies:     yup_core\n\n"
        "  END_YUP_MODULE_DECLARATION\n*/\n\n#pragma once\n\n#include <yup_core/yup_core.h>\n\n"
    )


class BootstrapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        cls.root = Path(cls.folder.name).resolve()
        cls.project = cls.root / "project"

        # A module that is a folder, with a source to compile
        cls.write("acme_hello/acme_hello.h", declaration("acme_hello", "Says hello.") + "namespace acme\n{\nyup::String hello();\n}\n")
        cls.write("acme_hello/acme_hello.cpp", '#include "acme_hello.h"\n\nnamespace acme\n{\nyup::String hello() { return "hello from a path"; }\n}\n')

        # A module of a repository, which brings a CMake function with it
        cls.write(
            "tools/acme_tools/acme_tools.h",
            declaration("acme_tools", "Shouts.") + "namespace acme\n{\ninline yup::String shout (const yup::String& text) { return text.toUpperCase(); }\n}\n",
        )
        cls.write(
            "tools/acme_tools/yup.yaml",
            'manifest: 1\n\nmodule:\n  summary: Shouts\n  categories: [utilities]\n  platforms: [mac, windows, linux]\n  cmake: cmake/acme_tools.cmake\n  example: example\n\nyup:\n  version: ">=2.0"\n\ndependencies:\n  yup_core:\n',
        )
        cls.write(
            "tools/acme_tools/cmake/acme_tools.cmake",
            "include_guard (GLOBAL)\n\n"
            "# acme_tools_add_greeting (<library_name> TEXT <text>): a library whose greeting.h defines ACME_GREETING\n"
            "function (acme_tools_add_greeting library_name)\n"
            '    cmake_parse_arguments (ACME_ARG "" "TEXT" "" ${ARGN})\n'
            '    set (output_dir "${CMAKE_CURRENT_BINARY_DIR}/${library_name}")\n'
            '    file (CONFIGURE OUTPUT "${output_dir}/greeting.h" CONTENT "#define ACME_GREETING \\"${ACME_ARG_TEXT}\\"\\n")\n'
            "    add_library (${library_name} INTERFACE)\n"
            '    target_include_directories (${library_name} INTERFACE "${output_dir}")\n'
            "endfunction()\n",
        )
        cls.write("tools/acme_tools/example/CMakeLists.txt", 'acme_tools_add_greeting (example_greeting TEXT "hi")\n')
        cls.write("tools/acme_tools/.clang-format", "BasedOnStyle: LLVM\n")
        cls.write("tools/acme_tools/LICENSE", "ISC\n")
        cls.write("tools/README.md", "Not part of the module\n")

        cls.run_checked(["git", "-C", str(cls.root / "tools"), "init", "--quiet", "--initial-branch", "main"])
        cls.run_checked(["git", "-C", str(cls.root / "tools"), "add", "--all"])
        cls.run_checked(["git", "-C", str(cls.root / "tools"), "-c", "user.name=yup", "-c", "user.email=yup@example.com", "-c", "commit.gpgsign=false", "commit", "--quiet", "--message", "tools"])

        cls.write("project/yup.yaml", MANIFEST.format(framework=FRAMEWORK.as_posix(), tools=(cls.root / "tools").as_posix()))
        cls.write("project/CMakeLists.txt", CMAKELISTS)
        cls.write("project/source/main.cpp", MAIN)

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    @classmethod
    def write(cls, path, text):
        file = cls.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")

    @classmethod
    def run_checked(cls, command, cwd=None):
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=1800)
        if result.returncode != 0:
            raise AssertionError(f"{' '.join(map(str, command))} failed:\n{result.stdout[-4000:]}\n{result.stderr[-4000:]}")
        return result

    def configure(self, *args, folder="build", build_type="Release"):
        configuration = [f"-DCMAKE_BUILD_TYPE={build_type}"] if build_type else []
        return subprocess.run(["cmake", "-S", ".", "-B", folder, *configuration, *args], cwd=self.project, capture_output=True, text=True, timeout=1800)

    def sync(self):
        return json.loads(self.run_checked([BINARY, "sync", "--json"], cwd=self.project).stdout)

    def variables(self):
        lines = (self.project / "build/variables.txt").read_text().splitlines()
        return dict(line.split("=", 1) for line in lines)

    # The tests share one build folder and run in the order of their names

    def test_1_a_synced_project_builds_and_runs(self):
        document = self.sync()
        self.assertEqual(document["data"]["fetched"], ["acme_tools"])
        self.assertTrue((self.project / ".yup/packages/acme_tools/.clang-format").exists())

        configured = self.configure()
        self.assertEqual(configured.returncode, 0, configured.stdout[-6000:] + configured.stderr[-6000:])
        self.assertNotIn("yup: fetching", configured.stdout, "what yup sync fetched is used as it is")

        self.assertEqual(
            self.variables(),
            {
                "name": "Demo",
                "bundle": "com.example.demo",
                "synth": "ON",
                "formats": "clap;vst3",
                "modules": "yup_core;acme_hello;acme_tools",
                "test": "yup_events",
            },
        )

        self.run_checked(["cmake", "--build", "build", "--config", "Release", "--parallel"], cwd=self.project)

        executables = [file for file in (self.project / "build").rglob("Demo*") if file.is_file() and file.suffix in ("", ".exe") and "CMakeFiles" not in file.parts]
        self.assertEqual(len(executables), 1, executables)
        self.assertEqual(self.run_checked([str(executables[0])]).stdout.strip(), "hello from a path HELLO 0.3.0")

    def test_1_b_a_plain_configure_builds_a_configuration(self):
        configured = self.configure(folder="build-plain", build_type=None)
        self.assertEqual(configured.returncode, 0, configured.stdout[-6000:] + configured.stderr[-6000:])

        cache = (self.project / "build-plain/CMakeCache.txt").read_text()

        if "CMAKE_CONFIGURATION_TYPES:" not in cache:
            self.assertIn("CMAKE_BUILD_TYPE:STRING=Debug", cache)
            self.assertIn("yup: no CMAKE_BUILD_TYPE was given, building Debug", configured.stdout)

        # A configuration that is asked for is the one that is built
        self.assertNotIn("no CMAKE_BUILD_TYPE", self.configure(folder="build-plain").stdout)
        self.assertIn("CMAKE_BUILD_TYPE:STRING=Release", (self.project / "build-plain/CMakeCache.txt").read_text())

    def test_2_a_fresh_clone_fetches_what_the_lock_pins(self):
        """Without .yup, as after a clone, CMake fetches the package and checks it against the lock."""
        shutil.rmtree(self.project / ".yup")
        shutil.rmtree(self.project / "build")

        configured = self.configure()
        self.assertEqual(configured.returncode, 0, configured.stdout[-6000:] + configured.stderr[-6000:])
        self.assertIn("yup: fetching acme_tools", configured.stdout)

        lock = json.loads((self.project / "yup.lock").read_text())
        package = next(package for package in lock["packages"] if package["name"] == "acme_tools")
        stamp = json.loads((self.project / ".yup/packages/acme_tools.json").read_text())
        self.assertEqual(stamp, {"commit": package["commit"], "treeHash": package["treeHash"]})
        self.assertEqual((self.project / ".yup/.gitignore").read_text(), "*\n")
        self.assertFalse((self.project / ".yup/packages/acme_tools/.git").exists())
        self.assertFalse((self.project / ".yup/tmp/acme_tools").exists())

        # The tool agrees with what CMake fetched and hashed
        data = self.sync()["data"]
        self.assertEqual((data["lockChanged"], data["fetched"]), (False, []))

    def test_3_a_changed_manifest_stops_the_build_until_it_is_synced(self):
        manifest = self.project / "yup.yaml"
        manifest.write_text(manifest.read_text() + "\n# A comment is a change too\n", newline="\n")

        configured = self.configure()
        self.assertNotEqual(configured.returncode, 0)
        self.assertIn("yup.yaml changed since yup.lock was written", configured.stderr)

        allowed = self.configure("-DYUP_ALLOW_STALE_LOCK=ON")
        self.assertEqual(allowed.returncode, 0, allowed.stderr[-6000:])
        self.assertIn("yup.yaml changed since yup.lock was written", allowed.stderr)

        self.sync()
        synced = self.configure("-DYUP_ALLOW_STALE_LOCK=OFF")
        self.assertEqual(synced.returncode, 0, synced.stderr[-6000:])

    def test_4_a_package_that_is_not_what_the_lock_pins_stops_the_build(self):
        lock_file = self.project / "yup.lock"
        original = lock_file.read_text()
        lock = json.loads(original)

        package = next(package for package in lock["packages"] if package["name"] == "acme_tools")
        package["treeHash"] = "sha256-" + "0" * 64
        lock_file.write_text(json.dumps(lock, indent=2) + "\n", newline="\n")

        configured = self.configure()
        self.assertNotEqual(configured.returncode, 0)
        self.assertIn("acme_tools is not what yup.lock pins", configured.stderr)
        self.assertFalse((self.project / ".yup/packages/acme_tools").exists())

        lock_file.write_text(original, newline="\n")
        restored = self.configure()
        self.assertEqual(restored.returncode, 0, restored.stderr[-6000:])


if __name__ == "__main__":
    unittest.main()
