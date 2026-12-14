# /// script
# requires-python = ">=3.11"
# dependencies = ["jsonschema>=4.20"]
# ///
# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Tests the tool from the outside, as a person or a program runs it.

Run with: uv run tests/test_cli.py /path/to/yup
"""

import hashlib
import http.server
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

BINARY = str(Path(sys.argv.pop(1)).resolve())
ROOT = Path(__file__).resolve().parent.parent


def load_schema(name):
    return Draft202012Validator(json.loads((ROOT / f"schemas/{name}.schema.json").read_text(encoding="utf-8")))


OUTPUT_SCHEMA = load_schema("cli-output-v1")
LOCK_SCHEMA = load_schema("yup-lock-v1")

MODULE_HEADER = """/*
  BEGIN_YUP_MODULE_DECLARATION

    ID:               acme_gain
    vendor:           acme
    version:          1.2.3
    name:             Acme gain
    description:      A gain stage.
    license:          ISC

    dependencies:     yup_core

  END_YUP_MODULE_DECLARATION
*/

#pragma once
"""

MODULE_MANIFEST = """manifest: 1

module:
  summary: A gain stage
  categories: [dsp]
  platforms: [mac, windows, linux]

yup:
  version: ">=2.0"

dependencies:
  yup_core:
"""

MODULE_CMAKE = """include_guard (GLOBAL)

set (ACME_GAIN_TOOL "" CACHE FILEPATH "The tool to use")
option (ACME_GAIN_FAST "Use the fast path" ON)

function (acme_gain_add_table library_name)
    _acme_gain_check (${library_name})
    add_library (${library_name} INTERFACE)
endfunction()

