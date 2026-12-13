# /// script
# requires-python = ">=3.11"
# dependencies = ["jsonschema>=4.20"]
# ///
# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Tests the tool from the outside, as a person or a program runs it.

Run with: uv run tests/test_cli.py /path/to/yup
"""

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


if __name__ == "__main__":
    unittest.main()
