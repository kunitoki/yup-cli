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
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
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

    def run_tool(self, *args, env=None):
        environment = {key: value for key, value in os.environ.items() if key not in ("CI", "NO_COLOR") and not key.startswith("YUP_")}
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

    def test_sync_cannot_resolve_a_registry_module_yet(self):
        for dependency in ("  acme_gain:\n", '  acme_gain: "^1.0"\n'):
            self.write_manifest(dependency)
            document = self.sync(exit_code=4)
            self.assertEqual(document["error"]["code"], "resolution_failed")
            self.assertIn("--path", document["error"]["hint"])

    def test_sync_needs_what_a_package_depends_on(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")

        document = self.sync(exit_code=4)
        self.assertIn("acme_gain needs acme_core", document["error"]["message"])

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
        self.assertTrue(self.manifest().endswith(f'  acme_gain: {{ git: "{repository}", tag: v1.2.3, subdir: acme_gain }}\n'))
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
        self.assertIn("acme_gain needs acme_core", self.run_json("-C", "project", "remove", "acme_core", exit_code=4)["error"]["message"])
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


if __name__ == "__main__":
    unittest.main()