macro (_acme_gain_check name)
endmacro()
"""


def tree_hash(folder):
    """The tree hash of docs/design/manifest-and-lock.md, written a second time to check the tool against."""
    skipped = (".DS_Store", "Thumbs.db", "desktop.ini")
    paths = sorted(
        (file.relative_to(folder).as_posix().encode("utf-8"), file)
        for file in folder.rglob("*")
        if file.is_file() and ".git" not in file.relative_to(folder).parts and file.name not in skipped
    )
    lines = b"".join(hashlib.sha256(file.read_bytes()).hexdigest().encode() + b"  " + path + b"\n" for path, file in paths)
    return "sha256-" + hashlib.sha256(lines).hexdigest()


def declaration(name, vendor="acme", version="1.2.3", dependencies="yup_core"):
    """The master header of a module."""
    return (
        "/*\n  BEGIN_YUP_MODULE_DECLARATION\n\n"
        f"    ID:               {name}\n"
        f"    vendor:           {vendor}\n"
        f"    version:          {version}\n"
        f"    name:             {name}\n"
        "    description:      A module.\n"
        "    license:          ISC\n\n"
        f"    dependencies:     {dependencies}\n\n"
        "  END_YUP_MODULE_DECLARATION\n*/\n\n#pragma once\n"
    )


def manifest_hash(file):
    return "sha256-" + hashlib.sha256(file.read_bytes().replace(b"\r\n", b"\n")).hexdigest()


class CliTestCase(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.root = Path(self.folder.name).resolve()

        # The registry of the tests has no module, unless a test makes another: the marketplace is never asked
        (self.root / "empty-index").mkdir()
        (self.root / "empty-index/config.json").write_text('{ "index": 1, "name": "empty", "repository": "nowhere", "minimumCli": "0.1.0", "generated": "2026-12-14T00:00:00Z" }\n')

    def run_tool(self, *args, env=None):
        environment = {key: value for key, value in os.environ.items() if key not in ("CI", "NO_COLOR") and not key.startswith("YUP_")}
        environment.update({"YUP_HOME": str(self.root / "home"), "YUP_REGISTRY": str(self.root / "empty-index")})
        environment.update(env or {})
        return subprocess.run([BINARY, *args], cwd=self.root, env=environment, capture_output=True, text=True, timeout=60)

    def run_json(self, *args, exit_code=0):
        """Runs the tool with --json, checks the document it prints and returns it."""
        result = self.run_tool(*args, "--json")
        self.assertEqual(result.returncode, exit_code, result.stderr)
        self.assertEqual(result.stderr, "")
        self.assertEqual(result.stdout.count("\n"), 1, "one document on one line")

        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        self.assertEqual(document["ok"], exit_code == 0)

        if exit_code != 0:
            self.assertEqual(document["error"]["exit"], exit_code)

        return document

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")

    def make_module(self, header=MODULE_HEADER, manifest=MODULE_MANIFEST, name="acme_gain"):
        self.write(f"{name}/{name}.h", header)
        self.write(f"{name}/{name}.cpp", f'#include "{name}.h"\n')
        self.write(f"{name}/dsp/acme_Gain.h", "struct Gain {};\n")
        self.write(f"{name}/LICENSE", "ISC\n")

        if manifest is not None:
            self.write(f"{name}/yup.yaml", manifest)

        return self.root / name

    def module_problems(self, *args):
        """Runs 'module check' on a module that has problems and returns them."""
        document = self.run_json("module", "check", *(args or ["acme_gain"]), exit_code=12)
        self.assertEqual(document["command"], "module check")
        self.assertEqual(document["error"]["code"], "validation_failed")

        problems = document["error"]["details"]["problems"]
        self.assertIn(f"{len(problems)} problem", document["error"]["message"])
        return problems

    def assert_problem(self, problems, text):
        self.assertTrue(any(text in problem for problem in problems), f"no problem tells '{text}': {problems}")

    def git(self, folder, *args):
        """Runs git in a folder, whatever the configuration of the machine, and returns what it printed."""
        settings = ["-c", "user.name=yup", "-c", "user.email=yup@example.com", "-c", "commit.gpgsign=false", "-c", "tag.gpgsign=false"]
        result = subprocess.run(["git", "-C", str(folder), *settings, *args], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.strip()

    def commit(self, folder, message="change"):
        """Commits everything in a folder, making it a repository first, and returns the commit."""
        if not (folder / ".git").exists():
            self.git(folder, "init", "--quiet", "--initial-branch", "main")

        self.git(folder, "add", "--all")
        self.git(folder, "commit", "--quiet", "--message", message)
        return self.git(folder, "rev-parse", "HEAD")


class CliTests(CliTestCase):
    # ==== version

    def test_version_prints_the_name_and_a_semantic_version(self):
        for args in (["version"], ["--version"], ["-V"]):
            result = self.run_tool(*args)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertRegex(result.stdout, r"^yup \d+\.\d+\.\d+\n$")
            self.assertEqual(result.stderr, "")

    def test_version_is_the_one_of_the_version_file_wherever_the_tool_tells_it(self):
        version = (ROOT / "VERSION").read_text().strip()
        self.assertEqual(self.run_tool("version").stdout, f"yup {version}\n")
        self.assertEqual(self.run_json("help")["data"]["version"], version)

        # The locks the tool writes tell which version wrote them
        self.write("framework/modules/yup_core/yup_core.h", declaration("yup_core", "yup", "9.1.0", ""))
        self.write("framework/CMakeLists.txt", "project (yup)\n")
        self.write("project/yup.yaml", "manifest: 1\n\nproject:\n  name: Demo\n  version: 3.2.1\n\nyup:\n  path: ../framework\n\ndependencies:\n  yup_core:\n")
        self.assertEqual(self.run_tool("-C", "project", "sync").returncode, 0)
        self.assertEqual(json.loads((self.root / "project/yup.lock").read_text())["generator"], f"yup {version}")

    def test_version_as_json_tells_the_tool_and_the_framework_it_was_built_with(self):
        document = self.run_json("version")
        self.assertEqual(document["command"], "version")
        self.assertRegex(document["data"]["version"], r"^\d+\.\d+\.\d+$")
        self.assertRegex(document["data"]["yup"], r"^\d+\.\d+\.\d+$")

    def test_version_refuses_an_argument(self):
        document = self.run_json("version", "now", exit_code=2)
        self.assertEqual(document["error"]["code"], "usage")
        self.assertIn("'now'", document["error"]["message"])

    # ==== help

    def test_no_arguments_is_the_help(self):
        bare = self.run_tool()
        self.assertEqual(bare.returncode, 0, bare.stderr)
        self.assertIn("Usage: yup [options] <command> [arguments]", bare.stdout)
        self.assertEqual(bare.stdout, self.run_tool("help").stdout)
        self.assertEqual(bare.stdout, self.run_tool("--help").stdout)

    def test_help_lists_every_command_and_global_option(self):
        text = self.run_tool("help").stdout
        document = self.run_json("help")

        for command in document["data"]["commands"]:
            self.assertIn(command["usage"].removeprefix("yup "), text)
            self.assertTrue(command["summary"])

        for option in document["data"]["globalOptions"]:
            for name in option["names"]:
                self.assertIn(name, text)

        names = [command["name"] for command in document["data"]["commands"]]
        self.assertIn("help", names)
        self.assertIn("version", names)
        self.assertEqual(len(names), len(set(names)))

    def test_help_of_a_command_is_the_same_however_it_is_asked(self):
        asked = self.run_tool("help", "version")
        self.assertEqual(asked.returncode, 0, asked.stderr)
        self.assertIn("Usage: yup version", asked.stdout)
        self.assertEqual(asked.stdout, self.run_tool("version", "--help").stdout)
        self.assertEqual(asked.stdout, self.run_tool("-h", "version").stdout)

        document = self.run_json("help", "version")
        self.assertEqual([command["name"] for command in document["data"]["commands"]], ["version"])

    def test_help_of_an_unknown_command_is_a_usage_error(self):
        document = self.run_json("help", "nothing", exit_code=2)
        self.assertEqual(document["command"], "help")
        self.assertEqual(document["error"]["code"], "usage")

    def test_exit_codes_are_the_documented_ones(self):
        """The table of docs/design/cli.md and the tool tell the same exit codes."""
        design = (ROOT / "docs/design/cli.md").read_text(encoding="utf-8")
        documented = {int(code): name for code, name in re.findall(r"^\| (\d+) \| `(\w+)` \|", design, re.MULTILINE)}
        documented[0] = "ok"

        told = {entry["code"]: entry["name"] for entry in self.run_json("help")["data"]["exitCodes"]}
        self.assertEqual(told, documented)
        self.assertEqual(sorted(told), list(range(13)))

    # ==== global options

    def test_global_options_are_taken_before_and_after_the_command(self):
        before = self.run_tool("--json", "version")
        after = self.run_tool("version", "--json")
        self.assertEqual(before.returncode, 0, before.stderr)
        self.assertEqual(before.stdout, after.stdout)

        for args in (["--quiet", "version"], ["version", "-v"], ["--no-input", "--offline", "version"], ["--color", "never", "version"], ["version", "--color=always"]):
            result = self.run_tool(*args)
            self.assertEqual(result.returncode, 0, f"{args}: {result.stderr}")

    def test_color_takes_only_its_three_values(self):
        document = self.run_json("--color", "blue", "version", exit_code=2)
        self.assertEqual(document["error"]["code"], "usage")

    def test_directory_runs_in_that_folder_or_fails(self):
        (self.root / "project").mkdir()

        for args in (["--directory", "project", "version"], ["-C", "project", "version"], ["version", "--directory=project"]):
            result = self.run_tool(*args)
            self.assertEqual(result.returncode, 0, f"{args}: {result.stderr}")

        document = self.run_json("--directory", "missing", "version", exit_code=2)
        self.assertIn("'missing'", document["error"]["message"])

    # ==== errors

    def test_unknown_command_is_a_usage_error_on_stderr(self):
        result = self.run_tool("frobnicate")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")
        self.assertIn("error: unknown command 'frobnicate'", result.stderr)
        self.assertIn("hint: ", result.stderr)

    def test_unknown_command_as_json_is_one_document_and_nothing_on_stderr(self):
        document = self.run_json("frobnicate", exit_code=2)
        self.assertEqual(document["command"], "")
        self.assertIsNone(document["data"])
        self.assertEqual(document["error"]["code"], "usage")
        self.assertTrue(document["error"]["hint"])

    def test_unknown_option_is_a_usage_error(self):
        for args in (["--frobnicate"], ["version", "--frobnicate"], ["help", "-x"]):
            document = self.run_json(*args, exit_code=2)
            self.assertEqual(document["error"]["code"], "usage")
            self.assertIn(args[-1], document["error"]["message"])

    def test_environment_does_not_change_what_a_command_prints(self):
        plain = self.run_tool("version", "--json")
        scripted = self.run_tool("version", "--json", env={"CI": "true", "NO_COLOR": "1", "YUP_NO_INPUT": "1", "YUP_OFFLINE": "1"})
        self.assertEqual(scripted.returncode, 0, scripted.stderr)
        self.assertEqual(plain.stdout, scripted.stdout)

    # ==== module check

    def test_module_check_accepts_a_module_and_tells_its_tree_hash(self):
        folder = self.make_module()

        document = self.run_json("module", "check", "acme_gain")
        self.assertEqual(document["command"], "module check")
        self.assertEqual(
            document["data"],
            {
                "name": "acme_gain",
                "vendor": "acme",
                "version": "1.2.3",
                "license": "ISC",
                "yup": ">=2.0",
                "dependencies": ["yup_core"],
                "treeHash": tree_hash(folder),
            },
        )

        text = self.run_tool("module", "check", "acme_gain")
        self.assertEqual(text.returncode, 0, text.stderr)
        self.assertIn("acme_gain 1.2.3 is ready to publish", text.stdout)
        self.assertIn(tree_hash(folder), text.stdout)

    def test_module_check_runs_in_the_folder_of_the_module(self):
        folder = self.make_module()

        document = self.run_json("-C", "acme_gain", "module", "check")
        self.assertEqual(document["data"]["treeHash"], tree_hash(folder))
        self.assertEqual(document["data"], self.run_json("module", "check", str(folder))["data"])

    def test_module_check_hashes_the_same_whatever_git_and_the_desktop_leave(self):
        folder = self.make_module()
        clean = self.run_json("module", "check", "acme_gain")["data"]["treeHash"]

        self.write("acme_gain/.DS_Store", "finder")
        self.write("acme_gain/.git/HEAD", "ref: refs/heads/main\n")
        self.assertEqual(self.run_json("module", "check", "acme_gain")["data"]["treeHash"], clean)

        self.write("acme_gain/dsp/acme_Gain.h", "struct Gain { float value; };\n")
        changed = self.run_json("module", "check", "acme_gain")["data"]["treeHash"]
        self.assertNotEqual(changed, clean)
        self.assertEqual(changed, tree_hash(folder))

    def test_module_check_tells_what_the_declaration_lacks(self):
        self.make_module(header=MODULE_HEADER.replace("ID:               acme_gain", "ID:               acme_other"))
        self.assert_problem(self.module_problems(), "not the name of the folder")

        self.make_module(header=MODULE_HEADER.replace("1.2.3", "1.2"))
        self.assert_problem(self.module_problems(), "is not MAJOR.MINOR.PATCH")

        self.make_module(header=MODULE_HEADER.replace("    license:          ISC\n", ""))
        self.assert_problem(self.module_problems(), "the declaration has no license")

        self.make_module(header=MODULE_HEADER.replace("vendor:           acme", "vendor:           other"))
        self.assert_problem(self.module_problems(), "other_...")

        self.make_module(header="#pragma once\n")
        self.assert_problem(self.module_problems(), "acme_gain.h: there is no BEGIN_YUP_MODULE_DECLARATION")

    def test_module_check_tells_what_the_folder_lacks(self):
        folder = self.make_module()
        (folder / "LICENSE").unlink()
        self.assert_problem(self.module_problems(), "no LICENSE file")

        self.write("acme_gain/dsp/table[1].bin", "data")
        self.assert_problem(self.module_problems(), "dsp/table[1].bin has a name with one of ; [ ] \\ in it")
        (folder / "dsp/table[1].bin").unlink()

        self.make_module(manifest=None)
        (folder / "yup.yaml").unlink()
        self.assert_problem(self.module_problems(), "there is no yup.yaml")

        (folder / "acme_gain.h").unlink()
        self.assert_problem(self.module_problems(), "there is no master header acme_gain.h")

    def test_module_check_compares_the_manifest_with_the_declaration(self):
        self.make_module(header=MODULE_HEADER.replace("dependencies:     yup_core", "dependencies:     yup_core\n    linuxDeps:        acme_alsa"))
        self.assert_problem(self.module_problems(), "dependencies lacks acme_alsa")

        self.make_module(manifest=MODULE_MANIFEST + "  acme_extra: ^1.0\n")
        self.assert_problem(self.module_problems(), "acme_extra is not a dependency of the declaration")

        self.make_module(manifest=MODULE_MANIFEST.replace("  yup_core:\n", "  yup_core: { path: ../yup_core }\n"))
        self.assert_problem(self.module_problems(), "yup_core comes from git or a path")

        self.make_module(manifest="manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  version: ^2.0\n")
        self.assert_problem(self.module_problems(), "describes a project")

        self.make_module(manifest=MODULE_MANIFEST.replace("categories: [dsp]", "categories: [cooking]"))
        self.assert_problem(self.module_problems(), "yup.yaml: module.categories: 'cooking' is not one of")

        self.make_module(manifest=MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac, windows, linux]\n  readme: docs/README.md"))
        self.assert_problem(self.module_problems(), "docs/README.md does not exist")

    def test_module_check_tells_every_problem_on_stderr(self):
        folder = self.make_module(header=MODULE_HEADER.replace("1.2.3", "1.2"))
        (folder / "LICENSE").unlink()

        result = self.run_tool("module", "check", "acme_gain")
        self.assertEqual(result.returncode, 12)
        self.assertEqual(result.stdout, "")
        self.assertIn("error: 2 problems in acme_gain\n", result.stderr)
        self.assertEqual(result.stderr.count("\n  - "), 2)

    def test_module_check_accepts_a_cmake_file_that_follows_the_rules(self):
        manifest = MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac, windows, linux]\n  cmake: cmake/acme_gain.cmake\n  example: example")
        self.make_module(manifest=manifest)
        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE)
        self.write("acme_gain/example/CMakeLists.txt", "acme_gain_add_table (example_table)\n")
        self.run_json("module", "check", "acme_gain")

        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE.replace("include_guard (GLOBAL)\n", ""))
        self.assert_problem(self.module_problems(), "must start with include_guard (GLOBAL)")

        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE.replace("function (acme_gain_add_table", "function (add_gain_table"))
        self.assert_problem(self.module_problems(), "the function add_gain_table must be named acme_gain_...")

        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE.replace("option (ACME_GAIN_FAST", "option (FAST_GAIN"))
        self.assert_problem(self.module_problems(), "the cache variable FAST_GAIN must be named ACME_GAIN_...")

        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE.replace("set (ACME_GAIN_TOOL", "set (GAIN_TOOL"))
        self.assert_problem(self.module_problems(), "the cache variable GAIN_TOOL must be named ACME_GAIN_...")

        self.write("acme_gain/cmake/acme_gain.cmake", MODULE_CMAKE)
        (self.root / "acme_gain/example/CMakeLists.txt").unlink()
        self.assert_problem(self.module_problems(), "example has no CMakeLists.txt")

        (self.root / "acme_gain/cmake/acme_gain.cmake").unlink()
        self.assert_problem(self.module_problems(), "cmake/acme_gain.cmake does not exist")

    def test_module_check_needs_a_folder(self):
        document = self.run_json("module", "check", "nowhere", exit_code=10)
        self.assertEqual(document["error"]["code"], "not_found")

        self.make_module()
        document = self.run_json("module", "check", "acme_gain", "acme_gain", exit_code=2)
        self.assertEqual(document["error"]["code"], "usage")


class ProjectTestCase(CliTestCase):
    """Projects with a framework and modules that are folders or local repositories: nothing uses the network."""

    PROJECT = "manifest: 1\n\nproject:\n  name: Demo\n  version: 0.3.0\n\nplugin:\n  code: Demo\n  formats: [clap, vst3]\n"

    def setUp(self):
        super().setUp()
        self.project = self.root / "project"
        self.framework = self.make_framework("framework", "9.1.0")

    def make_framework(self, folder, version, modules=("yup_core", "yup_gui"), thirdparty=("zlib",)):
        for name in modules:
            self.write(f"{folder}/modules/{name}/{name}.h", declaration(name, "yup", version, "zlib" if name == "yup_core" else "yup_core"))

        for name in thirdparty:
            self.write(f"{folder}/thirdparty/{name}/{name}.h", declaration(name, name, "1.0.0", ""))

        self.write(f"{folder}/CMakeLists.txt", "project (yup)\n")
        return self.root / folder

    def make_package(self, folder, name="acme_gain", version="1.2.3", dependencies="yup_core"):
        self.write(f"{folder}/{name}.h", declaration(name, "acme", version, dependencies))
        self.write(f"{folder}/{name}.cpp", f'#include "{name}.h"\n')
        self.write(f"{folder}/.clang-format", "BasedOnStyle: LLVM\n")
        self.write(f"{folder}/LICENSE", "ISC\n")
        return self.root / folder

    def write_manifest(self, dependencies="  yup_gui:\n", framework="path: ../framework", extra=""):
        self.write("project/yup.yaml", f"{self.PROJECT}\nyup:\n  {framework}\n\ndependencies:\n{dependencies}{extra}")

    def sync(self, *args, exit_code=0, env=None):
        result = self.run_tool("-C", "project", "sync", "--json", *args, env=env)
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def lock(self):
        lock = json.loads((self.project / "yup.lock").read_text(encoding="utf-8"))
        self.assertEqual([error.message for error in LOCK_SCHEMA.iter_errors(lock)], [])
        return lock

    def package(self, name):
        return next(package for package in self.lock()["packages"] if package["name"] == name)

    def make_releases(self):
        """A repository of the framework with the releases 9.0.0, 9.1.0 and 10.0.0, and their commits."""
        repository = self.root / "releases"
        commits = {}

        for version in ("9.0.0", "9.1.0", "10.0.0"):
            self.make_framework("releases", version)
            commits[version] = self.commit(repository, version)
            self.git(repository, "tag", "--annotate", "--message", version, f"v{version}")

        self.git(repository, "tag", "nightly")
        return repository, commits


class ProjectTests(ProjectTestCase):
    # ==== sync

    def test_sync_locks_a_framework_and_a_module_that_are_folders(self):
        self.make_package("acme_gain")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n")

        document = self.sync()
        self.assertTrue(document["data"]["lockChanged"])
        self.assertEqual(document["data"]["framework"], {"source": "path", "version": "9.1.0", "path": "../framework"})
        self.assertEqual(document["data"]["dependencies"], ["yup_gui", "acme_gain"])

        lock = self.lock()
        self.assertEqual(lock["manifestHash"], manifest_hash(self.project / "yup.yaml"))
        self.assertEqual(lock["project"], {"name": "Demo", "version": "0.3.0"})
        self.assertEqual(lock["plugin"], {"code": "Demo", "formats": ["clap", "vst3"]})
        self.assertEqual(lock["yup"], {"source": "path", "version": "9.1.0", "path": "../framework"})
        self.assertEqual(lock["dependencies"], ["yup_gui", "acme_gain"])
        self.assertEqual(
            lock["packages"],
            [{"name": "acme_gain", "vendor": "acme", "version": "1.2.3", "source": "path", "path": "../acme_gain", "dependencies": ["yup_core"]}],
        )

    def test_sync_writes_the_bootstrap_and_keeps_the_store_out_of_git(self):
        self.write_manifest()
        self.sync()

        self.assertEqual((self.project / "cmake/yup_bootstrap.cmake").read_bytes(), (ROOT / "cmake/yup_bootstrap.cmake").read_bytes())
        self.assertEqual((self.project / ".yup/.gitignore").read_text(), "*\n")

    def test_sync_twice_changes_nothing(self):
        self.write_manifest()
        self.sync()
        written = (self.project / "yup.lock").read_bytes()

        document = self.sync()
        self.assertFalse(document["data"]["lockChanged"])
        self.assertEqual((self.project / "yup.lock").read_bytes(), written)
        self.assertIn("yup.lock is up to date", self.run_tool("-C", "project", "sync").stdout)

    def test_sync_runs_from_a_folder_inside_the_project(self):
        self.write_manifest()
        self.write("project/source/main.cpp", "int main() {}\n")

        result = self.run_tool("-C", "project/source", "sync")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Locked YUP 9.1.0 and 0 packages", result.stdout)
        self.assertTrue((self.project / "yup.lock").exists())
        self.assertFalse((self.project / "source/yup.lock").exists())

    def test_sync_fetches_a_module_of_a_repository_at_a_tag(self):
        repository = self.root / "modules"
        self.make_package("modules/acme_gain")
        self.write("modules/README.md", "Not part of the module\n")
        commit = self.commit(repository)
        self.git(repository, "tag", "v1.2.3")

        self.write_manifest(f"  acme_gain: {{ git: {repository}, tag: v1.2.3, subdir: acme_gain }}\n")
        document = self.sync()
        self.assertEqual(document["data"]["fetched"], ["acme_gain"])

        fetched = self.project / ".yup/packages/acme_gain"
        self.assertEqual(sorted(file.name for file in fetched.iterdir()), [".clang-format", "LICENSE", "acme_gain.cpp", "acme_gain.h"])
        self.assertEqual(
            self.package("acme_gain"),
            {
                "name": "acme_gain",
                "vendor": "acme",
                "version": "1.2.3",
                "source": "git",
                "git": str(repository),
                "ref": "refs/tags/v1.2.3",
                "commit": commit,
                "subdir": "acme_gain",
                "treeHash": tree_hash(repository / "acme_gain"),
                "dependencies": ["yup_core"],
            },
        )
        self.assertEqual(tree_hash(fetched), tree_hash(repository / "acme_gain"))
        self.assertEqual(json.loads((self.project / ".yup/packages/acme_gain.json").read_text()), {"commit": commit, "treeHash": tree_hash(fetched)})
        self.assertFalse((self.project / ".yup/tmp/acme_gain").exists())
        self.assertEqual(self.sync()["data"]["fetched"], [])

    def test_sync_fetches_a_repository_that_is_the_module(self):
        repository = self.make_package("acme_gain")
        commit = self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()

        package = self.package("acme_gain")
        self.assertEqual((package["commit"], package["subdir"]), (commit, "."))
        self.assertFalse((self.project / ".yup/packages/acme_gain/.git").exists())
        self.assertEqual(package["treeHash"], tree_hash(repository))

    def test_sync_keeps_the_commit_of_a_branch_until_the_manifest_asks_for_another(self):
        repository = self.make_package("acme_gain")
        first = self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository}, branch: main }}\n")
        self.sync()

        self.make_package("acme_gain", version="1.3.0")
        second = self.commit(repository)
        self.assertFalse(self.sync()["data"]["lockChanged"])
        self.assertEqual((self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]), (first, "refs/heads/main"))

        # Nothing at all is not the branch that was asked for: the commit is looked up again
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()
        self.assertEqual((self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]), (second, "HEAD"))

        self.make_package("acme_gain", version="1.4.0")
        self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository}, rev: {first} }}\n")
        self.assertEqual(self.sync()["data"]["fetched"], ["acme_gain"])
        self.assertEqual((self.package("acme_gain")["commit"], self.package("acme_gain")["version"]), (first, "1.2.3"))
        self.assertNotIn("ref", self.package("acme_gain"))

    def test_sync_records_the_cmake_file_of_a_module(self):
        self.make_package("acme_gain")
        self.write("acme_gain/yup.yaml", MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac]\n  cmake: cmake/acme_gain.cmake\n  example: example"))
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")
        self.sync()

        self.assertEqual(self.package("acme_gain")["cmake"], "cmake/acme_gain.cmake")

    def test_sync_locks_the_dependencies_of_a_group_too(self):
        self.make_package("acme_gain")
        self.make_package("acme_testing", name="acme_testing", dependencies="yup_core acme_gain")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n", extra="\ngroups:\n  test:\n    acme_testing: { path: ../acme_testing }\n    acme_gain: { path: ../acme_gain }\n")
        self.sync()

        lock = self.lock()
        self.assertEqual(lock["dependencies"], ["acme_gain"])
        self.assertEqual(lock["groups"], {"test": ["acme_testing", "acme_gain"]})
        self.assertEqual([package["name"] for package in lock["packages"]], ["acme_gain", "acme_testing"])
        self.assertEqual(self.package("acme_testing")["dependencies"], ["acme_gain", "yup_core"])

    # ==== sync: the framework

    def test_sync_pins_the_newest_release_of_the_framework_in_a_range(self):
        repository, commits = self.make_releases()
        self.write_manifest(framework='version: "^9.0"')

        document = self.sync(env={"YUP_REPOSITORY": str(repository)})
        self.assertEqual(document["data"]["fetched"], ["yup"])
        self.assertEqual(self.lock()["yup"], {"source": "git", "version": "9.1.0", "git": str(repository), "commit": commits["9.1.0"]})
        self.assertTrue((self.project / ".yup/yup/modules/yup_core/yup_core.h").exists())
        self.assertEqual(json.loads((self.project / ".yup/yup.json").read_text())["commit"], commits["9.1.0"])

    def test_sync_keeps_the_locked_release_while_the_range_allows_it(self):
        repository, commits = self.make_releases()
        environment = {"YUP_REPOSITORY": str(repository)}

        self.write_manifest(framework='version: "=9.0.0"')
        self.sync(env=environment)
        self.assertEqual(self.lock()["yup"]["commit"], commits["9.0.0"])

        self.write_manifest(framework='version: "^9.0"')
        self.sync(env=environment)
        self.assertEqual(self.lock()["yup"]["version"], "9.0.0")

        self.write_manifest(framework='version: ">=10"')
        self.sync(env=environment)
        self.assertEqual(self.lock()["yup"], {"source": "git", "version": "10.0.0", "git": str(repository), "commit": commits["10.0.0"]})

    def test_sync_tells_when_no_release_is_in_the_range(self):
        repository, _ = self.make_releases()
        self.write_manifest(framework='version: "^11"')

        document = self.sync(exit_code=4, env={"YUP_REPOSITORY": str(repository)})
        self.assertEqual(document["error"]["code"], "resolution_failed")
        self.assertIn("^11", document["error"]["message"])

    def test_sync_pins_a_branch_or_a_tag_of_a_fork_of_the_framework(self):
        repository, commits = self.make_releases()

        self.write_manifest(framework=f"git: {repository}\n  tag: v9.0.0")
        self.sync()
        self.assertEqual(self.lock()["yup"], {"source": "git", "version": "9.0.0", "git": str(repository), "ref": "refs/tags/v9.0.0", "commit": commits["9.0.0"]})

        self.write_manifest(framework=f"git: {repository}")
        self.sync()
        self.assertEqual(self.lock()["yup"], {"source": "git", "version": "10.0.0", "git": str(repository), "ref": "HEAD", "commit": commits["10.0.0"]})

    # ==== sync: what it refuses

    def test_sync_needs_a_project(self):
        document = self.run_json("sync", exit_code=3)
        self.assertEqual(document["error"]["code"], "manifest_invalid")
        self.assertIn("no yup.yaml", document["error"]["message"])

        self.write("project/yup.yaml", MODULE_MANIFEST)
        self.assertEqual(self.sync(exit_code=2)["error"]["code"], "usage")

    def test_sync_tells_the_problems_of_the_manifest(self):
        self.write_manifest("  acme_gain: 1.2\n")

        document = self.sync(exit_code=3)
        self.assertEqual(document["error"]["code"], "manifest_invalid")
        self.assertIn("dependencies.acme_gain is a number", document["error"]["details"]["problems"][0])
        self.assertFalse((self.project / "yup.lock").exists())

    def test_sync_refuses_a_version_for_a_module_of_the_framework(self):
        self.write_manifest('  yup_gui: "^9.0"\n')
        document = self.sync(exit_code=3)
        self.assertIn("yup_gui is a module of the framework", document["error"]["message"])

    def test_sync_needs_a_registry_for_what_is_not_of_the_framework(self):
        for dependency in ("  acme_gain:\n", '  acme_gain: "^1.0"\n'):
            self.write_manifest(dependency)
            document = self.sync(exit_code=4)
            self.assertEqual(document["error"]["message"], f"acme_gain is neither a module of YUP 9.1.0 nor of the registry {self.root / 'empty-index'}")
            self.assertIn("--path", document["error"]["hint"])

        document = self.sync(exit_code=10, env={"YUP_REGISTRY": str(self.root / "nowhere")})
        self.assertEqual(document["error"]["message"], f"there is no index in {self.root / 'nowhere'}")

    def test_sync_needs_what_a_package_depends_on(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")
        self.assertIn("acme_core is neither a module of YUP 9.1.0 nor of the registry", self.sync(exit_code=4)["error"]["message"])

        self.make_package("acme_core", name="acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()

    def test_sync_refuses_a_folder_that_is_not_the_module(self):
        self.make_package("gain")
        self.write_manifest("  acme_gain: { path: ../gain }\n")
        self.assertIn("has the name of the module", self.sync(exit_code=3)["error"]["message"])

        self.write_manifest("  acme_gain: { path: ../nowhere/acme_gain }\n")
        self.assertEqual(self.sync(exit_code=10)["error"]["code"], "not_found")

        self.write_manifest(framework="path: ../nowhere")
        self.assertIn("is not a checkout of YUP", self.sync(exit_code=3)["error"]["message"])

    def test_sync_refuses_a_reference_a_repository_does_not_have(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository}, tag: v9 }}\n")
        self.assertEqual(self.sync(exit_code=10)["error"]["code"], "not_found")

        self.write_manifest(f"  acme_gain: {{ git: {repository}, rev: abc1234 }}\n")
        self.assertIn("full commit id", self.sync(exit_code=3)["error"]["message"])

        self.write_manifest(f"  acme_gain: {{ git: {self.root / 'nowhere'} }}\n")
        self.assertEqual(self.sync(exit_code=5)["error"]["code"], "network")

    def test_sync_locked_never_changes_the_lock(self):
        self.write_manifest()
        self.assertEqual(self.sync("--locked", exit_code=7)["error"]["code"], "lock_stale")
        self.assertFalse((self.project / "yup.lock").exists())

        self.sync()
        self.assertFalse(self.sync("--locked")["data"]["lockChanged"])

        self.write_manifest("  yup_gui:\n  yup_core:\n")
        written = (self.project / "yup.lock").read_bytes()
        self.assertEqual(self.sync("--locked", exit_code=7)["error"]["code"], "lock_stale")
        self.assertEqual((self.project / "yup.lock").read_bytes(), written)

    def test_sync_dry_run_tells_without_writing(self):
        self.write_manifest()

        document = self.sync("--dry-run")
        self.assertTrue(document["data"]["lockChanged"])
        self.assertFalse((self.project / "yup.lock").exists())
        self.assertFalse((self.project / "cmake").exists())
        self.assertIn("Would lock YUP 9.1.0", self.run_tool("-C", "project", "sync", "--dry-run").stdout)

    def test_sync_offline_uses_what_is_fetched_and_fetches_nothing(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")

        self.assertEqual(self.sync("--offline", exit_code=5)["error"]["code"], "network")

        self.sync()
        self.assertFalse(self.sync("--offline")["data"]["lockChanged"])
        self.assertFalse(self.sync(env={"YUP_OFFLINE": "1"})["data"]["lockChanged"])

    def test_sync_refuses_a_package_that_is_not_what_the_lock_pins(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()

        self.write("project/.yup/packages/acme_gain/acme_gain.cpp", "// edited\n")
        document = self.sync(exit_code=6)
        self.assertEqual(document["error"]["code"], "integrity")
        self.assertIn(".yup/packages/acme_gain", document["error"]["hint"])

    # ==== list, tree, metadata, get

    def make_locked_project(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.make_package("acme_core", name="acme_core", version="0.9.0")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()

    def test_list_tells_the_framework_and_the_packages(self):
        self.make_locked_project()

        document = self.run_json("-C", "project", "list")
        self.assertEqual(document["data"]["framework"]["version"], "9.1.0")
        self.assertEqual([(package["name"], package["version"]) for package in document["data"]["packages"]], [("acme_core", "0.9.0"), ("acme_gain", "1.2.3")])

        lines = self.run_tool("-C", "project", "list").stdout.splitlines()
        self.assertEqual([line.split() for line in lines], [["yup", "9.1.0", "path", "../framework"], ["acme_core", "0.9.0", "path", "../acme_core"], ["acme_gain", "1.2.3", "path", "../acme_gain"]])

    def test_tree_shows_what_depends_on_what(self):
        self.make_locked_project()

        text = self.run_tool("-C", "project", "tree").stdout
        self.assertEqual(
            text,
            "Demo 0.3.0\n"
            "|-- yup_gui (YUP 9.1.0)\n"
            "|-- acme_gain 1.2.3\n"
            "|   |-- acme_core 0.9.0\n"
            "|   |   `-- yup_core (YUP 9.1.0)\n"
            "|   `-- yup_core (YUP 9.1.0)\n"
            "`-- acme_core 0.9.0\n"
            "    `-- yup_core (YUP 9.1.0)\n",
        )

        tree = self.run_json("-C", "project", "tree")["data"]
        self.assertEqual([node["name"] for node in tree["dependencies"]], ["yup_gui", "acme_gain", "acme_core"])
        self.assertTrue(tree["dependencies"][0]["isFramework"])
        self.assertEqual(tree["dependencies"][1]["dependencies"][0]["dependencies"][0]["name"], "yup_core")

    def test_graph_prints_the_modules_and_what_they_depend_on_for_graphviz(self):
        self.make_locked_project()
        self.make_package("acme_testing", name="acme_testing", dependencies="")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n", extra="\ngroups:\n  test:\n    acme_testing: { path: ../acme_testing }\n    acme_core: { path: ../acme_core }\n")
        self.sync()

        dot = (
            'digraph "Demo" {\n'
            "  rankdir=LR;\n"
            '  node [shape=box, style=rounded, fontname="Helvetica"];\n'
            '  edge [fontname="Helvetica", fontsize=10];\n'
            "\n"
            '  "Demo" [label="Demo\\n0.3.0", style="rounded,bold"];\n'
            '  "acme_gain" [label="acme_gain\\n1.2.3"];\n'
            '  "acme_core" [label="acme_core\\n0.9.0"];\n'
            '  "acme_testing" [label="acme_testing\\n1.2.3"];\n'
            "\n"
            "  subgraph cluster_yup {\n"
            '    label="YUP 9.1.0";\n'
            '    fontname="Helvetica";\n'
            "    style=dashed;\n"
            '    "yup_gui";\n'
            '    "yup_core";\n'
            '    "zlib";\n'
            "  }\n"
            "\n"
            '  "Demo" -> "yup_gui";\n'
            '  "Demo" -> "acme_gain";\n'
            '  "Demo" -> "acme_core";\n'
            '  "Demo" -> "acme_testing" [style=dashed, label="test"];\n'
            '  "yup_gui" -> "yup_core";\n'
            '  "acme_gain" -> "acme_core";\n'
            '  "acme_gain" -> "yup_core";\n'
            '  "acme_core" -> "yup_core";\n'
            '  "yup_core" -> "zlib";\n'
            "}\n"
        )

        self.assertEqual(self.run_tool("-C", "project", "graph").stdout, dot)

        graph = self.run_json("-C", "project", "graph")
        self.assertEqual(graph["warnings"], [])
        self.assertEqual(graph["data"]["dot"], dot)
        self.assertEqual([(node["name"], node["kind"]) for node in graph["data"]["nodes"]],
                         [("Demo", "project"), ("yup_gui", "framework"), ("acme_gain", "package"), ("acme_core", "package"), ("acme_testing", "package"), ("yup_core", "framework"), ("zlib", "framework")])
        self.assertIn({"from": "Demo", "to": "acme_testing", "group": "test"}, graph["data"]["edges"])
        self.assertIn({"from": "yup_core", "to": "zlib"}, graph["data"]["edges"])
        self.assertEqual(len(graph["data"]["edges"]), 9)

        if shutil.which("dot"):
            self.assertEqual(subprocess.run(["dot", "-Tsvg", "-o", os.devnull], input=dot, text=True, capture_output=True).stderr, "")

    def test_graph_writes_a_file_and_stops_at_a_framework_that_is_not_fetched(self):
        self.make_locked_project()

        result = self.run_tool("-C", "project", "graph", "--output", "docs/modules.dot")
        self.assertEqual(result.stdout, f"Wrote the graph of 5 modules to {self.project / 'docs/modules.dot'}\n")
        self.assertEqual((self.project / "docs/modules.dot").read_text(), self.run_tool("-C", "project", "graph").stdout)

        shutil.rmtree(self.framework)
        graph = self.run_json("-C", "project", "graph")
        self.assertEqual([warning["code"] for warning in graph["warnings"]], ["framework_missing"])
        self.assertEqual([node["name"] for node in graph["data"]["nodes"] if node["kind"] == "framework"], ["yup_gui", "yup_core"])

        self.assertEqual(self.run_json("-C", "project", "graph", "--output", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.run_json("-C", "project", "graph", "extra", exit_code=2)["error"]["code"], "usage")

    def test_list_tree_and_graph_need_a_lock(self):
        self.write_manifest()

        for command in ("list", "tree", "graph"):
            document = self.run_json("-C", "project", command, exit_code=3)
            self.assertIn("yup sync", document["error"]["hint"])

    def test_metadata_tells_the_project_before_and_after_it_is_locked(self):
        self.make_package("acme_gain")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")

        data = self.run_json("-C", "project", "metadata")["data"]
        self.assertEqual(Path(data["root"]), self.project)
        self.assertEqual((data["isLocked"], data["isLockCurrent"]), (False, False))
        self.assertEqual(data["project"], {"name": "Demo", "version": "0.3.0"})
        self.assertEqual(data["plugin"]["formats"], ["clap", "vst3"])
        self.assertNotIn("packages", data)

        self.sync()
        data = self.run_json("-C", "project", "metadata")["data"]
        self.assertEqual((data["isLocked"], data["isLockCurrent"]), (True, True))
        self.assertEqual(data["framework"]["version"], "9.1.0")
        self.assertEqual([package["name"] for package in data["packages"]], ["acme_gain"])

        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n")
        data = self.run_json("-C", "project", "metadata")["data"]
        self.assertEqual((data["isLocked"], data["isLockCurrent"]), (True, False))
        self.assertIn("run yup sync", self.run_tool("-C", "project", "metadata").stdout)

    def test_get_prints_a_value_of_the_manifest(self):
        self.write_manifest()

        for key, text, value in (("project.version", "0.3.0", "0.3.0"), ("plugin.formats", "clap vst3", ["clap", "vst3"]), ("yup.path", "../framework", "../framework"), ("manifest", "1", 1)):
            self.assertEqual(self.run_tool("-C", "project", "get", key).stdout, text + "\n")
            self.assertEqual(self.run_json("-C", "project", "get", key)["data"], {"key": key, "value": value})

        self.assertEqual(self.run_json("-C", "project", "get", "project.licence", exit_code=10)["error"]["code"], "not_found")
        self.assertEqual(self.run_json("-C", "project", "get", "project", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.run_json("-C", "project", "get", exit_code=2)["error"]["code"], "usage")

    # ==== init

    def test_init_writes_a_manifest_and_locks_it(self):
        folder = self.root / "my-synth"
        folder.mkdir()

        result = self.run_tool("-C", "my-synth", "init", "--yup", "../framework")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Created yup.yaml for mysynth, with YUP 9.1.0", result.stdout)
        self.assertIn("yup_bootstrap_dependencies()", result.stdout)

        self.assertEqual(
            (folder / "yup.yaml").read_text(),
            'manifest: 1\n\nproject:\n  name: mysynth\n  version: 0.1.0\n\nyup:\n  path: "../framework"\n\ndependencies:\n',
        )
        self.assertEqual(json.loads((folder / "yup.lock").read_text())["yup"], {"source": "path", "version": "9.1.0", "path": "../framework"})
        self.assertTrue((folder / "cmake/yup_bootstrap.cmake").exists())

    def test_init_takes_the_name_and_the_releases_it_is_given(self):
        repository, commits = self.make_releases()
        environment = {"YUP_REPOSITORY": str(repository)}

        for folder, args, name, version, locked in (
            ("newest", [], "newest", '"^10.0.0"', "10.0.0"),
            ("ranged", ["--name", "Demo", "--yup", "^9.0"], "Demo", '"^9.0"', "9.1.0"),
            ("123", ["--yup=~9.0.0"], "Project123", '"~9.0.0"', "9.0.0"),
        ):
            (self.root / folder).mkdir()
            result = self.run_tool("-C", folder, "init", "--json", *args, env=environment)
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertEqual(json.loads(result.stdout)["data"]["framework"], locked)

            manifest = (self.root / folder / "yup.yaml").read_text()
            self.assertIn(f"  name: {name}\n", manifest)
            self.assertIn(f"  version: {version}\n", manifest)
            self.assertEqual(json.loads((self.root / folder / "yup.lock").read_text())["yup"]["commit"], commits[locked])

    def test_init_leaves_nothing_when_it_fails(self):
        repository, _ = self.make_releases()
        folder = self.root / "empty"
        folder.mkdir()

        for args, exit_code, environment in (
            (["--yup", "^11"], 4, {"YUP_REPOSITORY": str(repository)}),
            (["--yup", "nonsense"], 2, {}),
            (["--yup"], 2, {}),
            (["--offline"], 5, {}),
            ([], 5, {"YUP_REPOSITORY": str(self.root / "nowhere")}),
            (["extra"], 2, {}),
        ):
            result = self.run_tool("-C", "empty", "init", "--json", *args, env=environment)
            self.assertEqual(result.returncode, exit_code, f"{args}: {result.stdout}")
            self.assertEqual(list(folder.iterdir()), [], args)

        dry = self.run_json("-C", "empty", "init", "--yup", "../framework", "--dry-run")
        self.assertIn('path: "../framework"', dry["data"]["manifest"])
        self.assertEqual(list(folder.iterdir()), [])

    def test_init_refuses_a_folder_that_is_a_project(self):
        self.write_manifest()
        document = self.run_json("-C", "project", "init", "--yup", "../framework", exit_code=2)
        self.assertIn("already", document["error"]["message"])

    # ==== add and remove

    def manifest(self):
        return (self.project / "yup.yaml").read_text()

    def add(self, *args, exit_code=0, folder="project"):
        return self.run_json("-C", folder, "add", *args, exit_code=exit_code)

    def test_add_writes_a_module_of_the_framework_as_its_name(self):
        self.write_manifest("")

        document = self.add("yup_gui", "yup_core")
        self.assertEqual(
            document["data"]["added"],
            [{"name": "yup_gui", "version": "9.1.0", "isFramework": True}, {"name": "yup_core", "version": "9.1.0", "isFramework": True}],
        )
        self.assertTrue(self.manifest().endswith("dependencies:\n  yup_gui:\n  yup_core:\n"))
        self.assertEqual(self.lock()["dependencies"], ["yup_gui", "yup_core"])
        self.assertIn("Added yup_gui (YUP 9.1.0)", self.run_tool("-C", "project", "add", "yup_gui").stdout)

    def test_add_takes_a_module_from_a_folder(self):
        self.make_package("acme_gain")
        self.write_manifest()
        self.write("project/source/main.cpp", "int main() {}\n")

        document = self.add("acme_gain", "--path", "../../acme_gain", folder="project/source")
        self.assertEqual(document["data"]["added"], [{"name": "acme_gain", "version": "1.2.3", "isFramework": False}])
        self.assertTrue(self.manifest().endswith('  yup_gui:\n  acme_gain: { path: "../acme_gain" }\n'))
        self.assertEqual(self.package("acme_gain")["path"], "../acme_gain")

    def test_add_takes_a_module_from_a_repository(self):
        repository = self.root / "modules"
        self.make_package("modules/acme_gain")
        commit = self.commit(repository)
        self.git(repository, "tag", "v1.2.3")
        self.write_manifest()

        document = self.add("acme_gain", "--git", str(repository), "--tag", "v1.2.3", "--subdir", "acme_gain")
        self.assertEqual(document["data"]["fetched"], ["acme_gain"])
        quoted = str(repository).replace("\\", "\\\\")  # A path of Windows has its backslashes escaped between quotes
        self.assertTrue(self.manifest().endswith(f'  acme_gain: {{ git: "{quoted}", tag: v1.2.3, subdir: acme_gain }}\n'), self.manifest())
        self.assertEqual((self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]), (commit, "refs/tags/v1.2.3"))

    def test_add_keeps_the_comments_and_the_layout_of_the_manifest(self):
        self.make_package("acme_gain")
        manifest = (
            "# The demo\nmanifest: 1\n\nproject:\n    name: Demo      # as the product\n    version: 0.3.0\n\n"
            "yup:\n    path: ../framework\n\ndependencies:\n    # The interface\n    yup_gui:\n\n# The end\n"
        )
        self.write("project/yup.yaml", manifest)

        self.add("acme_gain", "--path", "../acme_gain")
        self.assertEqual(self.manifest(), manifest.replace("    yup_gui:\n", '    yup_gui:\n    acme_gain: { path: "../acme_gain" }\n'))

    def test_add_replaces_a_dependency_that_is_there(self):
        self.make_package("acme_gain")
        self.make_package("other/acme_gain", version="2.0.0")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  yup_gui:\n")

        self.add("acme_gain", "--path", "../other/acme_gain")
        self.assertTrue(self.manifest().endswith('  acme_gain: { path: "../other/acme_gain" }\n  yup_gui:\n'))
        self.assertEqual(self.package("acme_gain")["version"], "2.0.0")

    def test_add_to_a_group(self):
        self.make_package("acme_testing", name="acme_testing")
        self.write_manifest()

        self.add("acme_testing", "--path", "../acme_testing", "--group", "test")
        self.assertTrue(self.manifest().endswith('  yup_gui:\n\ngroups:\n  test:\n    acme_testing: { path: "../acme_testing" }\n'))
        self.assertEqual(self.lock()["groups"], {"test": ["acme_testing"]})

        self.run_json("-C", "project", "remove", "acme_testing", "--group", "test")
        self.assertEqual(self.lock()["groups"], {"test": []})

    def test_add_changes_nothing_when_the_project_cannot_be_locked(self):
        self.write_manifest()
        self.sync()
        manifest, lock = self.manifest(), (self.project / "yup.lock").read_bytes()

        for args, exit_code in ((["acme_gain@^1.0"], 4), (["acme_gain", "--path", "../nowhere/acme_gain"], 10), (["yup_gui@^9.0"], 3), (["acme-gain"], 3)):
            self.add(*args, exit_code=exit_code)
            self.assertEqual((self.manifest(), (self.project / "yup.lock").read_bytes()), (manifest, lock), args)

        dry = self.add("yup_core", "--dry-run")
        self.assertIn("  yup_core:\n", dry["data"]["manifest"])
        self.assertEqual(self.manifest(), manifest)

    def test_add_tells_when_a_module_brings_cmake_code(self):
        self.make_package("acme_gain")
        self.write("acme_gain/yup.yaml", MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac]\n  cmake: cmake/acme_gain.cmake\n  example: example"))
        self.write_manifest()

        document = self.add("acme_gain", "--path", "../acme_gain")
        self.assertEqual([warning["code"] for warning in document["warnings"]], ["cmake_support"])
        self.assertIn("cmake/acme_gain.cmake", document["warnings"][0]["message"])

        result = self.run_tool("-C", "project", "add", "acme_gain", "--path", "../acme_gain")
        self.assertIn("warning: acme_gain brings CMake code", result.stderr)
        self.assertIn("Added acme_gain 1.2.3", result.stdout)

    def test_add_refuses_what_makes_no_sense(self):
        self.write_manifest()

        for args in ([], ["acme_gain", "--git", "url", "--path", "dir"], ["acme_gain", "--tag", "v1"], ["acme_gain", "acme_core", "--path", "dir"], ["acme_gain", "--git"], ["acme_gain@^1.0", "--path", "dir"], ["acme_gain", "--frobnicate"]):
            self.assertEqual(self.add(*args, exit_code=2)["error"]["code"], "usage", args)

    def test_remove_takes_a_dependency_out_of_the_manifest_and_the_lock(self):
        self.make_package("acme_gain")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }  # the gain\n  yup_core:\n")
        self.sync()

        document = self.run_json("-C", "project", "remove", "acme_gain", "yup_core")
        self.assertEqual(document["data"]["removed"], ["acme_gain", "yup_core"])
        self.assertTrue(self.manifest().endswith("dependencies:\n  yup_gui:\n"))
        self.assertEqual((self.lock()["dependencies"], self.lock()["packages"]), (["yup_gui"], []))
        self.assertIn("Removed yup_gui", self.run_tool("-C", "project", "remove", "yup_gui").stdout)

    def test_remove_changes_nothing_when_it_cannot(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.make_package("acme_core", name="acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()
        manifest = self.manifest()

        self.assertEqual(self.run_json("-C", "project", "remove", "yup_gui", exit_code=10)["error"]["code"], "not_found")
        self.assertIn("acme_core is neither a module of YUP", self.run_json("-C", "project", "remove", "acme_core", exit_code=4)["error"]["message"])
        self.assertEqual(self.run_json("-C", "project", "remove", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.manifest(), manifest)

    # ==== set

    def set(self, *args, exit_code=0):
        return self.run_json("-C", "project", "set", *args, exit_code=exit_code)

    def test_set_changes_a_value_and_the_lock_follows(self):
        self.write_manifest()

        self.set("project.version", "0.4.0")
        self.set("plugin.formats", "clap", "vst3", "au")
        self.set("plugin.isSynth", "true")
        self.set("custom.voices", "16")
        self.set("custom.greeting", "hello world")
        self.set("project.company", "42")

        manifest = self.manifest()
        for line in ('  version: "0.4.0"\n', "  formats: [clap, vst3, au]\n", "  isSynth: true\n", "  voices: 16\n", '  greeting: "hello world"\n', '  company: "42"\n'):
            self.assertIn(line, manifest)

        lock = self.lock()
        self.assertEqual(lock["project"], {"name": "Demo", "version": "0.4.0", "company": "42"})
        self.assertEqual(lock["plugin"], {"code": "Demo", "formats": ["clap", "vst3", "au"], "isSynth": True})
        self.assertEqual(lock["custom"], {"voices": 16, "greeting": "hello world"})
        self.assertEqual(self.run_tool("-C", "project", "get", "custom.greeting").stdout, "hello world\n")
        self.assertIn("Set project.version to", self.run_tool("-C", "project", "set", "project.version", "0.5.0").stdout)

    def test_set_moves_the_framework(self):
        repository, commits = self.make_releases()
        self.write_manifest(framework=f"git: {repository}\n  tag: v9.0.0")
        self.sync()

        self.set("yup.tag", "v9.1.0")
        self.assertEqual((self.lock()["yup"]["version"], self.lock()["yup"]["commit"]), ("9.1.0", commits["9.1.0"]))

    def test_set_changes_nothing_when_the_value_is_refused(self):
        self.write_manifest()
        self.sync()
        manifest = self.manifest()

        self.assertIn("project.name", self.set("project.name", "My Demo", exit_code=3)["error"]["details"]["problems"][0])
        self.assertIn("project.version", self.set("project.version", "1.0", exit_code=3)["error"]["details"]["problems"][0])

        for args in (["dependencies.yup_core", "x"], ["project", "x"], ["custom.a.b", "x"], ["project.version"], []):
            self.assertEqual(self.set(*args, exit_code=2)["error"]["code"], "usage", args)

        self.assertEqual(self.set("project.version", "9.9.9", "--dry-run")["data"], {"key": "project.version", "yaml": '"9.9.9"'})
        self.assertEqual(self.manifest(), manifest)

    # ==== update

    def test_update_moves_a_branch_to_its_newest_commit(self):
        repository = self.make_package("acme_gain")
        first = self.commit(repository)
        self.write_manifest(f"  yup_gui:\n  acme_gain: {{ git: {repository}, branch: main }}\n")
        self.sync()

        self.assertEqual(self.run_json("-C", "project", "update")["data"]["updated"], [])
        self.assertIn("Everything is as new as the manifest allows", self.run_tool("-C", "project", "update").stdout)

        self.make_package("acme_gain", version="1.3.0")
        second = self.commit(repository)

        dry = self.run_json("-C", "project", "update", "--dry-run")
        self.assertEqual(dry["data"]["updated"], [{"name": "acme_gain", "from": "1.2.3", "to": "1.3.0", "commit": second}])
        self.assertEqual(self.package("acme_gain")["commit"], first)

        self.assertEqual(self.run_json("-C", "project", "update", "yup")["data"]["updated"], [])
        self.assertEqual(self.package("acme_gain")["commit"], first)

        result = self.run_tool("-C", "project", "update", "acme_gain")
        self.assertEqual(result.stdout, f"Updated acme_gain 1.2.3 ({first[:7]}) to 1.3.0 ({second[:7]})\n")
        self.assertEqual((self.package("acme_gain")["commit"], self.package("acme_gain")["version"]), (second, "1.3.0"))

    def test_update_moves_the_framework_to_the_newest_release_of_its_range(self):
        repository, commits = self.make_releases()
        environment = {"YUP_REPOSITORY": str(repository)}

        self.write_manifest(framework='version: "=9.0.0"')
        self.sync(env=environment)
        self.write_manifest(framework='version: "^9.0"')
        self.sync(env=environment)
        self.assertEqual(self.lock()["yup"]["version"], "9.0.0")

        result = self.run_tool("-C", "project", "update", "yup", "--json", env=environment)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(json.loads(result.stdout)["data"]["updated"], [{"name": "yup", "from": "9.0.0", "to": "9.1.0", "commit": commits["9.1.0"]}])
        self.assertEqual(self.lock()["yup"]["commit"], commits["9.1.0"])

    def test_update_refuses_what_is_not_a_dependency(self):
        self.write_manifest()
        self.assertEqual(self.run_json("-C", "project", "update", "acme_gain", exit_code=10)["error"]["code"], "not_found")


class NewTests(ProjectTestCase):
    """Projects created from a template that is a folder or a local repository."""

    TEMPLATE = """template: 1

