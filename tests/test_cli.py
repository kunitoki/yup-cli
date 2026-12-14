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
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

BINARY = str(Path(sys.argv.pop(1)).resolve())
ROOT = Path(__file__).resolve().parent.parent
OUTPUT_SCHEMA = Draft202012Validator(json.loads((ROOT / "schemas/cli-output-v1.schema.json").read_text(encoding="utf-8")))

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


class CliTests(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