variants:
  app-plugin:
    summary: An application and a plugin
    default: true
  app:
    summary: An application
    exclude: [source/plugin, "notes/*.txt"]
    remove: [plugin]

exclude: [.github/workflows/template.yml]

set:
  app.name: "{project.name} Application"
  plugin.name: "{project.name} Plugin"
  plugin.label: "{plugin.name} by {project.company}"
  plugin.missing: "{custom.missing}"

replace:
  - from: YupTemplate
    to: "{project.name}"
  - from: Template Company
    to: "{project.company}"
  - from: TemplateUnknown
    to: "{custom.missing}"
"""

    MANIFEST = """manifest: 1

# What the project is
project:
  name: YupTemplate
  version: 3.4.5
  company: Template Company

app:
  name: The Application

plugin:
  code: Tmpl

yup:
  path: ../framework

dependencies:
  yup_gui:
"""

    def make_template(self, folder="template", manifest=MANIFEST):
        self.write(f"{folder}/template.yaml", self.TEMPLATE)
        self.write(f"{folder}/yup.yaml", manifest)
        self.write(f"{folder}/yup.lock", "{}\n")
        self.write(f"{folder}/CMakeLists.txt", "project (YupTemplate) # by Template Company, TemplateUnknown\n")
        self.write(f"{folder}/source/app/main.cpp", "// YupTemplate\n")
        self.write(f"{folder}/source/plugin/plugin.cpp", "// YupTemplate\n")
        self.write(f"{folder}/notes/readme.txt", "notes\n")
        self.write(f"{folder}/notes/.DS_Store", "left by the desktop")
        self.write(f"{folder}/.DS_Store", "left by the desktop")
        self.write(f"{folder}/build/junk.txt", "junk\n")
        self.write(f"{folder}/.github/workflows/template.yml", "name: template\n")
        self.write(f"{folder}/.github/workflows/build.yml", "name: YupTemplate\n")
        self.write(f"{folder}/scripts/build.sh", "#!/bin/sh\necho YupTemplate\n")
        (self.root / folder / "scripts/build.sh").chmod(0o755)
        (self.root / folder / "assets").mkdir()
        (self.root / folder / "assets/logo.bin").write_bytes(b"YupTemplate\x00\xff\xfe")
        return self.root / folder

    def new(self, *args, exit_code=0, env=None):
        result = self.run_tool("new", "--json", *args, env=env)
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def files(self, folder):
        return sorted(file.relative_to(folder).as_posix() for file in folder.rglob("*") if file.is_file() and ".git/" not in file.as_posix() and ".yup/" not in file.as_posix())

    def test_new_creates_a_project_from_a_template_that_is_a_folder(self):
        self.make_template()

        document = self.new("Demo", "--template", "template", "--company", "My Company", "--bundle-id", "com.mycompany.demo", "--description", "A demo: with a colon")
        self.assertEqual(document["command"], "new")
        self.assertEqual(document["data"], {"root": str(self.root / "Demo"), "name": "Demo", "template": str(self.root / "template"), "variant": "app-plugin", "files": 9})

        demo = self.root / "Demo"
        self.assertEqual(self.files(demo), [".github/workflows/build.yml", "AGENTS.md", "CMakeLists.txt", "assets/logo.bin", "cmake/yup_bootstrap.cmake", "notes/readme.txt",
                                            "scripts/build.sh", "source/app/main.cpp", "source/plugin/plugin.cpp", "yup.lock", "yup.yaml"])

        manifest = (demo / "yup.yaml").read_text(encoding="utf-8")
        self.assertIn('# What the project is\nproject:\n  name: Demo\n  version: 0.1.0\n  company: "My Company"\n', manifest)
        self.assertIn("bundleId: com.mycompany.demo\n", manifest)

        # What the template makes from those values, in its order
        self.assertIn('app:\n  name: "Demo Application"\n', manifest)
        self.assertIn('plugin:\n  code: Tmpl\n  name: "Demo Plugin"\n  label: "Demo Plugin by My Company"\n', manifest)
        self.assertNotIn("missing", manifest)
        self.assertIn('description: "A demo: with a colon"\n', manifest)

        lock = json.loads((demo / "yup.lock").read_text(encoding="utf-8"))
        self.assertEqual([error.message for error in LOCK_SCHEMA.iter_errors(lock)], [])
        self.assertEqual((lock["project"]["name"], lock["project"]["version"], lock["yup"]["version"]), ("Demo", "0.1.0", "9.1.0"))
        self.assertTrue((demo / ".git").is_dir())

    def test_new_replaces_the_names_of_the_template_in_text_and_nowhere_else(self):
        self.make_template()
        self.new("Demo", "--template", "template")

        demo = self.root / "Demo"
        self.assertEqual((demo / "CMakeLists.txt").read_text(), "project (Demo) # by Template Company, TemplateUnknown\n")
        self.assertEqual((demo / "source/app/main.cpp").read_text(), "// Demo\n")
        self.assertEqual((demo / ".github/workflows/build.yml").read_text(), "name: Demo\n")
        self.assertEqual((demo / "assets/logo.bin").read_bytes(), b"YupTemplate\x00\xff\xfe")
        self.assertEqual((demo / "scripts/build.sh").read_text(), "#!/bin/sh\necho Demo\n")

        if os.name != "nt":
            self.assertTrue(os.access(demo / "scripts/build.sh", os.X_OK))

    def test_new_takes_a_variant_without_what_it_leaves_out(self):
        self.make_template()
        self.write("template/yup.yaml", self.MANIFEST.replace("path: ../framework", f"path: {self.framework.as_posix()}"))

        document = self.new("Demo", "--template", "template", "--variant", "app", "--dir", "somewhere/else")
        self.assertEqual((document["data"]["variant"], document["data"]["root"]), ("app", str(self.root / "somewhere/else")))

        demo = self.root / "somewhere/else"
        self.assertEqual(self.files(demo), [".github/workflows/build.yml", "AGENTS.md", "CMakeLists.txt", "assets/logo.bin", "cmake/yup_bootstrap.cmake",
                                            "scripts/build.sh", "source/app/main.cpp", "yup.lock", "yup.yaml"])
        self.assertNotIn("plugin", (demo / "yup.yaml").read_text())
        self.assertIn('app:\n  name: "Demo Application"\n', (demo / "yup.yaml").read_text())
        self.assertNotIn("plugin", json.loads((demo / "yup.lock").read_text()))

    def test_new_tells_agents_how_to_work_on_the_project_unless_the_template_does(self):
        self.make_template()
        self.new("Demo", "--template", "template", "--no-sync")

        agents = (self.root / "Demo/AGENTS.md").read_text(encoding="utf-8")
        self.assertTrue(agents.startswith("# AGENTS.md\n\nDemo is a YUP project"))
        self.assertNotIn("\r", agents)

        # Every command it names is one the tool has
        commands = {command["name"] for command in self.run_json("help")["data"]["commands"]}
        named = set(re.findall(r"`yup ([a-z]+)", agents))
        self.assertGreater(len(named), 8)
        self.assertEqual(named - commands, set())

        self.write("template/AGENTS.md", "Rules of YupTemplate\n")
        document = self.new("Other", "--template", "template", "--no-sync")
        self.assertEqual(document["data"]["files"], 9)
        self.assertEqual((self.root / "Other/AGENTS.md").read_text(), "Rules of Other\n")

    def test_new_without_git_nor_sync_only_copies(self):
        self.make_template()
        self.new("Demo", "--template", "template", "--no-git", "--no-sync")

        demo = self.root / "Demo"
        self.assertFalse((demo / ".git").exists())
        self.assertFalse((demo / "yup.lock").exists())
        self.assertFalse((demo / ".yup").exists())
        self.assertIn("name: Demo\n", (demo / "yup.yaml").read_text())

    def test_new_pins_the_framework_it_is_given(self):
        repository, commits = self.make_releases()
        self.make_template()

        self.new("Ranged", "--template", "template", "--yup", "^9.0", env={"YUP_REPOSITORY": str(repository)})
        self.assertIn('yup:\n  version: "^9.0"\n\n', (self.root / "Ranged/yup.yaml").read_text())
        self.assertEqual(json.loads((self.root / "Ranged/yup.lock").read_text())["yup"]["commit"], commits["9.1.0"])

        self.make_framework("other", "9.4.0")
        self.new("Local", "--template", "template", "--yup", "other", "--dir", "nested/local")
        self.assertIn('yup:\n  path: "../../other"\n\n', (self.root / "nested/local/yup.yaml").read_text())
        self.assertEqual(json.loads((self.root / "nested/local/yup.lock").read_text())["yup"]["version"], "9.4.0")

    def test_new_fetches_the_template_made_for_the_framework(self):
        templates = self.make_template("templates")
        self.commit(templates, "default")
        self.git(templates, "checkout", "--quiet", "-b", "yup-9")
        self.write("templates/only-for-9.txt", "9\n")
        self.commit(templates, "for 9")
        self.git(templates, "checkout", "--quiet", "main")
        self.git(templates, "tag", "first")
        environment = {"YUP_TEMPLATE_REPOSITORY": templates.as_uri()}

        # The branch of the major version of the framework, when it is known
        document = self.new("Nine", "--template", "app", "--yup", "framework", env=environment)
        self.assertEqual((document["data"]["template"], document["data"]["variant"]), (templates.as_uri(), "app"))
        self.assertTrue((self.root / "Nine/only-for-9.txt").exists())
        self.assertFalse((self.root / "Nine/source/plugin").exists())

        # The default branch otherwise
        self.new("Default", env=environment)
        self.assertFalse((self.root / "Default/only-for-9.txt").exists())
        self.assertTrue((self.root / "Default/source/plugin/plugin.cpp").exists())

        # A repository and a reference that are given
        self.new("Given", "--template", templates.as_uri() + "#yup-9", "--variant", "app")
        self.assertTrue((self.root / "Given/only-for-9.txt").exists())
        self.new("Tagged", "--template", templates.as_uri() + "#first")
        self.assertFalse((self.root / "Tagged/only-for-9.txt").exists())

        document = self.new("Missing", "--template", templates.as_uri() + "#nowhere", exit_code=10)
        self.assertEqual(document["error"]["code"], "not_found")
        self.assertEqual(self.new("Offline", "--offline", env=environment, exit_code=5)["error"]["code"], "network")

    def test_new_dry_run_tells_without_writing(self):
        self.make_template()

        document = self.new("Demo", "--template", "template", "--dry-run")
        self.assertEqual((document["data"]["variant"], document["data"]["files"]), ("app-plugin", 9))
        self.assertFalse((self.root / "Demo").exists())

    def test_new_leaves_nothing_when_the_project_cannot_be_locked(self):
        self.make_template(manifest=self.MANIFEST + "  yup_missing:\n")

        document = self.new("Demo", "--template", "template", exit_code=4)
        self.assertEqual(document["error"]["code"], "resolution_failed")
        self.assertFalse((self.root / "Demo").exists())

    def test_new_refuses_a_template_that_is_not_one(self):
        self.make_template()
        self.assertEqual(self.new("Demo", "--template", "template", "--variant", "console", exit_code=10)["error"]["hint"], "it has app-plugin, app")

        (self.root / "template/template.yaml").unlink()
        self.assertEqual(self.new("Demo", "--template", "template", exit_code=10)["error"]["code"], "not_found")

        self.write("template/template.yaml", "template: 2\nvariants:\n  app:\n    summary: An application\n")
        self.assertEqual(self.new("Demo", "--template", "template", exit_code=3)["error"]["code"], "manifest_invalid")

        self.write("template/template.yaml", "template: 1\nvariants:\n  app:\n    summary: An application\n    root: ../framework\n")
        self.assertEqual(self.new("Demo", "--template", "template", exit_code=3)["error"]["code"], "manifest_invalid")

        self.write("template/template.yaml", self.TEMPLATE)
        self.write("template/yup.yaml", self.MANIFEST.replace("version: 3.4.5", "version: 3.4.5\n  unknown: 1"))
        self.assertIn("unknown", " ".join(self.new("Demo", "--template", "template", exit_code=3)["error"]["details"]["problems"]))
        self.assertFalse((self.root / "Demo").exists())

    def test_new_refuses_what_makes_no_sense(self):
        self.make_template()
        self.write("taken/file.txt", "here\n")

        for arguments in ([], ["One", "Two"], ["taken", "--template", "template"], ["Demo", "--template"], ["Demo", "--template", "template", "--yup", "not a range"],
                          ["Demo", "--template", "app", "--variant", "plugin"]):
            self.assertEqual(self.new(*arguments, exit_code=2)["error"]["code"], "usage", arguments)

        self.assertEqual(self.files(self.root / "taken"), ["file.txt"])
        self.assertFalse((self.root / "Demo").exists())


class RegistryTestCase(ProjectTestCase):
    """A registry with a vendor, a module in a repository of its author and a module hosted in the registry.

    Sources are local repositories that git reaches through https://git.example/, and the releases of
    the framework are the ones of a local repository: nothing uses the network.
    """

    def setUp(self):
        super().setUp()
        self.releases, self.release_commits = self.make_releases()
        self.market = self.root / "market"
        self.environment = {
            "YUP_REPOSITORY": str(self.releases),
            "GIT_CONFIG_COUNT": "1",
            "GIT_CONFIG_KEY_0": f"url.{(self.root / 'sources').as_posix()}/.insteadOf",
            "GIT_CONFIG_VALUE_0": "https://git.example/",
        }

        self.write("market/registry/vendors/acme.yaml", "name: Acme Audio\nurl: https://acme.example\nowners: [octocat]\n")
        self.write("market/registry/modules/acme_gain/module.yaml", "name: acme_gain\nsummary: A gain stage\ncategories: [dsp]\nkeywords: [gain]\nrepository: https://git.example/acme_gain\nmaintainers: [mona]\n")
        self.write("market/registry/modules/acme_gain/README.md", "# Acme gain\n")
        self.write("market/registry/modules/acme_core/module.yaml", "name: acme_core\nsummary: Shared helpers\ncategories: [utilities]\n")
        self.write("market/README.md", "A registry\n")

        self.gain_commit, self.gain_hash = self.make_source("acme_gain", "1.2.3", "yup_core acme_core")
        self.write_version("acme_gain", "1.2.3", self.gain_commit, self.gain_hash, dependencies="  yup_core:\n  acme_core: ^0.9\n")

        self.write_module("market/hosted/acme_core", "acme_core", "0.9.0")
        self.write_version("acme_core", "0.9.0", None, tree_hash(self.market / "hosted/acme_core"))
        self.commit(self.market, "the registry")

    def write_module(self, folder, name, version, dependencies="yup_core", license="ISC"):
        """A module that is ready to publish."""
        names = "".join(f"  {dependency}:\n" for dependency in dependencies.split())
        self.write(f"{folder}/{name}.h", declaration(name, "acme", version, dependencies).replace("license:          ISC", f"license:          {license}"))
        self.write(f"{folder}/{name}.cpp", f'#include "{name}.h"\n')
        self.write(f"{folder}/LICENSE", "ISC\n")
        self.write(f"{folder}/yup.yaml", f'manifest: 1\n\nmodule:\n  summary: A module\n  categories: [dsp]\n  platforms: [mac, windows, linux]\n\nyup:\n  version: ">=9.0"\n\ndependencies:\n{names}')

    def make_source(self, name, version, dependencies="yup_core", **options):
        """Commits a version of a module in the repository of its author, and returns the commit and the tree hash."""
        repository = self.root / f"sources/{name}.git"
        self.write_module(f"sources/{name}.git", name, version, dependencies, **options)
        return self.commit(repository, version), tree_hash(repository)

    def write_version(self, name, version, commit, tree, dependencies="  yup_core:\n", framework=">=9.0", license="ISC", extra=""):
        source = "  hosted: true\n" if commit is None else f'  git: https://git.example/{name}.git\n  commit: "{commit}"\n  subdir: .\n'
        self.write(f"market/registry/modules/{name}/versions/{version}.yaml",
                   f'version: {version}\nsource:\n{source}treeHash: {tree}\nlicense: {license}\nyup: "{framework}"\ndependencies:\n{dependencies}platforms: [mac, windows, linux]\n{extra}')

    def validate(self, *args, exit_code=0, env=None):
        result = self.run_tool("registry", "validate", "market", "--json", *args, env={**self.environment, **(env or {})})
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def problems(self, *args):
        document = self.validate(*args, exit_code=12)
        self.assertEqual(document["error"]["code"], "validation_failed")
        return document["error"]["details"]["problems"]


class RegistryTests(RegistryTestCase):
    # ==== registry validate: the whole registry

    def test_validate_accepts_a_registry_and_checks_every_source(self):
        document = self.validate()
        self.assertEqual(document["command"], "registry validate")
        self.assertEqual(document["warnings"], [])
        self.assertEqual(document["data"], {"root": str(self.market), "vendors": 1, "modules": 2, "versions": 2, "verified": ["acme_core 0.9.0", "acme_gain 1.2.3"]})

        result = self.run_tool("-C", "market", "registry", "validate", env=self.environment)
        self.assertEqual(result.stdout, "The registry is valid: 1 vendor, 2 modules, 2 versions\nChecked the sources of acme_core 0.9.0, acme_gain 1.2.3\n")

    def test_validate_offline_checks_the_files_and_tells_what_it_left_out(self):
        document = self.validate("--offline", env={"YUP_REPOSITORY": "nowhere"})
        self.assertEqual(document["data"]["verified"], [])
        self.assertEqual([warning["code"] for warning in document["warnings"]], ["not_fetched"])

    def test_validate_tells_what_is_wrong_in_the_files(self):
        self.write("market/registry/vendors/acme.yaml", "name: Acme Audio\nowners: [-octocat]\nwebsite: https://acme.example\n")
        self.write("market/registry/vendors/yup.yaml", "name: Not YUP\nowners: [octocat]\n")
        self.write("market/registry/modules/acme_gain/module.yaml", "name: acme_gains\nsummary: A gain stage\ncategories: [loud]\nimages:\n  icon: icon.png\n")
        self.write("market/registry/modules/other_delay/module.yaml", "name: other_delay\nsummary: A delay\ncategories: [dsp]\n")
        self.write("market/registry/modules/Acme-Bad/module.yaml", "name: Acme-Bad\nsummary: Bad\ncategories: [dsp]\n")
        self.write("market/hosted/acme_lost/acme_lost.h", "#pragma once\n")
        self.write_version("acme_gain", "1.2.4", "0123", "sha256-12", license="MIT License", framework="two", dependencies="  acme_core: ^2.0\n  acme_gain:\n  acme_other: { path: ../other }\n", extra="cmake: tools.cmake\nvendor: acme\n")
        self.write("market/registry/modules/acme_gain/versions/2.0.0.yaml", (self.market / "registry/modules/acme_gain/versions/1.2.3.yaml").read_text())
        shutil.rmtree(self.market / "hosted/acme_core")

        problems = self.problems("--offline")
        version = "registry/modules/acme_gain/versions/1.2.4.yaml: "

        for problem in ("registry/vendors/acme.yaml: website is not a known key",
                        "registry/vendors/acme.yaml: owners: '-octocat' is not a GitHub login",
                        "registry/vendors/yup.yaml: the vendor yup is reserved",
                        "registry/modules/acme_gain/module.yaml: name must be the name of the folder",
                        "registry/modules/acme_gain/module.yaml: categories: 'loud' is not one of",
                        "registry/modules/acme_gain/module.yaml: images.icon must be a .png file of images/",
                        "registry/modules/other_delay/module.yaml: there is no vendor other",
                        "registry/modules/other_delay: the module has no version",
                        "registry/modules/Acme-Bad/module.yaml: the name of the folder must be a module name",
                        "hosted/acme_lost: there is no module acme_lost in registry/modules",
                        "registry/modules/acme_core/versions/0.9.0.yaml: the sources are hosted, and there is no hosted/acme_core",
                        "registry/modules/acme_gain/versions/2.0.0.yaml: version must be the name of the file",
                        version + "vendor is not a known key",
                        version + "source.commit must be a full commit",
                        version + "treeHash must be sha256- and 64 lowercase hex digits",
                        version + "license: 'MIT License' is not an SPDX expression",
                        version + "yup: 'two' is not a version range",
                        version + "dependencies.acme_other must be a module of the framework, or of this registry with a range",
                        version + "example is missing",
                        version + "dependencies.acme_core: no version of acme_core is in the range ^2.0",
                        version + "dependencies.acme_gain: a module does not depend on itself"):
            self.assert_problem(problems, problem)

    def test_validate_checks_the_images_of_a_module(self):
        def png(size):
            return b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", size, size) + bytes(64)

        module = "name: acme_gain\nsummary: A gain stage\ncategories: [dsp]\nimages:\n  icon: images/icon.png\n  cover: images/cover.jpg\n  screenshots: [images/one.png, images/two.gif]\n"
        self.write("market/registry/modules/acme_gain/module.yaml", module)
        images = self.market / "registry/modules/acme_gain/images"
        images.mkdir()
        (images / "icon.png").write_bytes(png(128))
        (images / "cover.jpg").write_bytes(bytes(513 * 1024))
        (images / "two.gif").write_bytes(b"GIF")

        problems = self.problems("--offline")
        where = "registry/modules/acme_gain/module.yaml: images."
        self.assertEqual(sorted(problems), [where + "cover: images/cover.jpg is over 512 KB",
                                            where + "icon: images/icon.png must be a square PNG of 256 pixels or more",
                                            where + "screenshots must be a .png or a .jpg file of images/",
                                            where + "screenshots: images/one.png does not exist"])

        (images / "icon.png").write_bytes(png(256))
        (images / "cover.jpg").write_bytes(bytes(1024))
        self.write("market/registry/modules/acme_gain/module.yaml", module.replace("  screenshots: [images/one.png, images/two.gif]\n", ""))
        self.validate("--offline")

    def test_validate_compares_the_sources_with_their_entries(self):
        version = "registry/modules/acme_gain/versions/"

        # What the entry says and the source does not
        self.write_version("acme_gain", "1.2.4", self.gain_commit, "sha256-" + "0" * 64, license="MIT", dependencies="  yup_core:\n  yup_gui:\n")
        problems = self.problems()
        self.assertEqual(sorted(problems), [version + "1.2.4.yaml: the source depends on acme_core, yup_core",
                                            version + "1.2.4.yaml: the source has the license ISC",
                                            version + "1.2.4.yaml: the source has the tree hash " + self.gain_hash,
                                            version + "1.2.4.yaml: the source is the version 1.2.3"])

        # A source that is not a module ready to publish, one that is not there, and what the framework lacks
        source = self.root / "sources/acme_gain.git"
        self.write_module("sources/acme_gain.git", "acme_gain", "1.2.4", "yup_core yup_missing")
        (source / "LICENSE").unlink()
        commit, tree = self.commit(source, "1.2.4"), tree_hash(source)
        self.write_version("acme_gain", "1.2.4", commit, tree, dependencies="  yup_core: ^9.0\n  yup_missing:\n")
        self.write_version("acme_gain", "1.2.5", "0" * 40, tree, framework=">=11.0")

        problems = self.problems()
        self.assert_problem(problems, version + "1.2.4.yaml: the source: the folder has no LICENSE file")
        self.assert_problem(problems, version + "1.2.4.yaml: dependencies.yup_missing is neither a module of this registry nor of YUP 10.0.0")
        self.assert_problem(problems, version + "1.2.4.yaml: dependencies.yup_core is a module of YUP: it takes no range")
        self.assert_problem(problems, version + "1.2.5.yaml: yup: no release of YUP is in the range >=11.0")
        self.assert_problem(problems, version + "1.2.5.yaml: the source can't be fetched")

    def test_validate_reserves_the_names_of_the_framework(self):
        self.write("releases/thirdparty/acme_core/acme_core.h", declaration("acme_core", "acme", "1.0.0", ""))
        self.commit(self.releases, "10.1.0")
        self.git(self.releases, "tag", "v10.1.0")

        self.assert_problem(self.problems(), "registry/modules/acme_core/module.yaml: acme_core is a module of YUP 10.1.0: the name is reserved")

    def test_validate_checks_a_hosted_version_as_it_was_published(self):
        # The sources of a new version replace the ones of the version before it, which stays what it was
        self.write_module("market/hosted/acme_core", "acme_core", "0.9.1")
        self.write("market/hosted/acme_core/extra.h", "struct Extra {};\n")
        self.write_version("acme_core", "0.9.1", None, tree_hash(self.market / "hosted/acme_core"))
        self.assertEqual(self.validate()["data"]["verified"], ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"])

        self.commit(self.market, "acme_core 0.9.1")
        self.assertEqual(self.validate()["data"]["verified"], ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"])

        self.write("market/hosted/acme_core/extra.h", "struct Changed {};\n")
        self.commit(self.market, "a change without a version")
        self.assertEqual(self.validate()["data"]["verified"], ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"])

    # ==== registry validate: a change

    def branch(self, name="change"):
        self.git(self.market, "checkout", "--quiet", "-b", name)

    def test_validate_asks_a_maintainer_for_every_version_even_of_its_owner(self):
        self.branch()
        commit, tree = self.make_source("acme_gain", "1.3.0", "yup_core acme_core")
        self.write_version("acme_gain", "1.3.0", commit, tree, dependencies="  yup_core:\n  acme_core: ^0.9\n")

        # Before and after it is committed, and whatever the case of the login
        for author in ("octocat", "Mona"):
            document = self.validate("--base", "main", "--author", author)
            self.assertEqual(document["data"]["verified"], ["acme_gain 1.3.0"])
            self.assertEqual(document["data"]["builds"], [{"module": "acme_gain", "version": "1.3.0", "platforms": ["mac", "windows", "linux"], "yup": ["9.0.0", "10.0.0"],
                                                           "source": {"git": "https://git.example/acme_gain.git", "commit": commit, "subdir": "."},
                                                           "previous": {"version": "1.2.3", "git": "https://git.example/acme_gain.git", "commit": self.gain_commit}}])
            self.assertEqual(document["data"]["change"], {"base": self.git(self.market, "rev-parse", "main"), "vendors": ["acme"], "newVendors": [], "newModules": [],
                                                           "newVersions": [{"module": "acme_gain", "version": "1.3.0"}], "yanked": [], "outside": [],
                                                           "needsMaintainer": True, "reasons": ["a new version: acme_gain 1.3.0"]})
            self.commit(self.market, "acme_gain 1.3.0") if author == "octocat" else None

        document = self.validate("--base", "main", "--author", "stranger")
        self.assertEqual(document["data"]["change"]["reasons"], ["a new version: acme_gain 1.3.0", "stranger is neither an owner of the vendor nor a maintainer of every module that changes"])

        text = self.run_tool("registry", "validate", "market", "--base", "main", "--author", "octocat", env=self.environment).stdout
        self.assertTrue(text.endswith("Checked the sources of acme_gain 1.3.0\nThe change needs the approval of a maintainer, who looks at:\n  a new version: acme_gain 1.3.0\n"), text)

    def test_validate_never_lets_a_published_version_change(self):
        self.branch()
        path = self.market / "registry/modules/acme_gain/versions/1.2.3.yaml"
        published = path.read_text()

        path.write_text(published + "yanked: It crashes\n")
        document = self.validate("--base", "main", "--author", "mona")
        self.assertEqual(document["data"]["change"]["yanked"], [{"module": "acme_gain", "version": "1.2.3"}])
        self.assertEqual((document["data"]["verified"], document["data"]["change"]["reasons"]), ([], ["whether acme_gain 1.2.3 is yanked changes"]))

        path.write_text(published.replace("license: ISC", "license: MIT"))
        self.assert_problem(self.problems("--base", "main"), "registry/modules/acme_gain/versions/1.2.3.yaml: a published version never changes, except for yanked")

        path.unlink()
        (self.market / "registry/modules/acme_core/module.yaml").unlink()
        problems = self.problems("--base", "main", "--offline")
        self.assert_problem(problems, "registry/modules/acme_gain/versions/1.2.3.yaml: a published version is never removed")
        self.assert_problem(problems, "registry/modules/acme_core/module.yaml: a module is never removed")

    def test_validate_asks_a_maintainer_for_what_is_new_to_the_registry(self):
        self.branch()
        self.write("market/registry/vendors/acme.yaml", "name: Acme Audio\nurl: https://acme.example\nowners: [octocat, stranger]\n")
        self.write("market/registry/modules/acme_delay/module.yaml", "name: acme_delay\nsummary: A delay\ncategories: [dsp]\n")
        self.write("market/.github/workflows/build.yml", "name: build\n")
        self.write_module("market/hosted/acme_delay", "acme_delay", "1.0.0")
        self.write("market/hosted/acme_delay/cmake/acme_delay.cmake", "include_guard (GLOBAL)\n")
        self.write("market/hosted/acme_delay/example/CMakeLists.txt", "project (example)\n")
        with (self.market / "hosted/acme_delay/yup.yaml").open("a") as manifest:
            manifest.write("")
        manifest = (self.market / "hosted/acme_delay/yup.yaml").read_text().replace("  platforms: [mac, windows, linux]\n", "  platforms: [mac, windows, linux]\n  cmake: cmake/acme_delay.cmake\n  example: example\n")
        self.write("market/hosted/acme_delay/yup.yaml", manifest)
        self.write_version("acme_delay", "1.0.0", None, tree_hash(self.market / "hosted/acme_delay"), extra="cmake: cmake/acme_delay.cmake\nexample: example\n")

        document = self.validate("--base", "main", "--author", "stranger")
        change = document["data"]["change"]
        self.assertEqual((change["newModules"], change["outside"], change["needsMaintainer"]), (["acme_delay"], [".github/workflows/build.yml"], True))
        self.assertEqual(document["data"]["builds"], [{"module": "acme_delay", "version": "1.0.0", "platforms": ["mac", "windows", "linux"], "yup": ["9.0.0", "10.0.0"], "hosted": True}])
        self.assertEqual(change["reasons"], ["the owners of acme change",
                                             "a new module: acme_delay",
                                             "a new version: acme_delay 1.0.0",
                                             "the first version of acme_delay with CMake code",
                                             "changes outside registry/ and hosted/: .github/workflows/build.yml",
                                             "stranger is neither an owner of the vendor nor a maintainer of every module that changes"])

    def test_validate_keeps_a_change_inside_one_vendor(self):
        self.branch()
        self.write("market/registry/vendors/other.yaml", "name: Other\nowners: [stranger]\n")
        self.write("market/registry/modules/acme_gain/README.md", "# Taken over\n")

        problems = self.problems("--base", "main", "--author", "stranger", "--offline")
        self.assertEqual(problems, ["the change touches the entries of more than one vendor: acme, other"])

        self.git(self.market, "checkout", "--quiet", "--", "registry/modules/acme_gain/README.md")
        change = self.validate("--base", "main", "--author", "stranger", "--offline")["data"]["change"]
        self.assertEqual((change["newVendors"], change["reasons"][0]), (["other"], "a new vendor: other"))

    def test_validate_refuses_what_makes_no_sense(self):
        self.assertEqual(self.validate("--author", "octocat", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.validate("--base", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.validate("--base", "nowhere", exit_code=10)["error"]["code"], "not_found")
        self.assertEqual(self.run_json("registry", "validate", "missing", exit_code=10)["error"]["code"], "not_found")
        self.assert_problem(self.run_json("registry", "validate", "framework", exit_code=12)["error"]["details"]["problems"], "is not a registry")


class IndexTests(RegistryTestCase):
    SCHEMAS = {name: load_schema(f"index-{name}-v1") for name in ("config", "modules", "module", "yup")}

    def build_index(self, *args, exit_code=0, repository=("--repository", "https://git.example/market.git")):
        result = self.run_tool("registry", "build-index", "market", "--output", "site/index/v1", "--json", *repository, *args, env=self.environment)
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def read(self, path, schema):
        document = json.loads((self.root / "site/index/v1" / path).read_text(encoding="utf-8"))
        self.assertEqual([error.message for error in self.SCHEMAS[schema].iter_errors(document)], [], path)
        return document

    def test_build_index_writes_what_the_tool_and_the_website_read(self):
        added = self.git(self.market, "rev-parse", "HEAD")
        today = self.git(self.market, "log", "-1", "--format=%cs")

        document = self.build_index("--website", "https://market.example/")
        self.assertEqual(document["data"], {"output": str(self.root / "site/index/v1"), "modules": 2, "versions": 2, "releases": 3})

        config = self.read("config.json", "config")
        self.assertEqual({key: config[key] for key in ("index", "name", "repository", "website")},
                         {"index": 1, "name": "market", "repository": "https://git.example/market.git", "website": "https://market.example/"})

        modules = self.read("modules.json", "modules")["modules"]
        self.assertEqual(modules[1], {"name": "acme_gain", "vendor": "acme", "summary": "A gain stage", "categories": ["dsp"], "keywords": ["gain"], "latest": "1.2.3",
                                      "yup": ">=9.0", "platforms": ["mac", "windows", "linux"], "license": "ISC", "updated": today})
        self.assertEqual([module["name"] for module in modules], ["acme_core", "acme_gain"])

        gain = self.read("modules/acme_gain.json", "module")
        self.assertEqual(gain["vendor"], {"id": "acme", "name": "Acme Audio", "url": "https://acme.example"})
        self.assertEqual((gain["latest"], gain["links"], gain["maintainers"], gain["readme"]), ("1.2.3", {"repository": "https://git.example/acme_gain"}, ["octocat", "mona"], "assets/acme_gain/README.md"))
        self.assertEqual(gain["versions"], [{"version": "1.2.3", "published": today,
                                             "source": {"git": "https://git.example/acme_gain.git", "commit": self.gain_commit, "subdir": "."},
                                             "treeHash": self.gain_hash, "license": "ISC", "yup": ">=9.0", "dependencies": {"yup_core": None, "acme_core": "^0.9"},
                                             "platforms": {"declared": ["mac", "windows", "linux"], "verified": {}}}])
        self.assertEqual((self.root / "site/index/v1/assets/acme_gain/README.md").read_text(), "# Acme gain\n")

        # Hosted sources are a folder of the registry, at the commit that published the version
        core = self.read("modules/acme_core.json", "module")
        self.assertEqual(core["versions"][0]["source"], {"git": "https://git.example/market.git", "commit": added, "subdir": "hosted/acme_core"})

        framework = self.read("yup.json", "yup")
        self.assertEqual(framework["repository"], str(self.releases))
        self.assertEqual([(release["version"], release["tag"], release["commit"]) for release in framework["releases"]],
                         [(version, f"v{version}", self.release_commits[version]) for version in ("10.0.0", "9.1.0", "9.0.0")])
        self.assertEqual(framework["releases"][0]["modules"], ["yup_core", "yup_gui", "zlib"])

        text = self.run_tool("registry", "build-index", "market", "--output", "site/index/v1", "--repository", "https://git.example/market.git", env=self.environment).stdout
        self.assertEqual(text, f"Wrote the index of 2 modules and 2 versions to {self.root / 'site/index/v1'}\n")

    def test_build_index_copies_the_images_and_tells_the_icon_in_the_list(self):
        images = self.market / "registry/modules/acme_gain/images"
        images.mkdir()
        (images / "icon.png").write_bytes(b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", 256, 256) + bytes(64))
        (images / "cover.jpg").write_bytes(bytes(1024))
        with (self.market / "registry/modules/acme_gain/module.yaml").open("a") as module:
            module.write("images:\n  icon: images/icon.png\n  cover: images/cover.jpg\n")
        self.commit(self.market, "images")

        self.build_index()
        modules = {module["name"]: module for module in self.read("modules.json", "modules")["modules"]}
        self.assertEqual(modules["acme_gain"]["icon"], "assets/acme_gain/icon.png")
        self.assertNotIn("icon", modules["acme_core"])
        self.assertEqual(self.read("modules/acme_gain.json", "module")["images"], {"icon": "assets/acme_gain/icon.png", "cover": "assets/acme_gain/cover.jpg"})
        self.assertEqual((self.root / "site/index/v1/assets/acme_gain/icon.png").read_bytes()[:8], b"\x89PNG\r\n\x1a\n")
        self.assertTrue((self.root / "site/index/v1/assets/acme_gain/cover.jpg").exists())

    def test_build_index_keeps_every_version_and_tells_the_latest_that_can_be_used(self):
        published = self.git(self.market, "rev-parse", "HEAD")

        self.write_module("market/hosted/acme_core", "acme_core", "1.0.0")
        self.write_version("acme_core", "1.0.0", None, tree_hash(self.market / "hosted/acme_core"), extra="yanked: It crashes\n")
        self.write_version("acme_core", "1.1.0-beta.1", None, tree_hash(self.market / "hosted/acme_core"))
        path = self.market / "registry/modules/acme_gain/versions/1.2.3.yaml"
        path.write_text(path.read_text() + "yanked: Use acme_core\n")
        self.write("market/registry/modules/acme_gain/module.yaml", "name: acme_gain\nsummary: A gain stage\ncategories: [dsp]\ndeprecated: Use acme_core\n")
        self.write("market/builds/acme_core/0.9.0.json", json.dumps({"module": "acme_core", "version": "0.9.0", "results": [
            {"platform": "linux", "yup": "10.0.0", "ok": True, "date": "2026-12-13"},
            {"platform": "linux", "yup": "9.1.0", "ok": True, "date": "2026-12-13"},
            {"platform": "mac", "yup": "9.1.0", "ok": True, "date": "2026-12-13"},
            {"platform": "windows", "yup": "9.1.0", "ok": False, "date": "2026-12-13"}]}))
        second = self.commit(self.market, "more versions")
        self.write("site/index/v1/modules/acme_stale.json", "{}")
        self.write("site/index/v1/config.json", "{}")

        self.assertEqual(self.build_index()["data"]["versions"], 4)

        modules = self.read("modules.json", "modules")["modules"]
        self.assertEqual([(module["name"], module["latest"]) for module in modules], [("acme_core", "0.9.0")])

        core = self.read("modules/acme_core.json", "module")
        self.assertEqual([(version["version"], version["source"]["commit"], version.get("yanked")) for version in core["versions"]],
                         [("1.1.0-beta.1", second, None), ("1.0.0", second, "It crashes"), ("0.9.0", published, None)])
        self.assertEqual(core["versions"][2]["platforms"]["verified"], {"mac": ["9.1.0"], "linux": ["9.1.0", "10.0.0"]})

        gain = self.read("modules/acme_gain.json", "module")
        self.assertEqual((gain.get("latest"), gain["deprecated"], gain["versions"][0]["yanked"]), (None, "Use acme_core", "Use acme_core"))
        self.assertFalse((self.root / "site/index/v1/modules/acme_stale.json").exists())

    def test_build_index_is_built_from_a_registry_that_is_valid_and_committed(self):
        commit, tree = self.make_source("acme_gain", "1.3.0", "yup_core acme_core")
        self.write_version("acme_gain", "1.3.0", commit, tree, dependencies="  yup_core:\n  acme_core: ^0.9\n")

        problems = self.build_index(exit_code=12)["error"]["details"]["problems"]
        self.assertEqual(problems, ["registry/modules/acme_gain/versions/1.3.0.yaml: the version is not committed, and the index is built from the history of the registry"])

        self.write("market/registry/modules/acme_gain/module.yaml", "name: acme_gain\n")
        self.assert_problem(self.build_index(exit_code=12)["error"]["details"]["problems"], "registry/modules/acme_gain/module.yaml: summary is missing")
        self.assertFalse((self.root / "site").exists())

    def test_build_index_refuses_what_makes_no_sense(self):
        self.assertEqual(self.build_index(repository=(), exit_code=2)["error"]["hint"], "--repository <url> tells where the registry is cloned from")

        # The remote of the registry is where it is cloned from, as anyone can fetch it
        self.git(self.market, "remote", "add", "origin", "git@git.example:acme/market.git")
        self.build_index(repository=())
        self.assertEqual(self.read("config.json", "config")["repository"], "https://git.example/acme/market.git")
        self.assertEqual(self.read("modules/acme_core.json", "module")["versions"][0]["source"]["git"], "https://git.example/acme/market.git")
        shutil.rmtree(self.root / "site")
        self.assertEqual(self.build_index("--offline", exit_code=5)["error"]["code"], "network")
        self.assertEqual(self.run_json("registry", "build-index", "market", exit_code=2)["error"]["code"], "usage")

        self.write("site/index/v1/notes.txt", "mine\n")
        self.assertIn("is not empty and is not an index", self.build_index(exit_code=2)["error"]["message"])
        self.assertEqual((self.root / "site/index/v1/notes.txt").read_text(), "mine\n")


class ResolverTests(RegistryTestCase):
    """Projects that take their modules from the index of a registry.

    The registry has acme_core 0.9.0 and 1.0.0, and acme_gain 1.2.3 (needs acme_core ^0.9), 1.3.0 (needs
    acme_core ^1.0) and 2.0.0, which needs a framework newer than the one of the project.
    """

    def setUp(self):
        super().setUp()
        self.environment.update({
            "YUP_REGISTRY": str(self.root / "index"),
            "GIT_CONFIG_COUNT": "2",
            "GIT_CONFIG_KEY_1": f"url.{self.market.as_posix()}.insteadOf",
            "GIT_CONFIG_VALUE_1": "https://git.example/market.git",
        })

        self.write_module("market/hosted/acme_core", "acme_core", "1.0.0")
        self.write_version("acme_core", "1.0.0", None, tree_hash(self.market / "hosted/acme_core"))
        self.publish("acme_gain", "1.3.0")
        self.publish("acme_gain", "2.0.0", framework=">=10.0")
        self.write_manifest()

    def publish(self, name, version, core="^1.0", framework=">=9.0", extra=""):
        """Publishes a version of a module that needs acme_core, and builds the index again."""
        commit, tree = self.make_source(name, version, "yup_core acme_core")
        self.write_version(name, version, commit, tree, dependencies=f"  yup_core:\n  acme_core: {core}\n", framework=framework, extra=extra)
        self.build_index()
        return commit, tree

    def build_index(self):
        self.commit(self.market, "a change")
        result = self.run_tool("registry", "build-index", "market", "--output", "index", "--repository", "https://git.example/market.git", env=self.environment)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def tool(self, *args, exit_code=0, env=None):
        result = self.run_tool("-C", "project", *args, "--json", env={**self.environment, **(env or {})})
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def versions(self):
        return {package["name"]: package["version"] for package in self.lock()["packages"]}

    def test_add_takes_the_newest_version_that_supports_the_framework(self):
        document = self.tool("add", "acme_gain")
        self.assertEqual(document["data"], {"added": [{"name": "acme_gain", "version": "1.3.0", "isFramework": False}], "fetched": ["acme_core", "acme_gain"]})
        self.assertEqual(document["warnings"], [])

        # The manifest keeps to what is compatible with the version found, and the lock pins everything it needs
        self.assertTrue((self.project / "yup.yaml").read_text().endswith('dependencies:\n  yup_gui:\n  acme_gain: "^1.3.0"\n'))
        self.assertEqual(self.versions(), {"acme_core": "1.0.0", "acme_gain": "1.3.0"})

        gain = self.package("acme_gain")
        self.assertEqual({key: gain[key] for key in ("source", "registry", "git", "subdir", "vendor", "dependencies")},
                         {"source": "registry", "registry": "default", "git": "https://git.example/acme_gain.git", "subdir": ".", "vendor": "acme", "dependencies": ["acme_core", "yup_core"]})
        self.assertEqual(gain["treeHash"], tree_hash(self.project / ".yup/packages/acme_gain"))

        core = self.package("acme_core")
        self.assertEqual((core["git"], core["subdir"], core["commit"]), ("https://git.example/market.git", "hosted/acme_core", self.git(self.market, "rev-parse", "HEAD~1")))
        self.assertEqual(self.lock()["dependencies"], ["yup_gui", "acme_gain"])

        self.assertEqual(self.tool("list")["data"]["packages"][1]["registry"], "default")
        self.assertIn("    |-- acme_core 1.0.0\n", self.run_tool("-C", "project", "tree").stdout)

    def test_add_takes_the_range_it_is_given(self):
        self.tool("add", "acme_gain@~1.2", "acme_core")
        self.assertTrue((self.project / "yup.yaml").read_text().endswith('  acme_gain: "~1.2"\n  acme_core: "^0.9.0"\n'))
        self.assertEqual(self.versions(), {"acme_core": "0.9.0", "acme_gain": "1.2.3"})

    def test_sync_goes_back_to_older_versions_that_can_be_combined(self):
        self.write_manifest('  acme_gain:\n  acme_core: "^0.9"\n')
        self.tool("sync")
        self.assertEqual(self.versions(), {"acme_core": "0.9.0", "acme_gain": "1.2.3"})

    def test_sync_tells_the_ranges_that_cannot_be_combined_and_who_asks_for_them(self):
        self.write_manifest('  acme_gain: "^1.3"\n  acme_core: "^0.9"\n')
        error = self.tool("sync", exit_code=4)["error"]
        self.assertEqual((error["code"], error["message"]), ("resolution_failed", "no version of acme_core is in ^0.9 (the project) and ^1.0 (acme_gain 1.3.0)"))

        self.write_manifest('  acme_gain: "^2.0"\n')
        self.assertEqual(self.tool("sync", exit_code=4)["error"]["message"], "no version of acme_gain is in ^2.0 (the project), and supports YUP 9.1.0")

        self.write_manifest("  acme_missing:\n")
        error = self.tool("sync", exit_code=4)["error"]
        self.assertEqual(error["message"], f"acme_missing is neither a module of YUP 9.1.0 nor of the registry {self.root / 'index'}")
        self.assertFalse((self.project / "yup.lock").exists())

    def test_add_changes_nothing_when_a_module_is_not_in_the_registry(self):
        manifest = (self.project / "yup.yaml").read_text()
        self.assertEqual(self.tool("add", "acme_missing", exit_code=4)["error"]["code"], "resolution_failed")
        self.assertEqual((self.project / "yup.yaml").read_text(), manifest)

    def test_the_lock_keeps_its_versions_until_they_are_updated(self):
        self.tool("add", "acme_gain")
        commit, _ = self.publish("acme_gain", "1.3.1")

        # A manifest that is the same asks no registry, and one that changed keeps what it can
        self.assertFalse(self.tool("sync", env={"YUP_REGISTRY": "nowhere"})["data"]["lockChanged"])
        self.tool("sync", "--offline", env={"YUP_REGISTRY": "nowhere"})
        self.tool("set", "project.version", "0.4.0")
        self.assertEqual(self.versions()["acme_gain"], "1.3.0")

        dry = self.tool("update", "--dry-run")
        self.assertEqual([(moved["name"], moved["from"], moved["to"]) for moved in dry["data"]["updated"]], [("acme_gain", "1.3.0", "1.3.1")])
        self.assertEqual(self.versions()["acme_gain"], "1.3.0")

        document = self.tool("update", "acme_gain")
        self.assertEqual(document["data"]["updated"], [{"name": "acme_gain", "from": "1.3.0", "to": "1.3.1", "commit": commit}])
        self.assertEqual(self.versions(), {"acme_core": "1.0.0", "acme_gain": "1.3.1"})

    def test_a_yanked_version_stays_in_a_lock_with_a_warning_and_is_never_chosen(self):
        self.tool("add", "acme_gain")
        path = self.market / "registry/modules/acme_gain/versions/1.3.0.yaml"
        path.write_text(path.read_text() + "yanked: It crashes\n")
        self.build_index()

        document = self.tool("set", "project.version", "0.4.0")
        self.assertEqual(document["warnings"], [{"code": "yanked", "message": "acme_gain 1.3.0 is yanked: It crashes"}])
        self.assertEqual(self.versions()["acme_gain"], "1.3.0")

        self.write_manifest("  acme_gain:\n")
        (self.project / "yup.lock").unlink()
        self.assertEqual(self.tool("sync")["warnings"], [])
        self.assertEqual(self.versions(), {"acme_core": "0.9.0", "acme_gain": "1.2.3"})

    def test_sync_refuses_sources_that_are_not_what_the_registry_says(self):
        module = self.root / "index/modules/acme_gain.json"
        module.write_text(module.read_text().replace(tree_hash(self.root / "sources/acme_gain.git"), "sha256-" + "0" * 64))

        self.write_manifest('  acme_gain: "^2.0"\n', framework="path: ../releases")
        error = self.tool("sync", exit_code=6)["error"]
        self.assertEqual(error["code"], "integrity")
        self.assertIn("acme_gain 2.0.0 is not what its registry says", error["message"])

    def test_a_module_comes_from_the_registry_the_manifest_names(self):
        registries = f"\nregistries:\n  company: {json.dumps(str(self.root / 'index'))}\n"
        self.write_manifest('  acme_gain: { version: "^1.3", registry: company }\n', extra=registries)
        self.tool("sync", env={"YUP_REGISTRY": str(self.root / "index")})
        self.assertEqual({package["name"]: package["registry"] for package in self.lock()["packages"]}, {"acme_core": "company", "acme_gain": "company"})

        self.write_manifest('  acme_gain: { version: "^1.3", registry: other }\n', extra=registries)
        self.assertEqual(self.tool("sync", exit_code=3)["error"]["message"], "there is no registry named other")

    def test_what_a_folder_module_needs_comes_from_the_registry(self):
        self.make_package("acme_meter", name="acme_meter", dependencies="yup_core acme_core")
        self.write_manifest("  acme_meter: { path: ../acme_meter }\n")
        self.tool("sync")
        self.assertEqual({package["name"]: package["source"] for package in self.lock()["packages"]}, {"acme_core": "registry", "acme_meter": "path"})
        self.assertEqual(self.versions()["acme_core"], "1.0.0")

    # ==== search, info, outdated, why

    def test_search_finds_modules_by_their_words(self):
        document = self.tool("search", "GAIN")
        self.assertEqual((document["data"]["registry"], document["data"]["total"]), (str(self.root / "index"), 1))
        self.assertEqual([(module["name"], module["latest"]) for module in document["data"]["modules"]], [("acme_gain", "2.0.0")])

        names = lambda *args: [module["name"] for module in self.tool("search", *args)["data"]["modules"]]
        self.assertEqual(names(), ["acme_core", "acme_gain"])
        self.assertEqual(names("shared", "helpers"), ["acme_core"])
        self.assertEqual(names("acme", "--category", "dsp"), ["acme_gain"])
        self.assertEqual(names("--platform", "ios"), [])
        self.assertEqual((names("--limit", "1"), self.tool("search", "--limit", "1")["data"]["total"]), (["acme_core"], 2))

        text = self.run_tool("search", "gain", env=self.environment).stdout
        self.assertEqual(text, "acme_gain  2.0.0     A gain stage\n")
        self.assertEqual(self.run_tool("search", "nothing", env=self.environment).stdout, "No module of the registry matches\n")
        self.assertEqual(self.tool("search", "--limit", "none", exit_code=2)["error"]["code"], "usage")

    def test_info_shows_a_module_and_one_of_its_versions(self):
        document = self.tool("info", "acme_gain")
        self.assertEqual((document["data"]["module"]["name"], document["data"]["version"]["version"]), ("acme_gain", "2.0.0"))

        version = self.tool("info", "acme_gain@1.2.3")["data"]["version"]
        self.assertEqual((version["yup"], version["dependencies"]), (">=9.0", {"yup_core": None, "acme_core": "^0.9"}))

        text = self.run_tool("info", "acme_gain@1.2.3", env=self.environment).stdout
        self.assertTrue(text.startswith("acme_gain 1.2.3 - A gain stage\nvendor:       Acme Audio (acme)\nlicense:      ISC\nyup:          >=9.0\nplatforms:    mac, windows, linux\ndependencies: yup_core, acme_core ^0.9\n"), text)
        self.assertIn("versions:     2.0.0, 1.3.0, 1.2.3\n", text)

        self.assertEqual(self.tool("info", "acme_gain@9.9.9", exit_code=10)["error"]["hint"], "it has 2.0.0, 1.3.0, 1.2.3")
        self.assertEqual(self.tool("info", "acme_missing", exit_code=10)["error"]["code"], "not_found")
        self.assertEqual(self.tool("info", exit_code=2)["error"]["code"], "usage")

    def test_outdated_tells_what_an_update_would_take_and_the_latest(self):
        self.tool("add", "acme_gain@~1.2")
        self.assertEqual(self.tool("outdated")["data"]["outdated"], [{"name": "acme_core", "locked": "0.9.0", "wanted": "0.9.0", "latest": "1.0.0"},
                                                                    {"name": "acme_gain", "locked": "1.2.3", "wanted": "1.2.3", "latest": "2.0.0"}])
        self.publish("acme_gain", "1.2.4", core="^0.9")
        stamp = (self.project / ".yup/packages/acme_gain.json").read_text()

        outdated = self.tool("outdated")["data"]["outdated"]
        self.assertEqual(outdated[1], {"name": "acme_gain", "locked": "1.2.3", "wanted": "1.2.4", "latest": "2.0.0"})
        self.assertEqual((self.versions()["acme_gain"], (self.project / ".yup/packages/acme_gain.json").read_text()), ("1.2.3", stamp))

        lines = self.run_tool("-C", "project", "outdated", env=self.environment).stdout.splitlines()
        self.assertEqual([line.split() for line in lines[:3]], [["name", "locked", "wanted", "latest"], ["acme_core", "0.9.0", "0.9.0", "1.0.0"], ["acme_gain", "1.2.3", "1.2.4", "2.0.0"]])

        self.tool("update")
        self.assertEqual(self.tool("outdated")["data"]["outdated"][1], {"name": "acme_gain", "locked": "1.2.4", "wanted": "1.2.4", "latest": "2.0.0"})

    def test_outdated_tells_the_releases_of_the_framework(self):
        self.write_manifest(framework='version: "=9.0.0"')
        self.tool("sync")
        self.write_manifest(framework='version: "^9.0"')
        self.tool("sync")

        self.assertEqual(self.tool("outdated")["data"]["outdated"], [{"name": "yup", "locked": "9.0.0", "wanted": "9.1.0", "latest": "10.0.0"}])
        self.tool("update", "yup")
        self.assertEqual(self.tool("outdated")["data"]["outdated"], [{"name": "yup", "locked": "9.1.0", "wanted": "9.1.0", "latest": "10.0.0"}])
        self.assertEqual(self.tool("outdated", "--offline")["data"]["outdated"], [])
        self.assertEqual(self.run_tool("-C", "project", "outdated", "--offline", env=self.environment).stdout, "Everything is as new as it can be\n")

    def test_why_tells_what_needs_a_module_and_with_which_ranges(self):
        self.tool("add", "acme_gain")

        document = self.tool("why", "acme_core")
        self.assertEqual(document["data"], {"name": "acme_core", "version": "1.0.0", "isFramework": False, "requiredBy": [{"name": "acme_gain", "version": "1.3.0", "range": "^1.0"}]})
        self.assertEqual(self.tool("why", "acme_gain")["data"]["requiredBy"], [{"name": "the project", "range": "^1.3.0"}])

        framework = self.tool("why", "yup_core")["data"]
        self.assertEqual((framework["isFramework"], framework["requiredBy"]), (True, [{"name": "acme_core", "version": "1.0.0"}, {"name": "acme_gain", "version": "1.3.0"}]))

        text = self.run_tool("-C", "project", "why", "acme_core", env=self.environment).stdout
        self.assertEqual(text, "acme_core 1.0.0 is needed by:\n  acme_gain 1.3.0 (^1.0)\n")
        self.assertEqual(self.tool("why", "acme_missing", exit_code=10)["error"]["code"], "not_found")

    def test_an_index_is_read_over_http_and_kept_for_when_it_cannot_be(self):
        requests = []
        index = self.root / "index"

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                file = index / self.path.lstrip("/")
                tag = '"' + hashlib.sha256(file.read_bytes()).hexdigest()[:16] + '"' if file.is_file() else None
                status = 404 if tag is None else 304 if self.headers.get("If-None-Match") == tag else 200
                requests.append((self.path, status))
                self.send_response(status)

                if status == 200:
                    self.send_header("ETag", tag)
                    self.send_header("Content-Length", str(file.stat().st_size))

                self.end_headers()

                if status == 200:
                    self.wfile.write(file.read_bytes())

            def log_message(self, *args):
                pass

        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        environment = {"YUP_REGISTRY": f"http://127.0.0.1:{server.server_address[1]}/"}

        self.tool("add", "acme_gain", env=environment)
        self.assertEqual(self.versions(), {"acme_core": "1.0.0", "acme_gain": "1.3.0"})
        self.assertIn(("/config.json", 200), requests)
        self.assertIn(("/modules/acme_gain.json", 200), requests)

        # What was read is not downloaded twice
        requests.clear()
        self.tool("update", env=environment)
        self.assertEqual(sorted(set(requests)), [("/config.json", 304), ("/modules/acme_core.json", 304), ("/modules/acme_gain.json", 304)])

        error = self.tool("add", "acme_missing", env=environment, exit_code=4)["error"]
        self.assertIn("acme_missing is neither a module of YUP 9.1.0 nor of the registry http://127.0.0.1", error["message"])

        # Offline and without the server, the index is the one of the cache
        requests.clear()
        self.tool("update", "--offline", env=environment)
        self.assertEqual(requests, [])

        server.shutdown()
        self.tool("update", env=environment)

        shutil.rmtree(self.root / "home")
        self.assertEqual(self.tool("update", env=environment, exit_code=5)["error"]["code"], "network")
        self.assertEqual(self.tool("update", "--offline", env=environment, exit_code=5)["error"]["code"], "network")


class AuthoringTests(RegistryTestCase):
    """Modules made, published and yanked in a checkout of the registry, or through a fork with a gh that is a script."""

    def setUp(self):
        super().setUp()
        self.environment.update({"GIT_AUTHOR_NAME": "yup", "GIT_AUTHOR_EMAIL": "yup@example.com", "GIT_COMMITTER_NAME": "yup", "GIT_COMMITTER_EMAIL": "yup@example.com"})

    def tool(self, *args, exit_code=0, env=None):
        result = self.run_tool(*args, "--json", env={**self.environment, **(env or {})})
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def clone_gain(self):
        """A clone of the repository of acme_gain, in a folder that has the name of the module."""
        work = self.root / "work/acme_gain"
        subprocess.run(["git", "clone", "--quiet", "https://git.example/acme_gain.git", str(work)], env={**os.environ, **self.environment}, check=True, capture_output=True)
        return work

    def read(self, path):
        return (self.market / path).read_text(encoding="utf-8")

    # ==== module new

    def test_module_new_creates_a_module_that_is_ready_to_publish(self):
        document = self.tool("module", "new", "acme_filter", "--summary", "A filter: with a colon", "--holder", "Acme Audio")
        self.assertEqual(document["data"], {"name": "acme_filter", "root": str(self.root / "acme_filter"), "version": "0.1.0"})
        self.assertEqual(sorted(file.name for file in (self.root / "acme_filter").iterdir()), ["LICENSE", "README.md", "acme_filter.cpp", "acme_filter.h", "yup.yaml"])
        self.assertIn("Acme Audio\n", (self.root / "acme_filter/LICENSE").read_text())

        checked = self.tool("module", "check", "acme_filter")["data"]
        self.assertEqual((checked["vendor"], checked["version"], checked["license"], checked["yup"], checked["dependencies"]), ("acme", "0.1.0", "ISC", ">=2.0", ["yup_core"]))

        self.tool("module", "new", "acme_reverb", "--dir", "modules", "--license", "MIT", "--yup", "^9.0")
        self.assertFalse((self.root / "modules/acme_reverb/LICENSE").exists())
        self.assertEqual(self.tool("module", "check", "modules/acme_reverb", exit_code=12)["error"]["details"]["problems"], ["the folder has no LICENSE file"])

        for arguments in (["acme_filter"], ["Filter"], ["acme"], ["acme_delay", "--license", "Proprietary"], ["acme_delay", "--yup", "two"], []):
            self.assertEqual(self.tool("module", "new", *arguments, exit_code=2)["error"]["code"], "usage", arguments)

    # ==== publish, in a checkout of the registry

    def test_publish_writes_the_entry_of_a_version_from_its_repository(self):
        work = self.clone_gain()
        self.write_module("work/acme_gain", "acme_gain", "1.3.0", "yup_core acme_core")
        self.write("work/acme_gain/yup.yaml", (work / "yup.yaml").read_text().replace("  acme_core:\n", '  acme_core: "^0.9"\n'))

        self.assertIn("changes that are not committed", self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"])
        commit = self.commit(work, "1.3.0")
        self.assertIn("is not pushed", self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"])
        subprocess.run(["git", "-C", str(work), "push", "--quiet", "origin", "HEAD:refs/heads/release"], env={**os.environ, **self.environment}, check=True, capture_output=True)

        dry = self.tool("publish", "work/acme_gain", "--registry-dir", "market", "--dry-run")
        self.assertEqual([file["path"] for file in dry["data"]["files"]], ["registry/modules/acme_gain/module.yaml", "registry/modules/acme_gain/versions/1.3.0.yaml"])
        self.assertFalse((self.market / "registry/modules/acme_gain/versions/1.3.0.yaml").exists())

        document = self.tool("publish", "work/acme_gain", "--registry-dir", "market")
        self.assertEqual({key: document["data"][key] for key in ("name", "version", "treeHash", "isNewModule", "isNewVendor", "registry")},
                         {"name": "acme_gain", "version": "1.3.0", "treeHash": tree_hash(work), "isNewModule": False, "isNewVendor": False, "registry": str(self.market)})
        self.assertEqual(self.read("registry/modules/acme_gain/versions/1.3.0.yaml"),
                         f'version: 1.3.0\nsource:\n  git: "https://git.example/acme_gain.git"\n  commit: "{commit}"\n  subdir: "."\ntreeHash: {tree_hash(work)}\n'
                         'license: ISC\nyup: ">=9.0"\ndependencies:\n  yup_core:\n  acme_core: "^0.9"\nplatforms: [mac, windows, linux]\n')

        # The maintainers the registry has stay, and the rest is what the manifest of the module says
        self.assertEqual(self.read("registry/modules/acme_gain/module.yaml"), 'name: acme_gain\nsummary: "A module"\ncategories: [dsp]\nmaintainers: [mona]\n')

        # What was written is a change the registry accepts from a maintainer of the module
        validated = self.tool("registry", "validate", "market", "--base", "main", "--author", "mona")["data"]
        self.assertEqual((validated["verified"], validated["change"]["reasons"]), (["acme_gain 1.3.0"], ["a new version: acme_gain 1.3.0"]))

        self.assertIn("is published already", self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"])

    def test_publish_hosts_the_sources_of_a_module_of_a_new_vendor(self):
        self.tool("module", "new", "beta_delay", "--dir", "work", "--summary", "A delay", "--yup", ">=9.0")
        self.write("work/beta_delay/.DS_Store", "left by the desktop")
        arguments = ["publish", "work/beta_delay", "--hosted", "--registry-dir", "market"]

        self.assertIn("--owner <login>", self.tool(*arguments, exit_code=2)["error"]["hint"])

        document = self.tool(*arguments, "--owner", "stranger", "--vendor-name", "Beta Audio")
        self.assertEqual((document["data"]["isNewModule"], document["data"]["isNewVendor"]), (True, True))
        self.assertEqual(self.read("registry/vendors/beta.yaml"), 'name: "Beta Audio"\nowners: [stranger]\n')
        self.assertIn("source:\n  hosted: true\n", self.read("registry/modules/beta_delay/versions/0.1.0.yaml"))
        self.assertEqual(self.read("registry/modules/beta_delay/README.md"), "# beta_delay\n\nA delay\n")
        self.assertEqual(sorted(file.name for file in (self.market / "hosted/beta_delay").iterdir()), ["LICENSE", "README.md", "beta_delay.cpp", "beta_delay.h", "yup.yaml"])

        validated = self.tool("registry", "validate", "market", "--base", "main", "--author", "stranger")["data"]
        self.assertEqual(validated["verified"], ["beta_delay 0.1.0"])
        self.assertEqual(validated["change"]["reasons"][:2], ["a new vendor: beta", "a new module: beta_delay"])

    def test_publish_refuses_a_module_that_is_not_ready(self):
        self.tool("module", "new", "acme_filter", "--license", "MIT")
        error = self.tool("publish", "acme_filter", "--hosted", "--registry-dir", "market", exit_code=12)["error"]
        self.assertEqual(error["details"]["problems"], ["the folder has no LICENSE file"])

        self.write("acme_filter/LICENSE", "MIT\n")
        self.assertIn("is not in a git repository", self.tool("publish", "acme_filter", "--registry-dir", "market", exit_code=2)["error"]["message"])
        self.assertEqual(self.tool("publish", "acme_filter", "--hosted", "--registry-dir", "framework", exit_code=10)["error"]["code"], "not_found")
        self.assertEqual(self.tool("publish", "acme_filter", "--hosted", exit_code=8, env={"YUP_GH": "nowhere"})["error"]["code"], "toolchain_missing")

    # ==== yank

    def test_yank_marks_a_version_and_undoes_it(self):
        published = self.read("registry/modules/acme_gain/versions/1.2.3.yaml")

        self.tool("yank", "acme_gain@1.2.3", "--reason", "It crashes: use 1.3.0", "--registry-dir", "market", "--dry-run")
        self.assertEqual(self.read("registry/modules/acme_gain/versions/1.2.3.yaml"), published)

        document = self.tool("yank", "acme_gain@1.2.3", "--reason", "It crashes: use 1.3.0", "--registry-dir", "market")
        self.assertEqual({key: document["data"][key] for key in ("name", "version", "yanked")}, {"name": "acme_gain", "version": "1.2.3", "yanked": True})
        self.assertEqual(self.read("registry/modules/acme_gain/versions/1.2.3.yaml"), published + 'yanked: "It crashes: use 1.3.0"\n')

        change = self.tool("registry", "validate", "market", "--base", "main", "--author", "octocat")["data"]["change"]
        self.assertEqual((change["yanked"], change["needsMaintainer"]), ([{"module": "acme_gain", "version": "1.2.3"}], True))

        self.tool("yank", "acme_gain@1.2.3", "--undo", "--registry-dir", "market")
        self.assertEqual(self.read("registry/modules/acme_gain/versions/1.2.3.yaml"), published)

        for arguments, code in ((["acme_gain@1.2.3", "--undo"], 2), (["acme_gain@1.2.3"], 2), (["acme_gain", "--reason", "x"], 2), (["acme_gain@1.2.3", "--undo", "--reason", "x"], 2), (["acme_gain@9.9.9", "--reason", "x"], 10)):
            self.assertEqual(self.tool("yank", *arguments, "--registry-dir", "market", exit_code=code)["error"]["exit"], code, arguments)

    # ==== publish and yank, through a fork and a pull request

    @unittest.skipIf(os.name == "nt", "the gh of the test is a script, which Windows does not run")
    def test_publish_and_yank_open_a_pull_request_from_a_fork(self):
        fork = self.root / "fork"
        subprocess.run(["git", "clone", "--quiet", str(self.market), str(fork)], check=True, capture_output=True)

        self.write("bin/gh", "#!/usr/bin/env python3\nimport sys\nfrom pathlib import Path\n"
                             "with (Path(__file__).parent / 'gh.log').open('a') as log:\n    log.write(' '.join(sys.argv[1:]) + '\\n')\n"
                             "print('tester' if sys.argv[1] == 'api' else 'https://git.example/hub/market/pull/7' if sys.argv[1] == 'pr' else '')\n")
        (self.root / "bin/gh").chmod(0o755)

        self.environment.update({
            "YUP_GH": str(self.root / "bin/gh"),
            "YUP_REGISTRY": str(self.root / "index"),
            "GIT_CONFIG_COUNT": "3",
            "GIT_CONFIG_KEY_1": f"url.{self.market.as_posix()}.insteadOf", "GIT_CONFIG_VALUE_1": "https://git.example/hub/market.git",
            "GIT_CONFIG_KEY_2": f"url.{fork.as_posix()}.insteadOf", "GIT_CONFIG_VALUE_2": "https://git.example/tester/market.git",
        })
        self.run_tool("registry", "build-index", "market", "--output", "index", "--repository", "https://git.example/hub/market.git", env=self.environment)

        self.tool("module", "new", "beta_delay", "--dir", "work", "--yup", ">=9.0")
        document = self.tool("publish", "work/beta_delay", "--hosted", "--vendor-name", "Beta Audio")
        self.assertEqual(document["data"]["pullRequest"], "https://git.example/hub/market/pull/7")
        self.assertEqual(document["data"]["registry"], str(self.root / "home/cache/publish/market"))

        # The fork has the change on a branch, made from the registry as it is
        branch = "publish/beta_delay-0.1.0"
        self.assertEqual(self.git(fork, "log", "-1", "--format=%s", branch), "beta_delay 0.1.0")
        self.assertEqual(self.git(fork, "rev-parse", f"{branch}~1"), self.git(self.market, "rev-parse", "HEAD"))
        self.assertIn("registry/vendors/beta.yaml", self.git(fork, "show", "--name-only", "--format=", branch).splitlines())
        self.assertEqual(self.git(fork, "show", f"{branch}:registry/vendors/beta.yaml"), 'name: "Beta Audio"\nowners: [tester]')

        log = (self.root / "bin/gh.log").read_text().splitlines()
        self.assertEqual(log[:2], ["api user --jq .login", "repo fork https://git.example/hub/market --clone=false"])
        self.assertTrue(log[2].startswith(f"pr create --repo https://git.example/hub/market --head tester:{branch} --title beta_delay 0.1.0 --body "), log[2])

        # A second change starts from the registry again, in the same clone
        self.assertEqual(self.run_tool("yank", "acme_gain@1.2.3", "--reason", "It crashes", env=self.environment).stdout, "Opened https://git.example/hub/market/pull/7\nIt is checked, then approved by a maintainer of the registry before it is merged.\n")
        self.assertEqual(self.git(fork, "show", "--name-only", "--format=%s", "yank/acme_gain-1.2.3").split(), ["Yank", "acme_gain", "1.2.3", "registry/modules/acme_gain/versions/1.2.3.yaml"])
        self.assertEqual(self.tool("publish", "work/beta_delay", "--hosted", "--offline", exit_code=5)["error"]["code"], "network")


@unittest.skipIf(os.name == "nt", "the release of the test is a shell script, which Windows does not run")
class SelfUpdateTests(CliTestCase):
    """A copy of the tool that updates itself from releases served by a local server."""

    def setUp(self):
        super().setUp()
        self.platform = "macos-universal" if sys.platform == "darwin" else "linux-arm64" if platform.machine() in ("aarch64", "arm64") else "linux-x64"
        self.tool = self.root / "bin/yup"
        self.tool.parent.mkdir()
        shutil.copy2(BINARY, self.tool)

        # The latest release is one of the releases: the same files at another address
        self.make_release("download/v9.0.0", "9.0.0")
        self.make_release("download/v9.9.9", "9.9.9")
        shutil.copytree(self.root / "releases/download/v9.9.9", self.root / "releases/latest/download")

        class Handler(http.server.SimpleHTTPRequestHandler):
            def log_message(self, *args):
                pass

        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), lambda *args: Handler(*args, directory=str(self.root / "releases")))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.environment = {"YUP_RELEASES": f"http://127.0.0.1:{server.server_address[1]}"}

    def make_release(self, folder, version, platforms=None):
        """A release whose yup is a script that tells its version, described as the release workflow does."""
        release = self.root / "releases" / folder
        shutil.rmtree(release, ignore_errors=True)
        release.mkdir(parents=True)
        self.write("package/yup", f"#!/bin/sh\necho 'yup {version}'\n")
        (self.root / "package/yup").chmod(0o755)

        for name in platforms or [self.platform]:
            with tarfile.open(release / f"yup-{name}.tar.gz", "w:gz") as archive:
                archive.add(self.root / "package/yup", "yup")

        subprocess.run([sys.executable, str(ROOT / "tools/make_release.py"), str(release), f"v{version}"], check=True, capture_output=True)

    def update(self, *args, exit_code=0):
        result = subprocess.run([str(self.tool), "self", "update", "--json", *args], env={**os.environ, **self.environment}, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual([error.message for error in OUTPUT_SCHEMA.iter_errors(document)], [])
        return document

    def version(self):
        return subprocess.run([str(self.tool), "version"], capture_output=True, text=True, timeout=60).stdout.strip()

    def test_self_update_replaces_the_binary_with_the_latest_release(self):
        current = self.version()

        document = self.update("--dry-run")
        self.assertEqual(document["data"], {"from": current.removeprefix("yup "), "to": "9.9.9", "platform": self.platform, "executable": str(self.tool)})
        self.assertEqual(self.version(), current)

        self.assertEqual(self.update()["data"]["to"], "9.9.9")
        self.assertEqual(self.version(), "yup 9.9.9")
        self.assertTrue(os.access(self.tool, os.X_OK))
        self.assertEqual(sorted(file.name for file in self.tool.parent.iterdir()), ["yup"])

    def test_self_update_takes_the_release_it_is_given(self):
        self.assertEqual(self.update("--to", "v9.0.0")["data"]["to"], "9.0.0")
        self.assertEqual(self.version(), "yup 9.0.0")

    def test_self_update_changes_nothing_when_there_is_nothing_to_take(self):
        current = self.version()
        self.make_release("latest/download", current.removeprefix("yup "))
        self.assertEqual(self.run_tool("self", "update", env=self.environment).stdout, f"{current} is the latest release\n")

        self.assertEqual(self.update("--to", "8.0.0", exit_code=10)["error"]["code"], "not_found")
        self.assertEqual(self.update("--to", "newest", exit_code=2)["error"]["code"], "usage")
        self.assertEqual(self.update("--offline", exit_code=5)["error"]["code"], "network")

        self.make_release("latest/download", "9.9.9", platforms=["plan9-mips"])
        self.assertEqual(self.update(exit_code=10)["error"]["message"], f"yup 9.9.9 has no binary for {self.platform}")
        self.assertEqual(self.version(), current)

    def test_self_update_refuses_an_archive_that_is_not_the_one_published(self):
        current = self.version()
        archive = self.root / f"releases/download/v9.9.9/yup-{self.platform}.tar.gz"
        archive.write_bytes(archive.read_bytes() + b"more")

        error = self.update(exit_code=6)["error"]
        self.assertEqual(error["code"], "integrity")
        self.assertIn("is not what was published", error["message"])
        self.assertEqual((self.version(), sorted(file.name for file in self.tool.parent.iterdir())), (current, ["yup"]))


if __name__ == "__main__":
    unittest.main()
