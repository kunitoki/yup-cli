# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Tests the tool from the outside, as a person or a program runs it.

Run with: just test, or pytest tests/test_cli.py --binary /path/to/yup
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
import threading
from pathlib import Path

import pytest
from jsonschema import Draft202012Validator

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


class Workspace:
    """A folder of its own for each test, and what runs the tool in it."""

    @pytest.fixture(autouse=True)
    def workspace(self, tmp_path, binary):
        self.binary = binary
        self.root = tmp_path.resolve()
        self.servers = []

        # The registry of the tests has no module, unless a test makes another: the marketplace is never asked
        (self.root / "empty-index").mkdir()
        (self.root / "empty-index/config.json").write_text('{ "index": 1, "name": "empty", "repository": "nowhere", "minimumCli": "0.1.0", "generated": "2026-12-14T00:00:00Z" }\n')

        yield

        for server in self.servers:
            server.shutdown()
            server.server_close()

    def serve(self, handler):
        """Starts an HTTP server on a free local port, stopped when the test ends, and returns it."""
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.servers.append(server)
        return server

    def environment_of(self, env=None):
        """The environment the tool runs with: nothing of the machine tells it how to behave."""
        environment = {key: value for key, value in os.environ.items() if key not in ("CI", "NO_COLOR") and not key.startswith("YUP_")}
        environment.update({"YUP_HOME": str(self.root / "home"), "YUP_REGISTRY": str(self.root / "empty-index")})
        environment.update(env or {})
        return environment

    def run_tool(self, *args, env=None, timeout=60, stdin=None):
        return subprocess.run([self.binary, *args], cwd=self.root, env=self.environment_of(env), input=stdin, capture_output=True, text=True, timeout=timeout)

    def run_on_terminal(self, *args, env=None, columns=300):
        """Runs the tool with a terminal as its standard error: returns its exit code, its output and what the terminal was sent."""
        import fcntl
        import pty
        import termios

        terminal, standard_error = pty.openpty()
        fcntl.ioctl(standard_error, termios.TIOCSWINSZ, struct.pack("HHHH", 24, columns, 0, 0))
        process = subprocess.Popen([self.binary, *args], cwd=self.root, env=self.environment_of({"TERM": "xterm", **(env or {})}),
                                   stdout=subprocess.PIPE, stderr=standard_error, text=True)
        os.close(standard_error)
        sent = b""

        # The terminal ends when the tool does: by an error on Linux, by nothing left to read on macOS
        while True:
            try:
                chunk = os.read(terminal, 65536)
            except OSError:
                break

            if not chunk:
                break

            sent += chunk

        os.close(terminal)
        output = process.stdout.read()
        process.stdout.close()
        return process.wait(timeout=60), output, sent.decode()

    def mcp(self, *requests):
        """Sends requests to `yup mcp`, each a method with its params, and returns the result of each."""
        messages = [{"jsonrpc": "2.0", "id": 0, "method": "initialize",
                     "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "test", "version": "1"}}},
                    {"jsonrpc": "2.0", "method": "notifications/initialized"}]
        messages += [{"jsonrpc": "2.0", "id": index + 1, "method": method, "params": params} for index, (method, params) in enumerate(requests)]

        result = self.run_tool("mcp", stdin="".join(json.dumps(message) + "\n" for message in messages), timeout=900)
        assert result.returncode == 0, result.stderr

        # The output holds the answers and nothing else, one per line
        answers = {answer["id"]: answer for answer in map(json.loads, result.stdout.splitlines())}
        assert answers[0]["result"]["serverInfo"] == {"name": "yup", "version": (ROOT / "VERSION").read_text().strip()}
        return [answers[index + 1]["result"] for index in range(len(requests))]

    def call(self, name, **arguments):
        """Calls a tool of `yup mcp` and returns its result."""
        return self.mcp(("tools/call", {"name": name, "arguments": arguments}))[0]

    def run_json(self, *args, exit_code=0):
        """Runs the tool with --json, checks the document it prints and returns it."""
        result = self.run_tool(*args, "--json")
        assert result.returncode == exit_code, result.stderr
        assert result.stderr == ""
        assert result.stdout.count("\n") == 1, "one document on one line"

        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        assert document["ok"] == (exit_code == 0)

        if exit_code != 0:
            assert document["error"]["exit"] == exit_code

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
        assert document["command"] == "module check"
        assert document["error"]["code"] == "validation_failed"

        problems = document["error"]["details"]["problems"]
        assert f"{len(problems)} problem" in document["error"]["message"]
        return problems

    def assert_problem(self, problems, text):
        assert any(text in problem for problem in problems), f"no problem tells '{text}': {problems}"

    def git(self, folder, *args):
        """Runs git in a folder, whatever the configuration of the machine, and returns what it printed."""
        settings = ["-c", "user.name=yup", "-c", "user.email=yup@example.com", "-c", "commit.gpgsign=false", "-c", "tag.gpgsign=false"]
        result = subprocess.run(["git", "-C", str(folder), *settings, *args], capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stderr
        return result.stdout.strip()

    def commit(self, folder, message="change"):
        """Commits everything in a folder, making it a repository first, and returns the commit."""
        if not (folder / ".git").exists():
            self.git(folder, "init", "--quiet", "--initial-branch", "main")

        self.git(folder, "add", "--all")
        self.git(folder, "commit", "--quiet", "--message", message)
        return self.git(folder, "rev-parse", "HEAD")


class TestCli(Workspace):
    # ==== version

    def test_version_prints_the_name_and_a_semantic_version(self):
        for args in (["version"], ["--version"], ["-V"]):
            result = self.run_tool(*args)
            assert result.returncode == 0, result.stderr
            assert re.search(r"^yup \d+\.\d+\.\d+\n$", result.stdout)
            assert result.stderr == ""

    def test_version_is_the_one_of_the_version_file_wherever_the_tool_tells_it(self):
        version = (ROOT / "VERSION").read_text().strip()
        assert self.run_tool("version").stdout == f"yup {version}\n"
        assert self.run_json("help")["data"]["version"] == version

        # The locks the tool writes tell which version wrote them
        self.write("framework/modules/yup_core/yup_core.h", declaration("yup_core", "yup", "9.1.0", ""))
        self.write("framework/CMakeLists.txt", "project (yup)\n")
        self.write("project/yup.yaml", "manifest: 1\n\nproject:\n  name: Demo\n  version: 3.2.1\n\nyup:\n  path: ../framework\n\ndependencies:\n  yup_core:\n")
        assert self.run_tool("-C", "project", "sync").returncode == 0
        assert json.loads((self.root / "project/yup.lock").read_text())["generator"] == f"yup {version}"

    def test_version_as_json_tells_the_tool_and_the_framework_it_was_built_with(self):
        document = self.run_json("version")
        assert document["command"] == "version"
        assert re.search(r"^\d+\.\d+\.\d+$", document["data"]["version"])
        assert re.search(r"^\d+\.\d+\.\d+$", document["data"]["yup"])

    def test_version_refuses_an_argument(self):
        document = self.run_json("version", "now", exit_code=2)
        assert document["error"]["code"] == "usage"
        assert "'now'" in document["error"]["message"]

    # ==== help

    def test_no_arguments_is_the_help(self):
        bare = self.run_tool()
        assert bare.returncode == 0, bare.stderr
        assert "Usage: yup [options] <command> [arguments]" in bare.stdout
        assert bare.stdout == self.run_tool("help").stdout
        assert bare.stdout == self.run_tool("--help").stdout

    def test_help_lists_every_command_and_global_option(self):
        text = self.run_tool("help").stdout
        document = self.run_json("help")

        for command in document["data"]["commands"]:
            assert command["usage"].removeprefix("yup ") in text
            assert command["summary"]

        for option in document["data"]["globalOptions"]:
            for name in option["names"]:
                assert name in text

        names = [command["name"] for command in document["data"]["commands"]]
        assert "help" in names
        assert "version" in names
        assert len(names) == len(set(names))

    def test_help_of_a_command_is_the_same_however_it_is_asked(self):
        asked = self.run_tool("help", "version")
        assert asked.returncode == 0, asked.stderr
        assert "Usage: yup version" in asked.stdout
        assert asked.stdout == self.run_tool("version", "--help").stdout
        assert asked.stdout == self.run_tool("-h", "version").stdout

        document = self.run_json("help", "version")
        assert [command["name"] for command in document["data"]["commands"]] == ["version"]

    def test_help_of_an_unknown_command_is_a_usage_error(self):
        document = self.run_json("help", "nothing", exit_code=2)
        assert document["command"] == "help"
        assert document["error"]["code"] == "usage"

    def test_exit_codes_are_the_documented_ones(self):
        """The table of docs/design/cli.md and the tool tell the same exit codes."""
        design = (ROOT / "docs/design/cli.md").read_text(encoding="utf-8")
        documented = {int(code): name for code, name in re.findall(r"^\| (\d+) \| `(\w+)` \|", design, re.MULTILINE)}
        documented[0] = "ok"

        told = {entry["code"]: entry["name"] for entry in self.run_json("help")["data"]["exitCodes"]}
        assert told == documented
        assert sorted(told) == list(range(13))

    # ==== global options

    def test_global_options_are_taken_before_and_after_the_command(self):
        before = self.run_tool("--json", "version")
        after = self.run_tool("version", "--json")
        assert before.returncode == 0, before.stderr
        assert before.stdout == after.stdout

        for args in (["--quiet", "version"], ["version", "-v"], ["--no-input", "--offline", "version"], ["--color", "never", "version"], ["version", "--color=always"]):
            result = self.run_tool(*args)
            assert result.returncode == 0, f"{args}: {result.stderr}"

    def test_color_takes_only_its_three_values(self):
        document = self.run_json("--color", "blue", "version", exit_code=2)
        assert document["error"]["code"] == "usage"

    def test_directory_runs_in_that_folder_or_fails(self):
        (self.root / "project").mkdir()

        for args in (["--directory", "project", "version"], ["-C", "project", "version"], ["version", "--directory=project"]):
            result = self.run_tool(*args)
            assert result.returncode == 0, f"{args}: {result.stderr}"

        document = self.run_json("--directory", "missing", "version", exit_code=2)
        assert "'missing'" in document["error"]["message"]

    # ==== errors

    def test_unknown_command_is_a_usage_error_on_stderr(self):
        result = self.run_tool("frobnicate")
        assert result.returncode == 2
        assert result.stdout == ""
        assert "error: unknown command 'frobnicate'" in result.stderr
        assert "hint: " in result.stderr

    def test_unknown_command_as_json_is_one_document_and_nothing_on_stderr(self):
        document = self.run_json("frobnicate", exit_code=2)
        assert document["command"] == ""
        assert document["data"] is None
        assert document["error"]["code"] == "usage"
        assert document["error"]["hint"]

    def test_unknown_option_is_a_usage_error(self):
        for args in (["--frobnicate"], ["version", "--frobnicate"], ["help", "-x"]):
            document = self.run_json(*args, exit_code=2)
            assert document["error"]["code"] == "usage"
            assert args[-1] in document["error"]["message"]

    def test_environment_does_not_change_what_a_command_prints(self):
        plain = self.run_tool("version", "--json")
        scripted = self.run_tool("version", "--json", env={"CI": "true", "NO_COLOR": "1", "YUP_NO_INPUT": "1", "YUP_OFFLINE": "1"})
        assert scripted.returncode == 0, scripted.stderr
        assert plain.stdout == scripted.stdout

    # ==== module check

    def test_module_check_accepts_a_module_and_tells_its_tree_hash(self):
        folder = self.make_module()

        document = self.run_json("module", "check", "acme_gain")
        assert document["command"] == "module check"
        assert document["data"] == (
            {
                "name": "acme_gain",
                "vendor": "acme",
                "version": "1.2.3",
                "license": "ISC",
                "yup": ">=2.0",
                "dependencies": ["yup_core"],
                "treeHash": tree_hash(folder),
            })

        text = self.run_tool("module", "check", "acme_gain")
        assert text.returncode == 0, text.stderr
        assert "acme_gain 1.2.3 is ready to publish" in text.stdout
        assert tree_hash(folder) in text.stdout

    def test_module_check_runs_in_the_folder_of_the_module(self):
        folder = self.make_module()

        document = self.run_json("-C", "acme_gain", "module", "check")
        assert document["data"]["treeHash"] == tree_hash(folder)
        assert document["data"] == self.run_json("module", "check", str(folder))["data"]

    def test_module_check_hashes_the_same_whatever_git_and_the_desktop_leave(self):
        folder = self.make_module()
        clean = self.run_json("module", "check", "acme_gain")["data"]["treeHash"]

        self.write("acme_gain/.DS_Store", "finder")
        self.write("acme_gain/.git/HEAD", "ref: refs/heads/main\n")
        assert self.run_json("module", "check", "acme_gain")["data"]["treeHash"] == clean

        self.write("acme_gain/dsp/acme_Gain.h", "struct Gain { float value; };\n")
        changed = self.run_json("module", "check", "acme_gain")["data"]["treeHash"]
        assert changed != clean
        assert changed == tree_hash(folder)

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
        assert result.returncode == 12
        assert result.stdout == ""
        assert "error: 2 problems in acme_gain\n" in result.stderr
        assert result.stderr.count("\n  - ") == 2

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
        assert document["error"]["code"] == "not_found"

        self.make_module()
        document = self.run_json("module", "check", "acme_gain", "acme_gain", exit_code=2)
        assert document["error"]["code"] == "usage"


class ProjectWorkspace(Workspace):
    """Projects with a framework and modules that are folders or local repositories: nothing uses the network."""

    PROJECT = "manifest: 1\n\nproject:\n  name: Demo\n  version: 0.3.0\n\nplugin:\n  code: Demo\n  formats: [clap, vst3]\n"

    @pytest.fixture(autouse=True)
    def project_workspace(self, workspace):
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
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def lock(self):
        lock = json.loads((self.project / "yup.lock").read_text(encoding="utf-8"))
        assert [error.message for error in LOCK_SCHEMA.iter_errors(lock)] == []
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


class TestProject(ProjectWorkspace):
    # ==== sync

    def test_sync_locks_a_framework_and_a_module_that_are_folders(self):
        self.make_package("acme_gain")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n")

        document = self.sync()
        assert document["data"]["lockChanged"]
        assert document["data"]["framework"] == {"source": "path", "version": "9.1.0", "path": "../framework"}
        assert document["data"]["dependencies"] == ["yup_gui", "acme_gain"]

        lock = self.lock()
        assert lock["manifestHash"] == manifest_hash(self.project / "yup.yaml")
        assert lock["project"] == {"name": "Demo", "version": "0.3.0"}
        assert lock["plugin"] == {"code": "Demo", "formats": ["clap", "vst3"]}
        assert lock["yup"] == {"source": "path", "version": "9.1.0", "path": "../framework"}
        assert lock["dependencies"] == ["yup_gui", "acme_gain"]
        assert lock["packages"] == (
            [{"name": "acme_gain", "vendor": "acme", "version": "1.2.3", "source": "path", "path": "../acme_gain", "dependencies": ["yup_core"]}])

    @pytest.mark.skipif(os.name == "nt", reason="the test makes a terminal as POSIX does")
    def test_progress_is_drawn_on_a_terminal_and_nowhere_else(self):
        self.make_package("sources/acme_gain")
        commit = self.commit(self.root / "sources/acme_gain")
        self.write_manifest(f'  yup_gui:\n  acme_gain: {{ git: "{self.root / "sources/acme_gain"}", rev: "{commit}" }}\n')

        # A fetch that lasts long enough to be told
        self.write("slow-git", '#!/bin/sh\ncase " $* " in *" fetch "*) sleep 0.5 ;; esac\nexec git "$@"\n')
        os.chmod(self.root / "slow-git", 0o755)
        slow = {"YUP_GIT": str(self.root / "slow-git")}

        def sync(*args, env=None, **options):
            shutil.rmtree(self.project / ".yup", ignore_errors=True)
            code, output, sent = self.run_on_terminal("-C", "project", "sync", *args, env={**slow, **(env or {})}, **options)
            assert code == 0, output + sent
            assert (self.project / ".yup/packages/acme_gain/acme_gain.h").is_file()
            return output, sent

        # On a terminal the step is one line, drawn over itself and erased at the end: the result is not touched
        output, sent = sync()
        assert re.search(rf"\r[-\\|/] Fetching {re.escape(str(self.root))}/sources/acme_gain at {commit[:7]}", sent)
        assert re.search(r"\r +\r$", sent)
        assert "\n" not in sent
        assert output.startswith("Locked ") or output.startswith("The lock")
        assert "Fetching" not in output and "\r" not in output

        # A line never wraps: it is cut to the width of the terminal
        drawn = [line for line in sync(columns=40)[1].split("\r") if line.strip()]
        assert drawn and all(len(line) == 39 and line[2:].startswith("Fetching /") for line in drawn)

        # A program, an agent or a CI log is sent nothing, even with a terminal
        assert sync("--json")[1] == ""
        assert sync("--quiet")[1] == ""
        assert sync("--no-input")[1] == ""
        assert sync(env={"CI": "true"})[1] == ""
        assert sync(env={"YUP_NO_INPUT": "1"})[1] == ""
        assert sync(env={"TERM": "dumb"})[1] == ""

        # Without a terminal nothing is drawn, and --verbose tells each step as a line
        shutil.rmtree(self.project / ".yup")
        assert self.run_tool("-C", "project", "sync", env=slow).stderr == ""

        shutil.rmtree(self.project / ".yup")
        result = self.run_tool("-C", "project", "sync", "--verbose", env=slow)
        assert result.stderr == f"Fetching {self.root}/sources/acme_gain at {commit[:7]}\n"
        assert sync("--verbose")[1].replace("\r\n", "\n") == result.stderr

    def test_sync_writes_the_bootstrap_and_keeps_the_store_out_of_git(self):
        self.write_manifest()
        self.sync()

        assert (self.project / "cmake/yup_bootstrap.cmake").read_bytes() == (ROOT / "cmake/yup_bootstrap.cmake").read_bytes()
        assert (self.project / ".yup/.gitignore").read_text() == "*\n"

    def test_sync_twice_changes_nothing(self):
        self.write_manifest()
        self.sync()
        written = (self.project / "yup.lock").read_bytes()

        document = self.sync()
        assert not document["data"]["lockChanged"]
        assert (self.project / "yup.lock").read_bytes() == written
        assert "yup.lock is up to date" in self.run_tool("-C", "project", "sync").stdout

    def test_sync_runs_from_a_folder_inside_the_project(self):
        self.write_manifest()
        self.write("project/source/main.cpp", "int main() {}\n")

        result = self.run_tool("-C", "project/source", "sync")
        assert result.returncode == 0, result.stderr
        assert "Locked YUP 9.1.0 and 0 packages" in result.stdout
        assert (self.project / "yup.lock").exists()
        assert not (self.project / "source/yup.lock").exists()

    def test_sync_fetches_a_module_of_a_repository_at_a_tag(self):
        repository = self.root / "modules"
        self.make_package("modules/acme_gain")
        self.write("modules/README.md", "Not part of the module\n")
        commit = self.commit(repository)
        self.git(repository, "tag", "v1.2.3")

        self.write_manifest(f"  acme_gain: {{ git: {repository}, tag: v1.2.3, subdir: acme_gain }}\n")
        document = self.sync()
        assert document["data"]["fetched"] == ["acme_gain"]

        fetched = self.project / ".yup/packages/acme_gain"
        assert sorted(file.name for file in fetched.iterdir()) == [".clang-format", "LICENSE", "acme_gain.cpp", "acme_gain.h"]
        assert self.package("acme_gain") == (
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
            })
        assert tree_hash(fetched) == tree_hash(repository / "acme_gain")
        assert json.loads((self.project / ".yup/packages/acme_gain.json").read_text()) == {"commit": commit, "treeHash": tree_hash(fetched)}
        assert not (self.project / ".yup/tmp/acme_gain").exists()
        assert self.sync()["data"]["fetched"] == []

    def test_sync_fetches_a_repository_that_is_the_module(self):
        repository = self.make_package("acme_gain")
        commit = self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()

        package = self.package("acme_gain")
        assert (package["commit"], package["subdir"]) == (commit, ".")
        assert not (self.project / ".yup/packages/acme_gain/.git").exists()
        assert package["treeHash"] == tree_hash(repository)

    def test_sync_keeps_the_commit_of_a_branch_until_the_manifest_asks_for_another(self):
        repository = self.make_package("acme_gain")
        first = self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository}, branch: main }}\n")
        self.sync()

        self.make_package("acme_gain", version="1.3.0")
        second = self.commit(repository)
        assert not self.sync()["data"]["lockChanged"]
        assert (self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]) == (first, "refs/heads/main")

        # Nothing at all is not the branch that was asked for: the commit is looked up again
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()
        assert (self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]) == (second, "HEAD")

        self.make_package("acme_gain", version="1.4.0")
        self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository}, rev: {first} }}\n")
        assert self.sync()["data"]["fetched"] == ["acme_gain"]
        assert (self.package("acme_gain")["commit"], self.package("acme_gain")["version"]) == (first, "1.2.3")
        assert "ref" not in self.package("acme_gain")

    def test_sync_records_the_cmake_file_of_a_module(self):
        self.make_package("acme_gain")
        self.write("acme_gain/yup.yaml", MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac]\n  cmake: cmake/acme_gain.cmake\n  example: example"))
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")
        self.sync()

        assert self.package("acme_gain")["cmake"] == "cmake/acme_gain.cmake"

    def test_sync_locks_the_dependencies_of_a_group_too(self):
        self.make_package("acme_gain")
        self.make_package("acme_testing", name="acme_testing", dependencies="yup_core acme_gain")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n", extra="\ngroups:\n  test:\n    acme_testing: { path: ../acme_testing }\n    acme_gain: { path: ../acme_gain }\n")
        self.sync()

        lock = self.lock()
        assert lock["dependencies"] == ["acme_gain"]
        assert lock["groups"] == {"test": ["acme_testing", "acme_gain"]}
        assert [package["name"] for package in lock["packages"]] == ["acme_gain", "acme_testing"]
        assert self.package("acme_testing")["dependencies"] == ["acme_gain", "yup_core"]

    # ==== sync: the framework

    def test_sync_pins_the_newest_release_of_the_framework_in_a_range(self):
        repository, commits = self.make_releases()
        self.write_manifest(framework='version: "^9.0"')

        document = self.sync(env={"YUP_REPOSITORY": str(repository)})
        assert document["data"]["fetched"] == ["yup"]
        assert self.lock()["yup"] == {"source": "git", "version": "9.1.0", "git": str(repository), "commit": commits["9.1.0"]}
        assert (self.project / ".yup/yup/modules/yup_core/yup_core.h").exists()
        assert json.loads((self.project / ".yup/yup.json").read_text())["commit"] == commits["9.1.0"]

    def test_sync_keeps_the_locked_release_while_the_range_allows_it(self):
        repository, commits = self.make_releases()
        environment = {"YUP_REPOSITORY": str(repository)}

        self.write_manifest(framework='version: "=9.0.0"')
        self.sync(env=environment)
        assert self.lock()["yup"]["commit"] == commits["9.0.0"]

        self.write_manifest(framework='version: "^9.0"')
        self.sync(env=environment)
        assert self.lock()["yup"]["version"] == "9.0.0"

        self.write_manifest(framework='version: ">=10"')
        self.sync(env=environment)
        assert self.lock()["yup"] == {"source": "git", "version": "10.0.0", "git": str(repository), "commit": commits["10.0.0"]}

    def test_sync_tells_when_no_release_is_in_the_range(self):
        repository, _ = self.make_releases()
        self.write_manifest(framework='version: "^11"')

        document = self.sync(exit_code=4, env={"YUP_REPOSITORY": str(repository)})
        assert document["error"]["code"] == "resolution_failed"
        assert "^11" in document["error"]["message"]

    def test_sync_pins_a_branch_or_a_tag_of_a_fork_of_the_framework(self):
        repository, commits = self.make_releases()

        self.write_manifest(framework=f"git: {repository}\n  tag: v9.0.0")
        self.sync()
        assert self.lock()["yup"] == {"source": "git", "version": "9.0.0", "git": str(repository), "ref": "refs/tags/v9.0.0", "commit": commits["9.0.0"]}

        self.write_manifest(framework=f"git: {repository}")
        self.sync()
        assert self.lock()["yup"] == {"source": "git", "version": "10.0.0", "git": str(repository), "ref": "HEAD", "commit": commits["10.0.0"]}

    # ==== sync: what it refuses

    def test_sync_needs_a_project(self):
        document = self.run_json("sync", exit_code=3)
        assert document["error"]["code"] == "manifest_invalid"
        assert "no yup.yaml" in document["error"]["message"]

        self.write("project/yup.yaml", MODULE_MANIFEST)
        assert self.sync(exit_code=2)["error"]["code"] == "usage"

    def test_sync_tells_the_problems_of_the_manifest(self):
        self.write_manifest("  acme_gain: 1.2\n")

        document = self.sync(exit_code=3)
        assert document["error"]["code"] == "manifest_invalid"
        assert "dependencies.acme_gain is a number" in document["error"]["details"]["problems"][0]
        assert not (self.project / "yup.lock").exists()

    def test_sync_refuses_a_version_for_a_module_of_the_framework(self):
        self.write_manifest('  yup_gui: "^9.0"\n')
        document = self.sync(exit_code=3)
        assert "yup_gui is a module of the framework" in document["error"]["message"]

    def test_sync_needs_a_registry_for_what_is_not_of_the_framework(self):
        for dependency in ("  acme_gain:\n", '  acme_gain: "^1.0"\n'):
            self.write_manifest(dependency)
            document = self.sync(exit_code=4)
            assert document["error"]["message"] == f"acme_gain is neither a module of YUP 9.1.0 nor of the registry {self.root / 'empty-index'}"
            assert "--path" in document["error"]["hint"]

        document = self.sync(exit_code=10, env={"YUP_REGISTRY": str(self.root / "nowhere")})
        assert document["error"]["message"] == f"there is no index in {self.root / 'nowhere'}"

    def test_sync_needs_what_a_package_depends_on(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")
        assert "acme_core is neither a module of YUP 9.1.0 nor of the registry" in self.sync(exit_code=4)["error"]["message"]

        self.make_package("acme_core", name="acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()

    def test_sync_refuses_a_folder_that_is_not_the_module(self):
        self.make_package("gain")
        self.write_manifest("  acme_gain: { path: ../gain }\n")
        assert "has the name of the module" in self.sync(exit_code=3)["error"]["message"]

        self.write_manifest("  acme_gain: { path: ../nowhere/acme_gain }\n")
        assert self.sync(exit_code=10)["error"]["code"] == "not_found"

        self.write_manifest(framework="path: ../nowhere")
        assert "is not a checkout of YUP" in self.sync(exit_code=3)["error"]["message"]

    def test_sync_refuses_a_reference_a_repository_does_not_have(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)

        self.write_manifest(f"  acme_gain: {{ git: {repository}, tag: v9 }}\n")
        assert self.sync(exit_code=10)["error"]["code"] == "not_found"

        self.write_manifest(f"  acme_gain: {{ git: {repository}, rev: abc1234 }}\n")
        assert "full commit id" in self.sync(exit_code=3)["error"]["message"]

        self.write_manifest(f"  acme_gain: {{ git: {self.root / 'nowhere'} }}\n")
        assert self.sync(exit_code=5)["error"]["code"] == "network"

    def test_sync_locked_never_changes_the_lock(self):
        self.write_manifest()
        assert self.sync("--locked", exit_code=7)["error"]["code"] == "lock_stale"
        assert not (self.project / "yup.lock").exists()

        self.sync()
        assert not self.sync("--locked")["data"]["lockChanged"]

        self.write_manifest("  yup_gui:\n  yup_core:\n")
        written = (self.project / "yup.lock").read_bytes()
        assert self.sync("--locked", exit_code=7)["error"]["code"] == "lock_stale"
        assert (self.project / "yup.lock").read_bytes() == written

    def test_sync_dry_run_tells_without_writing(self):
        self.write_manifest()

        document = self.sync("--dry-run")
        assert document["data"]["lockChanged"]
        assert not (self.project / "yup.lock").exists()
        assert not (self.project / "cmake").exists()
        assert "Would lock YUP 9.1.0" in self.run_tool("-C", "project", "sync", "--dry-run").stdout

    def test_sync_offline_uses_what_is_fetched_and_fetches_nothing(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")

        assert self.sync("--offline", exit_code=5)["error"]["code"] == "network"

        self.sync()
        assert not self.sync("--offline")["data"]["lockChanged"]
        assert not self.sync(env={"YUP_OFFLINE": "1"})["data"]["lockChanged"]

    def test_sync_refuses_a_package_that_is_not_what_the_lock_pins(self):
        repository = self.make_package("acme_gain")
        self.commit(repository)
        self.write_manifest(f"  acme_gain: {{ git: {repository} }}\n")
        self.sync()

        self.write("project/.yup/packages/acme_gain/acme_gain.cpp", "// edited\n")
        document = self.sync(exit_code=6)
        assert document["error"]["code"] == "integrity"
        assert ".yup/packages/acme_gain" in document["error"]["hint"]

    # ==== list, tree, metadata, get

    def make_locked_project(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.make_package("acme_core", name="acme_core", version="0.9.0")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()

    def test_list_tells_the_framework_and_the_packages(self):
        self.make_locked_project()

        document = self.run_json("-C", "project", "list")
        assert document["data"]["framework"]["version"] == "9.1.0"
        assert [(package["name"], package["version"]) for package in document["data"]["packages"]] == [("acme_core", "0.9.0"), ("acme_gain", "1.2.3")]

        lines = self.run_tool("-C", "project", "list").stdout.splitlines()
        assert [line.split() for line in lines] == [["yup", "9.1.0", "path", "../framework"], ["acme_core", "0.9.0", "path", "../acme_core"], ["acme_gain", "1.2.3", "path", "../acme_gain"]]

    def test_tree_shows_what_depends_on_what(self):
        self.make_locked_project()

        text = self.run_tool("-C", "project", "tree").stdout
        assert text == (
            "Demo 0.3.0\n"
            "|-- yup_gui (YUP 9.1.0)\n"
            "|-- acme_gain 1.2.3\n"
            "|   |-- acme_core 0.9.0\n"
            "|   |   `-- yup_core (YUP 9.1.0)\n"
            "|   `-- yup_core (YUP 9.1.0)\n"
            "`-- acme_core 0.9.0\n"
            "    `-- yup_core (YUP 9.1.0)\n")

        tree = self.run_json("-C", "project", "tree")["data"]
        assert [node["name"] for node in tree["dependencies"]] == ["yup_gui", "acme_gain", "acme_core"]
        assert tree["dependencies"][0]["isFramework"]
        assert tree["dependencies"][1]["dependencies"][0]["dependencies"][0]["name"] == "yup_core"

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

        assert self.run_tool("-C", "project", "graph").stdout == dot

        graph = self.run_json("-C", "project", "graph")
        assert graph["warnings"] == []
        assert graph["data"]["dot"] == dot
        assert [(node["name"], node["kind"]) for node in graph["data"]["nodes"]] == (
                         [("Demo", "project"), ("yup_gui", "framework"), ("acme_gain", "package"), ("acme_core", "package"), ("acme_testing", "package"), ("yup_core", "framework"), ("zlib", "framework")])
        assert {"from": "Demo", "to": "acme_testing", "group": "test"} in graph["data"]["edges"]
        assert {"from": "yup_core", "to": "zlib"} in graph["data"]["edges"]
        assert len(graph["data"]["edges"]) == 9

        if shutil.which("dot"):
            assert subprocess.run(["dot", "-Tsvg", "-o", os.devnull], input=dot, text=True, capture_output=True).stderr == ""

    def test_graph_writes_a_file_and_stops_at_a_framework_that_is_not_fetched(self):
        self.make_locked_project()

        result = self.run_tool("-C", "project", "graph", "--output", "docs/modules.dot")
        assert result.stdout == f"Wrote the graph of 5 modules to {self.project / 'docs/modules.dot'}\n"
        assert (self.project / "docs/modules.dot").read_text() == self.run_tool("-C", "project", "graph").stdout

        shutil.rmtree(self.framework)
        graph = self.run_json("-C", "project", "graph")
        assert [warning["code"] for warning in graph["warnings"]] == ["framework_missing"]
        assert [node["name"] for node in graph["data"]["nodes"] if node["kind"] == "framework"] == ["yup_gui", "yup_core"]

        assert self.run_json("-C", "project", "graph", "--output", exit_code=2)["error"]["code"] == "usage"
        assert self.run_json("-C", "project", "graph", "extra", exit_code=2)["error"]["code"] == "usage"

    def test_list_tree_and_graph_need_a_lock(self):
        self.write_manifest()

        for command in ("list", "tree", "graph"):
            document = self.run_json("-C", "project", command, exit_code=3)
            assert "yup sync" in document["error"]["hint"]

    def test_metadata_tells_the_project_before_and_after_it_is_locked(self):
        self.make_package("acme_gain")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n")

        data = self.run_json("-C", "project", "metadata")["data"]
        assert Path(data["root"]) == self.project
        assert (data["isLocked"], data["isLockCurrent"]) == (False, False)
        assert data["project"] == {"name": "Demo", "version": "0.3.0"}
        assert data["plugin"]["formats"] == ["clap", "vst3"]
        assert "packages" not in data

        self.sync()
        data = self.run_json("-C", "project", "metadata")["data"]
        assert (data["isLocked"], data["isLockCurrent"]) == (True, True)
        assert data["framework"]["version"] == "9.1.0"
        assert [package["name"] for package in data["packages"]] == ["acme_gain"]

        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }\n")
        data = self.run_json("-C", "project", "metadata")["data"]
        assert (data["isLocked"], data["isLockCurrent"]) == (True, False)
        assert "run yup sync" in self.run_tool("-C", "project", "metadata").stdout

    def test_get_prints_a_value_of_the_manifest(self):
        self.write_manifest()

        for key, text, value in (("project.version", "0.3.0", "0.3.0"), ("plugin.formats", "clap vst3", ["clap", "vst3"]), ("yup.path", "../framework", "../framework"), ("manifest", "1", 1)):
            assert self.run_tool("-C", "project", "get", key).stdout == text + "\n"
            assert self.run_json("-C", "project", "get", key)["data"] == {"key": key, "value": value}

        assert self.run_json("-C", "project", "get", "project.licence", exit_code=10)["error"]["code"] == "not_found"
        assert self.run_json("-C", "project", "get", "project", exit_code=2)["error"]["code"] == "usage"
        assert self.run_json("-C", "project", "get", exit_code=2)["error"]["code"] == "usage"

    # ==== init

    def test_init_writes_a_manifest_and_locks_it(self):
        folder = self.root / "my-synth"
        folder.mkdir()

        result = self.run_tool("-C", "my-synth", "init", "--yup", "../framework")
        assert result.returncode == 0, result.stderr
        assert "Created yup.yaml for mysynth, with YUP 9.1.0" in result.stdout
        assert "yup_bootstrap_dependencies()" in result.stdout

        assert (folder / "yup.yaml").read_text() == (
            'manifest: 1\n\nproject:\n  name: mysynth\n  version: 0.1.0\n\nyup:\n  path: "../framework"\n\ndependencies:\n')
        assert json.loads((folder / "yup.lock").read_text())["yup"] == {"source": "path", "version": "9.1.0", "path": "../framework"}
        assert (folder / "cmake/yup_bootstrap.cmake").exists()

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
            assert result.returncode == 0, result.stdout
            assert json.loads(result.stdout)["data"]["framework"] == locked

            manifest = (self.root / folder / "yup.yaml").read_text()
            assert f"  name: {name}\n" in manifest
            assert f"  version: {version}\n" in manifest
            assert json.loads((self.root / folder / "yup.lock").read_text())["yup"]["commit"] == commits[locked]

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
            assert result.returncode == exit_code, f"{args}: {result.stdout}"
            assert list(folder.iterdir()) == [], args

        dry = self.run_json("-C", "empty", "init", "--yup", "../framework", "--dry-run")
        assert 'path: "../framework"' in dry["data"]["manifest"]
        assert list(folder.iterdir()) == []

    def test_init_refuses_a_folder_that_is_a_project(self):
        self.write_manifest()
        document = self.run_json("-C", "project", "init", "--yup", "../framework", exit_code=2)
        assert "already" in document["error"]["message"]

    # ==== add and remove

    def manifest(self):
        return (self.project / "yup.yaml").read_text()

    def add(self, *args, exit_code=0, folder="project"):
        return self.run_json("-C", folder, "add", *args, exit_code=exit_code)

    def test_add_writes_a_module_of_the_framework_as_its_name(self):
        self.write_manifest("")

        document = self.add("yup_gui", "yup_core")
        assert document["data"]["added"] == (
            [{"name": "yup_gui", "version": "9.1.0", "isFramework": True}, {"name": "yup_core", "version": "9.1.0", "isFramework": True}])
        assert self.manifest().endswith("dependencies:\n  yup_gui:\n  yup_core:\n")
        assert self.lock()["dependencies"] == ["yup_gui", "yup_core"]
        assert "Added yup_gui (YUP 9.1.0)" in self.run_tool("-C", "project", "add", "yup_gui").stdout

    def test_add_takes_a_module_from_a_folder(self):
        self.make_package("acme_gain")
        self.write_manifest()
        self.write("project/source/main.cpp", "int main() {}\n")

        document = self.add("acme_gain", "--path", "../../acme_gain", folder="project/source")
        assert document["data"]["added"] == [{"name": "acme_gain", "version": "1.2.3", "isFramework": False}]
        assert self.manifest().endswith('  yup_gui:\n  acme_gain: { path: "../acme_gain" }\n')
        assert self.package("acme_gain")["path"] == "../acme_gain"

    def test_add_takes_a_module_from_a_repository(self):
        repository = self.root / "modules"
        self.make_package("modules/acme_gain")
        commit = self.commit(repository)
        self.git(repository, "tag", "v1.2.3")
        self.write_manifest()

        document = self.add("acme_gain", "--git", str(repository), "--tag", "v1.2.3", "--subdir", "acme_gain")
        assert document["data"]["fetched"] == ["acme_gain"]
        quoted = str(repository).replace("\\", "\\\\")  # A path of Windows has its backslashes escaped between quotes
        assert self.manifest().endswith(f'  acme_gain: {{ git: "{quoted}", tag: v1.2.3, subdir: acme_gain }}\n'), self.manifest()
        assert (self.package("acme_gain")["commit"], self.package("acme_gain")["ref"]) == (commit, "refs/tags/v1.2.3")

    def test_add_keeps_the_comments_and_the_layout_of_the_manifest(self):
        self.make_package("acme_gain")
        manifest = (
            "# The demo\nmanifest: 1\n\nproject:\n    name: Demo      # as the product\n    version: 0.3.0\n\n"
            "yup:\n    path: ../framework\n\ndependencies:\n    # The interface\n    yup_gui:\n\n# The end\n"
        )
        self.write("project/yup.yaml", manifest)

        self.add("acme_gain", "--path", "../acme_gain")
        assert self.manifest() == manifest.replace("    yup_gui:\n", '    yup_gui:\n    acme_gain: { path: "../acme_gain" }\n')

    def test_add_replaces_a_dependency_that_is_there(self):
        self.make_package("acme_gain")
        self.make_package("other/acme_gain", version="2.0.0")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  yup_gui:\n")

        self.add("acme_gain", "--path", "../other/acme_gain")
        assert self.manifest().endswith('  acme_gain: { path: "../other/acme_gain" }\n  yup_gui:\n')
        assert self.package("acme_gain")["version"] == "2.0.0"

    def test_add_to_a_group(self):
        self.make_package("acme_testing", name="acme_testing")
        self.write_manifest()

        self.add("acme_testing", "--path", "../acme_testing", "--group", "test")
        assert self.manifest().endswith('  yup_gui:\n\ngroups:\n  test:\n    acme_testing: { path: "../acme_testing" }\n')
        assert self.lock()["groups"] == {"test": ["acme_testing"]}

        self.run_json("-C", "project", "remove", "acme_testing", "--group", "test")
        assert self.lock()["groups"] == {"test": []}

    def test_add_changes_nothing_when_the_project_cannot_be_locked(self):
        self.write_manifest()
        self.sync()
        manifest, lock = self.manifest(), (self.project / "yup.lock").read_bytes()

        for args, exit_code in ((["acme_gain@^1.0"], 4), (["acme_gain", "--path", "../nowhere/acme_gain"], 10), (["yup_gui@^9.0"], 3), (["acme-gain"], 3)):
            self.add(*args, exit_code=exit_code)
            assert (self.manifest(), (self.project / "yup.lock").read_bytes()) == (manifest, lock), args

        dry = self.add("yup_core", "--dry-run")
        assert "  yup_core:\n" in dry["data"]["manifest"]
        assert self.manifest() == manifest

    def test_add_tells_when_a_module_brings_cmake_code(self):
        self.make_package("acme_gain")
        self.write("acme_gain/yup.yaml", MODULE_MANIFEST.replace("platforms: [mac, windows, linux]", "platforms: [mac]\n  cmake: cmake/acme_gain.cmake\n  example: example"))
        self.write_manifest()

        document = self.add("acme_gain", "--path", "../acme_gain")
        assert [warning["code"] for warning in document["warnings"]] == ["cmake_support"]
        assert "cmake/acme_gain.cmake" in document["warnings"][0]["message"]

        result = self.run_tool("-C", "project", "add", "acme_gain", "--path", "../acme_gain")
        assert "warning: acme_gain brings CMake code" in result.stderr
        assert "Added acme_gain 1.2.3" in result.stdout

    def test_add_refuses_what_makes_no_sense(self):
        self.write_manifest()

        for args in ([], ["acme_gain", "--git", "url", "--path", "dir"], ["acme_gain", "--tag", "v1"], ["acme_gain", "acme_core", "--path", "dir"], ["acme_gain", "--git"], ["acme_gain@^1.0", "--path", "dir"], ["acme_gain", "--frobnicate"]):
            assert self.add(*args, exit_code=2)["error"]["code"] == "usage", args

    def test_remove_takes_a_dependency_out_of_the_manifest_and_the_lock(self):
        self.make_package("acme_gain")
        self.write_manifest("  yup_gui:\n  acme_gain: { path: ../acme_gain }  # the gain\n  yup_core:\n")
        self.sync()

        document = self.run_json("-C", "project", "remove", "acme_gain", "yup_core")
        assert document["data"]["removed"] == ["acme_gain", "yup_core"]
        assert self.manifest().endswith("dependencies:\n  yup_gui:\n")
        assert (self.lock()["dependencies"], self.lock()["packages"]) == (["yup_gui"], [])
        assert "Removed yup_gui" in self.run_tool("-C", "project", "remove", "yup_gui").stdout

    def test_remove_changes_nothing_when_it_cannot(self):
        self.make_package("acme_gain", dependencies="yup_core acme_core")
        self.make_package("acme_core", name="acme_core")
        self.write_manifest("  acme_gain: { path: ../acme_gain }\n  acme_core: { path: ../acme_core }\n")
        self.sync()
        manifest = self.manifest()

        assert self.run_json("-C", "project", "remove", "yup_gui", exit_code=10)["error"]["code"] == "not_found"
        assert "acme_core is neither a module of YUP" in self.run_json("-C", "project", "remove", "acme_core", exit_code=4)["error"]["message"]
        assert self.run_json("-C", "project", "remove", exit_code=2)["error"]["code"] == "usage"
        assert self.manifest() == manifest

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
            assert line in manifest

        lock = self.lock()
        assert lock["project"] == {"name": "Demo", "version": "0.4.0", "company": "42"}
        assert lock["plugin"] == {"code": "Demo", "formats": ["clap", "vst3", "au"], "isSynth": True}
        assert lock["custom"] == {"voices": 16, "greeting": "hello world"}
        assert self.run_tool("-C", "project", "get", "custom.greeting").stdout == "hello world\n"
        assert "Set project.version to" in self.run_tool("-C", "project", "set", "project.version", "0.5.0").stdout

    def test_set_moves_the_framework(self):
        repository, commits = self.make_releases()
        self.write_manifest(framework=f"git: {repository}\n  tag: v9.0.0")
        self.sync()

        self.set("yup.tag", "v9.1.0")
        assert (self.lock()["yup"]["version"], self.lock()["yup"]["commit"]) == ("9.1.0", commits["9.1.0"])

    def test_set_changes_nothing_when_the_value_is_refused(self):
        self.write_manifest()
        self.sync()
        manifest = self.manifest()

        assert "project.name" in self.set("project.name", "My Demo", exit_code=3)["error"]["details"]["problems"][0]
        assert "project.version" in self.set("project.version", "1.0", exit_code=3)["error"]["details"]["problems"][0]

        for args in (["dependencies.yup_core", "x"], ["project", "x"], ["custom.a.b", "x"], ["project.version"], []):
            assert self.set(*args, exit_code=2)["error"]["code"] == "usage", args

        assert self.set("project.version", "9.9.9", "--dry-run")["data"] == {"key": "project.version", "yaml": '"9.9.9"'}
        assert self.manifest() == manifest

    # ==== update

    def test_update_moves_a_branch_to_its_newest_commit(self):
        repository = self.make_package("acme_gain")
        first = self.commit(repository)
        self.write_manifest(f"  yup_gui:\n  acme_gain: {{ git: {repository}, branch: main }}\n")
        self.sync()

        assert self.run_json("-C", "project", "update")["data"]["updated"] == []
        assert "Everything is as new as the manifest allows" in self.run_tool("-C", "project", "update").stdout

        self.make_package("acme_gain", version="1.3.0")
        second = self.commit(repository)

        dry = self.run_json("-C", "project", "update", "--dry-run")
        assert dry["data"]["updated"] == [{"name": "acme_gain", "from": "1.2.3", "to": "1.3.0", "commit": second}]
        assert self.package("acme_gain")["commit"] == first

        assert self.run_json("-C", "project", "update", "yup")["data"]["updated"] == []
        assert self.package("acme_gain")["commit"] == first

        result = self.run_tool("-C", "project", "update", "acme_gain")
        assert result.stdout == f"Updated acme_gain 1.2.3 ({first[:7]}) to 1.3.0 ({second[:7]})\n"
        assert (self.package("acme_gain")["commit"], self.package("acme_gain")["version"]) == (second, "1.3.0")

    def test_update_moves_the_framework_to_the_newest_release_of_its_range(self):
        repository, commits = self.make_releases()
        environment = {"YUP_REPOSITORY": str(repository)}

        self.write_manifest(framework='version: "=9.0.0"')
        self.sync(env=environment)
        self.write_manifest(framework='version: "^9.0"')
        self.sync(env=environment)
        assert self.lock()["yup"]["version"] == "9.0.0"

        result = self.run_tool("-C", "project", "update", "yup", "--json", env=environment)
        assert result.returncode == 0, result.stdout
        assert json.loads(result.stdout)["data"]["updated"] == [{"name": "yup", "from": "9.0.0", "to": "9.1.0", "commit": commits["9.1.0"]}]
        assert self.lock()["yup"]["commit"] == commits["9.1.0"]

    def test_update_refuses_what_is_not_a_dependency(self):
        self.write_manifest()
        assert self.run_json("-C", "project", "update", "acme_gain", exit_code=10)["error"]["code"] == "not_found"


class TestNew(ProjectWorkspace):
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
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def files(self, folder):
        return sorted(file.relative_to(folder).as_posix() for file in folder.rglob("*") if file.is_file() and ".git/" not in file.as_posix() and ".yup/" not in file.as_posix())

    def test_new_creates_a_project_from_a_template_that_is_a_folder(self):
        self.make_template()

        document = self.new("Demo", "--template", "template", "--company", "My Company", "--bundle-id", "com.mycompany.demo", "--description", "A demo: with a colon")
        assert document["command"] == "new"
        assert document["data"] == {"root": str(self.root / "Demo"), "name": "Demo", "template": str(self.root / "template"), "variant": "app-plugin", "files": 9}

        demo = self.root / "Demo"
        assert self.files(demo) == [".github/workflows/build.yml", "AGENTS.md", "CMakeLists.txt", "assets/logo.bin", "cmake/yup_bootstrap.cmake", "notes/readme.txt",
                                            "scripts/build.sh", "source/app/main.cpp", "source/plugin/plugin.cpp", "yup.lock", "yup.yaml"]

        manifest = (demo / "yup.yaml").read_text(encoding="utf-8")
        assert '# What the project is\nproject:\n  name: Demo\n  version: 0.1.0\n  company: "My Company"\n' in manifest
        assert "bundleId: com.mycompany.demo\n" in manifest

        # What the template makes from those values, in its order
        assert 'app:\n  name: "Demo Application"\n' in manifest
        assert 'plugin:\n  code: Tmpl\n  name: "Demo Plugin"\n  label: "Demo Plugin by My Company"\n' in manifest
        assert "missing" not in manifest
        assert 'description: "A demo: with a colon"\n' in manifest

        lock = json.loads((demo / "yup.lock").read_text(encoding="utf-8"))
        assert [error.message for error in LOCK_SCHEMA.iter_errors(lock)] == []
        assert (lock["project"]["name"], lock["project"]["version"], lock["yup"]["version"]) == ("Demo", "0.1.0", "9.1.0")
        assert (demo / ".git").is_dir()

    def test_new_replaces_the_names_of_the_template_in_text_and_nowhere_else(self):
        self.make_template()
        self.new("Demo", "--template", "template")

        demo = self.root / "Demo"
        assert (demo / "CMakeLists.txt").read_text() == "project (Demo) # by Template Company, TemplateUnknown\n"
        assert (demo / "source/app/main.cpp").read_text() == "// Demo\n"
        assert (demo / ".github/workflows/build.yml").read_text() == "name: Demo\n"
        assert (demo / "assets/logo.bin").read_bytes() == b"YupTemplate\x00\xff\xfe"
        assert (demo / "scripts/build.sh").read_text() == "#!/bin/sh\necho Demo\n"

        if os.name != "nt":
            assert os.access(demo / "scripts/build.sh", os.X_OK)

    def test_new_takes_a_variant_without_what_it_leaves_out(self):
        self.make_template()
        self.write("template/yup.yaml", self.MANIFEST.replace("path: ../framework", f"path: {self.framework.as_posix()}"))

        document = self.new("Demo", "--template", "template", "--variant", "app", "--dir", "somewhere/else")
        assert (document["data"]["variant"], document["data"]["root"]) == ("app", str(self.root / "somewhere/else"))

        demo = self.root / "somewhere/else"
        assert self.files(demo) == [".github/workflows/build.yml", "AGENTS.md", "CMakeLists.txt", "assets/logo.bin", "cmake/yup_bootstrap.cmake",
                                            "scripts/build.sh", "source/app/main.cpp", "yup.lock", "yup.yaml"]
        assert "plugin" not in (demo / "yup.yaml").read_text()
        assert 'app:\n  name: "Demo Application"\n' in (demo / "yup.yaml").read_text()
        assert "plugin" not in json.loads((demo / "yup.lock").read_text())

    def test_new_tells_agents_how_to_work_on_the_project_unless_the_template_does(self):
        self.make_template()
        self.new("Demo", "--template", "template", "--no-sync")

        agents = (self.root / "Demo/AGENTS.md").read_text(encoding="utf-8")
        assert agents.startswith("# AGENTS.md\n\nDemo is a YUP project")
        assert "\r" not in agents

        # Every command it names is one the tool has
        commands = {command["name"] for command in self.run_json("help")["data"]["commands"]}
        named = set(re.findall(r"`yup ([a-z]+)", agents))
        assert len(named) > 8
        assert named - commands == set()

        self.write("template/AGENTS.md", "Rules of YupTemplate\n")
        document = self.new("Other", "--template", "template", "--no-sync")
        assert document["data"]["files"] == 9
        assert (self.root / "Other/AGENTS.md").read_text() == "Rules of Other\n"

    def test_new_without_git_nor_sync_only_copies(self):
        self.make_template()
        self.new("Demo", "--template", "template", "--no-git", "--no-sync")

        demo = self.root / "Demo"
        assert not (demo / ".git").exists()
        assert not (demo / "yup.lock").exists()
        assert not (demo / ".yup").exists()
        assert "name: Demo\n" in (demo / "yup.yaml").read_text()

    def test_new_pins_the_framework_it_is_given(self):
        repository, commits = self.make_releases()
        self.make_template()

        self.new("Ranged", "--template", "template", "--yup", "^9.0", env={"YUP_REPOSITORY": str(repository)})
        assert 'yup:\n  version: "^9.0"\n\n' in (self.root / "Ranged/yup.yaml").read_text()
        assert json.loads((self.root / "Ranged/yup.lock").read_text())["yup"]["commit"] == commits["9.1.0"]

        self.make_framework("other", "9.4.0")
        self.new("Local", "--template", "template", "--yup", "other", "--dir", "nested/local")
        assert 'yup:\n  path: "../../other"\n\n' in (self.root / "nested/local/yup.yaml").read_text()
        assert json.loads((self.root / "nested/local/yup.lock").read_text())["yup"]["version"] == "9.4.0"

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
        assert (document["data"]["template"], document["data"]["variant"]) == (templates.as_uri(), "app")
        assert (self.root / "Nine/only-for-9.txt").exists()
        assert not (self.root / "Nine/source/plugin").exists()

        # The default branch otherwise
        self.new("Default", env=environment)
        assert not (self.root / "Default/only-for-9.txt").exists()
        assert (self.root / "Default/source/plugin/plugin.cpp").exists()

        # A repository and a reference that are given
        self.new("Given", "--template", templates.as_uri() + "#yup-9", "--variant", "app")
        assert (self.root / "Given/only-for-9.txt").exists()
        self.new("Tagged", "--template", templates.as_uri() + "#first")
        assert not (self.root / "Tagged/only-for-9.txt").exists()

        document = self.new("Missing", "--template", templates.as_uri() + "#nowhere", exit_code=10)
        assert document["error"]["code"] == "not_found"
        assert self.new("Offline", "--offline", env=environment, exit_code=5)["error"]["code"] == "network"

    def test_new_dry_run_tells_without_writing(self):
        self.make_template()

        document = self.new("Demo", "--template", "template", "--dry-run")
        assert (document["data"]["variant"], document["data"]["files"]) == ("app-plugin", 9)
        assert not (self.root / "Demo").exists()

    def test_new_leaves_nothing_when_the_project_cannot_be_locked(self):
        self.make_template(manifest=self.MANIFEST + "  yup_missing:\n")

        document = self.new("Demo", "--template", "template", exit_code=4)
        assert document["error"]["code"] == "resolution_failed"
        assert not (self.root / "Demo").exists()

    def test_new_refuses_a_template_that_is_not_one(self):
        self.make_template()
        assert self.new("Demo", "--template", "template", "--variant", "console", exit_code=10)["error"]["hint"] == "it has app-plugin, app"

        (self.root / "template/template.yaml").unlink()
        assert self.new("Demo", "--template", "template", exit_code=10)["error"]["code"] == "not_found"

        self.write("template/template.yaml", "template: 2\nvariants:\n  app:\n    summary: An application\n")
        assert self.new("Demo", "--template", "template", exit_code=3)["error"]["code"] == "manifest_invalid"

        self.write("template/template.yaml", "template: 1\nvariants:\n  app:\n    summary: An application\n    root: ../framework\n")
        assert self.new("Demo", "--template", "template", exit_code=3)["error"]["code"] == "manifest_invalid"

        self.write("template/template.yaml", self.TEMPLATE)
        self.write("template/yup.yaml", self.MANIFEST.replace("version: 3.4.5", "version: 3.4.5\n  unknown: 1"))
        assert "unknown" in " ".join(self.new("Demo", "--template", "template", exit_code=3)["error"]["details"]["problems"])
        assert not (self.root / "Demo").exists()

    def test_new_refuses_what_makes_no_sense(self):
        self.make_template()
        self.write("taken/file.txt", "here\n")

        for arguments in ([], ["One", "Two"], ["taken", "--template", "template"], ["Demo", "--template"], ["Demo", "--template", "template", "--yup", "not a range"],
                          ["Demo", "--template", "app", "--variant", "plugin"]):
            assert self.new(*arguments, exit_code=2)["error"]["code"] == "usage", arguments

        assert self.files(self.root / "taken") == ["file.txt"]
        assert not (self.root / "Demo").exists()


class RegistryWorkspace(ProjectWorkspace):
    """A registry with a vendor, a module in a repository of its author and a module hosted in the registry.

    Sources are local repositories that git reaches through https://git.example/, and the releases of
    the framework are the ones of a local repository: nothing uses the network.
    """

    @pytest.fixture(autouse=True)
    def registry_workspace(self, project_workspace):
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
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def problems(self, *args):
        document = self.validate(*args, exit_code=12)
        assert document["error"]["code"] == "validation_failed"
        return document["error"]["details"]["problems"]


class TestRegistry(RegistryWorkspace):
    # ==== registry validate: the whole registry

    def test_validate_accepts_a_registry_and_checks_every_source(self):
        document = self.validate()
        assert document["command"] == "registry validate"
        assert document["warnings"] == []
        assert document["data"] == {"root": str(self.market), "vendors": 1, "modules": 2, "versions": 2, "verified": ["acme_core 0.9.0", "acme_gain 1.2.3"]}

        result = self.run_tool("-C", "market", "registry", "validate", env=self.environment)
        assert result.stdout == "The registry is valid: 1 vendor, 2 modules, 2 versions\nChecked the sources of acme_core 0.9.0, acme_gain 1.2.3\n"

    def test_validate_takes_a_module_that_has_the_name_of_its_vendor(self):
        self.write("market/registry/modules/acme/module.yaml", "name: acme\nsummary: Everything of Acme\ncategories: [utilities]\n")
        self.write_module("market/hosted/acme", "acme", "1.0.0")
        self.write_version("acme", "1.0.0", None, tree_hash(self.market / "hosted/acme"))
        self.commit(self.market, "a module named as its vendor")

        document = self.validate()
        assert (document["data"]["vendors"], document["data"]["modules"]) == (1, 3)
        assert "acme 1.0.0" in document["data"]["verified"]

        # The vendor of a module is what comes before its first underscore, or all of its name
        self.write("market/registry/modules/other/module.yaml", "name: other\nsummary: Of nobody\ncategories: [utilities]\n")
        assert any("there is no vendor other" in problem for problem in self.problems("--offline"))

    def test_validate_offline_checks_the_files_and_tells_what_it_left_out(self):
        document = self.validate("--offline", env={"YUP_REPOSITORY": "nowhere"})
        assert document["data"]["verified"] == []
        assert [warning["code"] for warning in document["warnings"]] == ["not_fetched"]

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
        assert sorted(problems) == [where + "cover: images/cover.jpg is over 512 KB",
                                            where + "icon: images/icon.png must be a square PNG of 256 pixels or more",
                                            where + "screenshots must be a .png or a .jpg file of images/",
                                            where + "screenshots: images/one.png does not exist"]

        (images / "icon.png").write_bytes(png(256))
        (images / "cover.jpg").write_bytes(bytes(1024))
        self.write("market/registry/modules/acme_gain/module.yaml", module.replace("  screenshots: [images/one.png, images/two.gif]\n", ""))
        self.validate("--offline")

    def test_validate_compares_the_sources_with_their_entries(self):
        version = "registry/modules/acme_gain/versions/"

        # What the entry says and the source does not
        self.write_version("acme_gain", "1.2.4", self.gain_commit, "sha256-" + "0" * 64, license="MIT", dependencies="  yup_core:\n  yup_gui:\n")
        problems = self.problems()
        assert sorted(problems) == [version + "1.2.4.yaml: the source depends on acme_core, yup_core",
                                            version + "1.2.4.yaml: the source has the license ISC",
                                            version + "1.2.4.yaml: the source has the tree hash " + self.gain_hash,
                                            version + "1.2.4.yaml: the source is the version 1.2.3"]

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
        assert self.validate()["data"]["verified"] == ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"]

        self.commit(self.market, "acme_core 0.9.1")
        assert self.validate()["data"]["verified"] == ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"]

        self.write("market/hosted/acme_core/extra.h", "struct Changed {};\n")
        self.commit(self.market, "a change without a version")
        assert self.validate()["data"]["verified"] == ["acme_core 0.9.1", "acme_core 0.9.0", "acme_gain 1.2.3"]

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
            assert document["data"]["verified"] == ["acme_gain 1.3.0"]
            assert document["data"]["builds"] == [{"module": "acme_gain", "version": "1.3.0", "platforms": ["mac", "windows", "linux"], "yup": ["9.0.0", "10.0.0"],
                                                           "source": {"git": "https://git.example/acme_gain.git", "commit": commit, "subdir": "."},
                                                           "previous": {"version": "1.2.3", "git": "https://git.example/acme_gain.git", "commit": self.gain_commit}}]
            assert document["data"]["change"] == {"base": self.git(self.market, "rev-parse", "main"), "vendors": ["acme"], "newVendors": [], "newModules": [],
                                                           "newVersions": [{"module": "acme_gain", "version": "1.3.0"}], "yanked": [], "outside": [],
                                                           "needsMaintainer": True, "reasons": ["a new version: acme_gain 1.3.0"]}
            self.commit(self.market, "acme_gain 1.3.0") if author == "octocat" else None

        document = self.validate("--base", "main", "--author", "stranger")
        assert document["data"]["change"]["reasons"] == ["a new version: acme_gain 1.3.0", "stranger is neither an owner of the vendor nor a maintainer of every module that changes"]

        text = self.run_tool("registry", "validate", "market", "--base", "main", "--author", "octocat", env=self.environment).stdout
        assert text.endswith("Checked the sources of acme_gain 1.3.0\nThe change needs the approval of a maintainer, who looks at:\n  a new version: acme_gain 1.3.0\n"), text

    def test_validate_never_lets_a_published_version_change(self):
        self.branch()
        path = self.market / "registry/modules/acme_gain/versions/1.2.3.yaml"
        published = path.read_text()

        path.write_text(published + "yanked: It crashes\n")
        document = self.validate("--base", "main", "--author", "mona")
        assert document["data"]["change"]["yanked"] == [{"module": "acme_gain", "version": "1.2.3"}]
        assert (document["data"]["verified"], document["data"]["change"]["reasons"]) == ([], ["whether acme_gain 1.2.3 is yanked changes"])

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
        assert (change["newModules"], change["outside"], change["needsMaintainer"]) == (["acme_delay"], [".github/workflows/build.yml"], True)
        assert document["data"]["builds"] == [{"module": "acme_delay", "version": "1.0.0", "platforms": ["mac", "windows", "linux"], "yup": ["9.0.0", "10.0.0"], "hosted": True}]
        assert change["reasons"] == ["the owners of acme change",
                                             "a new module: acme_delay",
                                             "a new version: acme_delay 1.0.0",
                                             "the first version of acme_delay with CMake code",
                                             "changes outside registry/ and hosted/: .github/workflows/build.yml",
                                             "stranger is neither an owner of the vendor nor a maintainer of every module that changes"]

    def test_validate_keeps_a_change_inside_one_vendor(self):
        self.branch()
        self.write("market/registry/vendors/other.yaml", "name: Other\nowners: [stranger]\n")
        self.write("market/registry/modules/acme_gain/README.md", "# Taken over\n")

        problems = self.problems("--base", "main", "--author", "stranger", "--offline")
        assert problems == ["the change touches the entries of more than one vendor: acme, other"]

        self.git(self.market, "checkout", "--quiet", "--", "registry/modules/acme_gain/README.md")
        change = self.validate("--base", "main", "--author", "stranger", "--offline")["data"]["change"]
        assert (change["newVendors"], change["reasons"][0]) == (["other"], "a new vendor: other")

    def test_validate_refuses_what_makes_no_sense(self):
        assert self.validate("--author", "octocat", exit_code=2)["error"]["code"] == "usage"
        assert self.validate("--base", exit_code=2)["error"]["code"] == "usage"
        assert self.validate("--base", "nowhere", exit_code=10)["error"]["code"] == "not_found"
        assert self.run_json("registry", "validate", "missing", exit_code=10)["error"]["code"] == "not_found"
        self.assert_problem(self.run_json("registry", "validate", "framework", exit_code=12)["error"]["details"]["problems"], "is not a registry")

    # ==== registry builds and registry record

    def registry(self, *args, exit_code=0):
        result = self.run_tool("registry", *args, "--json", env=self.environment)
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def test_builds_lists_what_the_newest_versions_have_no_result_for(self):
        # A version that is newer but yanked, or a pre-release, is not the one that is built
        self.write_version("acme_core", "1.0.0", None, tree_hash(self.market / "hosted/acme_core"), extra="yanked: It crashes\n")
        self.write_version("acme_core", "1.1.0-beta.1", None, tree_hash(self.market / "hosted/acme_core"))

        # Each platform, with the oldest and the newest release of the framework that is supported
        every = [{"module": module, "version": version, "platform": platform, "yup": framework}
                 for module, version in (("acme_core", "0.9.0"), ("acme_gain", "1.2.3")) for platform in ("mac", "windows", "linux") for framework in ("9.0.0", "10.0.0")]
        assert self.registry("builds", "market")["data"] == {"builds": every, "recorded": 0}

        text = self.run_tool("registry", "builds", "market", env=self.environment).stdout
        assert text.startswith("12 builds to run:\n  acme_core 0.9.0 on mac with YUP 9.0.0\n")

        # A result, whatever it tells, is a build that is not run again
        record = ["record", "market", "--module", "acme_gain", "--module-version", "1.2.3", "--date", "2026-12-15"]
        recorded = self.registry(*record, "--platform", "linux", "--yup", "10.0.0", "--result", "failed", "--run", "https://ci.example/runs/7")
        file = self.market / "builds/acme_gain/1.2.3.json"
        assert recorded["data"] == {"file": str(file), "result": {"platform": "linux", "yup": "10.0.0", "ok": False, "date": "2026-12-15", "run": "https://ci.example/runs/7"}}

        self.registry(*record, "--platform", "mac", "--yup", "9.0.0", "--result", "ok")
        assert self.registry("builds", "market")["data"] == {"builds": [build for build in every if build not in (every[6], every[11])], "recorded": 2}
        assert self.registry("builds", "market", "--all")["data"]["builds"] == every
        assert self.registry("builds", "market", "--builds", "elsewhere")["data"]["recorded"] == 0

        # A result takes the place of the one of the same platform and release, and the file keeps one order
        self.registry(*record, "--platform", "linux", "--yup", "10.0.0", "--result", "ok")
        document = json.loads(file.read_text())
        assert [error.message for error in load_schema("registry-build-v1").iter_errors(document)] == []
        assert document == {"module": "acme_gain", "version": "1.2.3", "results": [{"platform": "mac", "yup": "9.0.0", "ok": True, "date": "2026-12-15"},
                                                                                   {"platform": "linux", "yup": "10.0.0", "ok": True, "date": "2026-12-15"}]}

        # The index tells the platforms that built
        self.commit(self.market, "results")
        self.run_tool("registry", "build-index", "market", "--output", "site/index/v1", "--repository", "https://git.example/market", env=self.environment)
        assert json.loads((self.root / "site/index/v1/modules/acme_gain.json").read_text())["versions"][0]["platforms"]["verified"] == {"mac": ["9.0.0"], "linux": ["10.0.0"]}

        # Today is the date of a result that is given none
        today = self.registry("record", "market", "--builds", "elsewhere", "--module", "acme_core", "--module-version", "0.9.0", "--platform", "mac", "--yup", "9.1.0", "--result", "ok")
        assert re.fullmatch(r"\d{4}-\d{2}-\d{2}", today["data"]["result"]["date"])
        assert (self.root / "elsewhere/acme_core/0.9.0.json").is_file()

    def test_record_refuses_what_the_registry_does_not_ask_to_build(self):
        record = ["record", "market", "--module", "acme_gain", "--module-version", "1.2.3", "--platform", "linux", "--yup", "10.0.0", "--result", "ok"]

        def refused(option, value, exit_code=2):
            changed = list(record)
            changed[changed.index(option) + 1] = value
            return self.registry(*changed, exit_code=exit_code)["error"]

        assert refused("--module", "acme_other", exit_code=10)["message"] == "the registry has no acme_other 1.2.3"
        assert refused("--module-version", "9.9.9", exit_code=10)["code"] == "not_found"
        assert refused("--platform", "wasm")["hint"] == "its platforms are mac, windows, linux"
        assert refused("--yup", "8.0.0")["message"] == "acme_gain 1.2.3 does not support YUP 8.0.0"
        assert refused("--yup", "newest")["code"] == "usage"
        assert refused("--result", "maybe")["message"] == "--result takes ok or failed"
        assert self.registry(*record, "--run", "ci.example/7", exit_code=2)["error"]["code"] == "usage"
        assert self.registry(*record, "--date", "today", exit_code=2)["error"]["code"] == "usage"
        assert self.registry(*record[:-2], exit_code=2)["error"]["hint"] == "run 'yup help registry record'"
        assert not (self.market / "builds").exists()

        assert self.registry("builds", "market", "--offline", exit_code=5)["error"]["code"] == "network"
        self.write("market/registry/vendors/acme.yaml", "name: Acme Audio\n")
        assert self.registry("builds", "market", exit_code=12)["error"]["code"] == "validation_failed"


class TestIndex(RegistryWorkspace):
    SCHEMAS = {name: load_schema(f"index-{name}-v1") for name in ("config", "modules", "module", "yup")}

    def build_index(self, *args, exit_code=0, repository=("--repository", "https://git.example/market.git")):
        result = self.run_tool("registry", "build-index", "market", "--output", "site/index/v1", "--json", *repository, *args, env=self.environment)
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def read(self, path, schema):
        document = json.loads((self.root / "site/index/v1" / path).read_text(encoding="utf-8"))
        assert [error.message for error in self.SCHEMAS[schema].iter_errors(document)] == [], path
        return document

    def test_build_index_writes_what_the_tool_and_the_website_read(self):
        added = self.git(self.market, "rev-parse", "HEAD")
        today = self.git(self.market, "log", "-1", "--format=%cs")

        document = self.build_index("--website", "https://market.example/")
        assert document["data"] == {"output": str(self.root / "site/index/v1"), "modules": 2, "versions": 2, "releases": 3}

        config = self.read("config.json", "config")
        assert {key: config[key] for key in ("index", "name", "repository", "website")} == (
                         {"index": 1, "name": "market", "repository": "https://git.example/market.git", "website": "https://market.example/"})

        modules = self.read("modules.json", "modules")["modules"]
        assert modules[1] == {"name": "acme_gain", "vendor": "acme", "summary": "A gain stage", "categories": ["dsp"], "keywords": ["gain"], "latest": "1.2.3",
                                      "yup": ">=9.0", "platforms": ["mac", "windows", "linux"], "license": "ISC", "updated": today}
        assert [module["name"] for module in modules] == ["acme_core", "acme_gain"]

        gain = self.read("modules/acme_gain.json", "module")
        assert gain["vendor"] == {"id": "acme", "name": "Acme Audio", "url": "https://acme.example"}
        assert (gain["latest"], gain["links"], gain["maintainers"], gain["readme"]) == ("1.2.3", {"repository": "https://git.example/acme_gain"}, ["octocat", "mona"], "assets/acme_gain/README.md")
        assert gain["versions"] == [{"version": "1.2.3", "published": today,
                                             "source": {"git": "https://git.example/acme_gain.git", "commit": self.gain_commit, "subdir": "."},
                                             "treeHash": self.gain_hash, "license": "ISC", "yup": ">=9.0", "dependencies": {"yup_core": None, "acme_core": "^0.9"},
                                             "platforms": {"declared": ["mac", "windows", "linux"], "verified": {}}}]
        assert (self.root / "site/index/v1/assets/acme_gain/README.md").read_text() == "# Acme gain\n"

        # Hosted sources are a folder of the registry, at the commit that published the version
        core = self.read("modules/acme_core.json", "module")
        assert core["versions"][0]["source"] == {"git": "https://git.example/market.git", "commit": added, "subdir": "hosted/acme_core"}

        framework = self.read("yup.json", "yup")
        assert framework["repository"] == str(self.releases)
        assert [(release["version"], release["tag"], release["commit"]) for release in framework["releases"]] == (
                         [(version, f"v{version}", self.release_commits[version]) for version in ("10.0.0", "9.1.0", "9.0.0")])
        assert framework["releases"][0]["modules"] == ["yup_core", "yup_gui", "zlib"]

        text = self.run_tool("registry", "build-index", "market", "--output", "site/index/v1", "--repository", "https://git.example/market.git", env=self.environment).stdout
        assert text == f"Wrote the index of 2 modules and 2 versions to {self.root / 'site/index/v1'}\n"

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
        assert modules["acme_gain"]["icon"] == "assets/acme_gain/icon.png"
        assert "icon" not in modules["acme_core"]
        assert self.read("modules/acme_gain.json", "module")["images"] == {"icon": "assets/acme_gain/icon.png", "cover": "assets/acme_gain/cover.jpg"}
        assert (self.root / "site/index/v1/assets/acme_gain/icon.png").read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"
        assert (self.root / "site/index/v1/assets/acme_gain/cover.jpg").exists()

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

        assert self.build_index()["data"]["versions"] == 4

        modules = self.read("modules.json", "modules")["modules"]
        assert [(module["name"], module["latest"]) for module in modules] == [("acme_core", "0.9.0")]

        core = self.read("modules/acme_core.json", "module")
        assert [(version["version"], version["source"]["commit"], version.get("yanked")) for version in core["versions"]] == (
                         [("1.1.0-beta.1", second, None), ("1.0.0", second, "It crashes"), ("0.9.0", published, None)])
        assert core["versions"][2]["platforms"]["verified"] == {"mac": ["9.1.0"], "linux": ["9.1.0", "10.0.0"]}

        gain = self.read("modules/acme_gain.json", "module")
        assert (gain.get("latest"), gain["deprecated"], gain["versions"][0]["yanked"]) == (None, "Use acme_core", "Use acme_core")
        assert not (self.root / "site/index/v1/modules/acme_stale.json").exists()

    def test_build_index_is_built_from_a_registry_that_is_valid_and_committed(self):
        commit, tree = self.make_source("acme_gain", "1.3.0", "yup_core acme_core")
        self.write_version("acme_gain", "1.3.0", commit, tree, dependencies="  yup_core:\n  acme_core: ^0.9\n")

        problems = self.build_index(exit_code=12)["error"]["details"]["problems"]
        assert problems == ["registry/modules/acme_gain/versions/1.3.0.yaml: the version is not committed, and the index is built from the history of the registry"]

        self.write("market/registry/modules/acme_gain/module.yaml", "name: acme_gain\n")
        self.assert_problem(self.build_index(exit_code=12)["error"]["details"]["problems"], "registry/modules/acme_gain/module.yaml: summary is missing")
        assert not (self.root / "site").exists()

    def test_build_index_refuses_what_makes_no_sense(self):
        assert self.build_index(repository=(), exit_code=2)["error"]["hint"] == "--repository <url> tells where the registry is cloned from"

        # The remote of the registry is where it is cloned from, as anyone can fetch it
        self.git(self.market, "remote", "add", "origin", "git@git.example:acme/market.git")
        self.build_index(repository=())
        assert self.read("config.json", "config")["repository"] == "https://git.example/acme/market.git"
        assert self.read("modules/acme_core.json", "module")["versions"][0]["source"]["git"] == "https://git.example/acme/market.git"
        shutil.rmtree(self.root / "site")
        assert self.build_index("--offline", exit_code=5)["error"]["code"] == "network"
        assert self.run_json("registry", "build-index", "market", exit_code=2)["error"]["code"] == "usage"

        self.write("site/index/v1/notes.txt", "mine\n")
        assert "is not empty and is not an index" in self.build_index(exit_code=2)["error"]["message"]
        assert (self.root / "site/index/v1/notes.txt").read_text() == "mine\n"


class TestResolver(RegistryWorkspace):
    """Projects that take their modules from the index of a registry.

    The registry has acme_core 0.9.0 and 1.0.0, and acme_gain 1.2.3 (needs acme_core ^0.9), 1.3.0 (needs
    acme_core ^1.0) and 2.0.0, which needs a framework newer than the one of the project.
    """

    @pytest.fixture(autouse=True)
    def published_modules(self, registry_workspace):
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
        assert result.returncode == 0, result.stdout + result.stderr

    def tool(self, *args, exit_code=0, env=None):
        result = self.run_tool("-C", "project", *args, "--json", env={**self.environment, **(env or {})})
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def versions(self):
        return {package["name"]: package["version"] for package in self.lock()["packages"]}

    def test_add_takes_the_newest_version_that_supports_the_framework(self):
        document = self.tool("add", "acme_gain")
        assert document["data"] == {"added": [{"name": "acme_gain", "version": "1.3.0", "isFramework": False}], "fetched": ["acme_core", "acme_gain"]}
        assert document["warnings"] == []

        # The manifest keeps to what is compatible with the version found, and the lock pins everything it needs
        assert (self.project / "yup.yaml").read_text().endswith('dependencies:\n  yup_gui:\n  acme_gain: "^1.3.0"\n')
        assert self.versions() == {"acme_core": "1.0.0", "acme_gain": "1.3.0"}

        gain = self.package("acme_gain")
        assert {key: gain[key] for key in ("source", "registry", "git", "subdir", "vendor", "dependencies")} == (
                         {"source": "registry", "registry": "default", "git": "https://git.example/acme_gain.git", "subdir": ".", "vendor": "acme", "dependencies": ["acme_core", "yup_core"]})
        assert gain["treeHash"] == tree_hash(self.project / ".yup/packages/acme_gain")

        core = self.package("acme_core")
        assert (core["git"], core["subdir"], core["commit"]) == ("https://git.example/market.git", "hosted/acme_core", self.git(self.market, "rev-parse", "HEAD~1"))
        assert self.lock()["dependencies"] == ["yup_gui", "acme_gain"]

        assert self.tool("list")["data"]["packages"][1]["registry"] == "default"
        assert "    |-- acme_core 1.0.0\n" in self.run_tool("-C", "project", "tree").stdout

    def test_add_takes_the_range_it_is_given(self):
        self.tool("add", "acme_gain@~1.2", "acme_core")
        assert (self.project / "yup.yaml").read_text().endswith('  acme_gain: "~1.2"\n  acme_core: "^0.9.0"\n')
        assert self.versions() == {"acme_core": "0.9.0", "acme_gain": "1.2.3"}

    def test_sync_goes_back_to_older_versions_that_can_be_combined(self):
        self.write_manifest('  acme_gain:\n  acme_core: "^0.9"\n')
        self.tool("sync")
        assert self.versions() == {"acme_core": "0.9.0", "acme_gain": "1.2.3"}

    def test_sync_tells_the_ranges_that_cannot_be_combined_and_who_asks_for_them(self):
        self.write_manifest('  acme_gain: "^1.3"\n  acme_core: "^0.9"\n')
        error = self.tool("sync", exit_code=4)["error"]
        assert (error["code"], error["message"]) == ("resolution_failed", "no version of acme_core is in ^0.9 (the project) and ^1.0 (acme_gain 1.3.0)")

        self.write_manifest('  acme_gain: "^2.0"\n')
        assert self.tool("sync", exit_code=4)["error"]["message"] == "no version of acme_gain is in ^2.0 (the project), and supports YUP 9.1.0"

        self.write_manifest("  acme_missing:\n")
        error = self.tool("sync", exit_code=4)["error"]
        assert error["message"] == f"acme_missing is neither a module of YUP 9.1.0 nor of the registry {self.root / 'index'}"
        assert not (self.project / "yup.lock").exists()

    def test_add_changes_nothing_when_a_module_is_not_in_the_registry(self):
        manifest = (self.project / "yup.yaml").read_text()
        assert self.tool("add", "acme_missing", exit_code=4)["error"]["code"] == "resolution_failed"
        assert (self.project / "yup.yaml").read_text() == manifest

    def test_the_lock_keeps_its_versions_until_they_are_updated(self):
        self.tool("add", "acme_gain")
        commit, _ = self.publish("acme_gain", "1.3.1")

        # A manifest that is the same asks no registry, and one that changed keeps what it can
        assert not self.tool("sync", env={"YUP_REGISTRY": "nowhere"})["data"]["lockChanged"]
        self.tool("sync", "--offline", env={"YUP_REGISTRY": "nowhere"})
        self.tool("set", "project.version", "0.4.0")
        assert self.versions()["acme_gain"] == "1.3.0"

        dry = self.tool("update", "--dry-run")
        assert [(moved["name"], moved["from"], moved["to"]) for moved in dry["data"]["updated"]] == [("acme_gain", "1.3.0", "1.3.1")]
        assert self.versions()["acme_gain"] == "1.3.0"

        document = self.tool("update", "acme_gain")
        assert document["data"]["updated"] == [{"name": "acme_gain", "from": "1.3.0", "to": "1.3.1", "commit": commit}]
        assert self.versions() == {"acme_core": "1.0.0", "acme_gain": "1.3.1"}

    def test_a_yanked_version_stays_in_a_lock_with_a_warning_and_is_never_chosen(self):
        self.tool("add", "acme_gain")
        path = self.market / "registry/modules/acme_gain/versions/1.3.0.yaml"
        path.write_text(path.read_text() + "yanked: It crashes\n")
        self.build_index()

        document = self.tool("set", "project.version", "0.4.0")
        assert document["warnings"] == [{"code": "yanked", "message": "acme_gain 1.3.0 is yanked: It crashes"}]
        assert self.versions()["acme_gain"] == "1.3.0"

        self.write_manifest("  acme_gain:\n")
        (self.project / "yup.lock").unlink()
        assert self.tool("sync")["warnings"] == []
        assert self.versions() == {"acme_core": "0.9.0", "acme_gain": "1.2.3"}

    def test_sync_refuses_sources_that_are_not_what_the_registry_says(self):
        module = self.root / "index/modules/acme_gain.json"
        module.write_text(module.read_text().replace(tree_hash(self.root / "sources/acme_gain.git"), "sha256-" + "0" * 64))

        self.write_manifest('  acme_gain: "^2.0"\n', framework="path: ../releases")
        error = self.tool("sync", exit_code=6)["error"]
        assert error["code"] == "integrity"
        assert "acme_gain 2.0.0 is not what its registry says" in error["message"]

    def test_a_module_comes_from_the_registry_the_manifest_names(self):
        registries = f"\nregistries:\n  company: {json.dumps(str(self.root / 'index'))}\n"
        self.write_manifest('  acme_gain: { version: "^1.3", registry: company }\n', extra=registries)
        self.tool("sync", env={"YUP_REGISTRY": str(self.root / "index")})
        assert {package["name"]: package["registry"] for package in self.lock()["packages"]} == {"acme_core": "company", "acme_gain": "company"}

        self.write_manifest('  acme_gain: { version: "^1.3", registry: other }\n', extra=registries)
        assert self.tool("sync", exit_code=3)["error"]["message"] == "there is no registry named other"

    def test_what_a_folder_module_needs_comes_from_the_registry(self):
        self.make_package("acme_meter", name="acme_meter", dependencies="yup_core acme_core")
        self.write_manifest("  acme_meter: { path: ../acme_meter }\n")
        self.tool("sync")
        assert {package["name"]: package["source"] for package in self.lock()["packages"]} == {"acme_core": "registry", "acme_meter": "path"}
        assert self.versions()["acme_core"] == "1.0.0"

    # ==== search, info, outdated, why

    def test_search_finds_modules_by_their_words(self):
        document = self.tool("search", "GAIN")
        assert (document["data"]["registry"], document["data"]["total"]) == (str(self.root / "index"), 1)
        assert [(module["name"], module["latest"]) for module in document["data"]["modules"]] == [("acme_gain", "2.0.0")]

        names = lambda *args: [module["name"] for module in self.tool("search", *args)["data"]["modules"]]
        assert names() == ["acme_core", "acme_gain"]
        assert names("shared", "helpers") == ["acme_core"]
        assert names("acme", "--category", "dsp") == ["acme_gain"]
        assert names("--platform", "ios") == []
        assert (names("--limit", "1"), self.tool("search", "--limit", "1")["data"]["total"]) == (["acme_core"], 2)

        text = self.run_tool("search", "gain", env=self.environment).stdout
        assert text == "acme_gain  2.0.0     A gain stage\n"
        assert self.run_tool("search", "nothing", env=self.environment).stdout == "No module of the registry matches\n"
        assert self.tool("search", "--limit", "none", exit_code=2)["error"]["code"] == "usage"

    def test_info_shows_a_module_and_one_of_its_versions(self):
        document = self.tool("info", "acme_gain")
        assert (document["data"]["module"]["name"], document["data"]["version"]["version"]) == ("acme_gain", "2.0.0")

        version = self.tool("info", "acme_gain@1.2.3")["data"]["version"]
        assert (version["yup"], version["dependencies"]) == (">=9.0", {"yup_core": None, "acme_core": "^0.9"})

        text = self.run_tool("info", "acme_gain@1.2.3", env=self.environment).stdout
        assert text.startswith("acme_gain 1.2.3 - A gain stage\nvendor:       Acme Audio (acme)\nlicense:      ISC\nyup:          >=9.0\nplatforms:    mac, windows, linux\ndependencies: yup_core, acme_core ^0.9\n"), text
        assert "versions:     2.0.0, 1.3.0, 1.2.3\n" in text

        assert self.tool("info", "acme_gain@9.9.9", exit_code=10)["error"]["hint"] == "it has 2.0.0, 1.3.0, 1.2.3"
        assert self.tool("info", "acme_missing", exit_code=10)["error"]["code"] == "not_found"
        assert self.tool("info", exit_code=2)["error"]["code"] == "usage"

    def test_outdated_tells_what_an_update_would_take_and_the_latest(self):
        self.tool("add", "acme_gain@~1.2")
        assert self.tool("outdated")["data"]["outdated"] == [{"name": "acme_core", "locked": "0.9.0", "wanted": "0.9.0", "latest": "1.0.0"},
                                                                    {"name": "acme_gain", "locked": "1.2.3", "wanted": "1.2.3", "latest": "2.0.0"}]
        self.publish("acme_gain", "1.2.4", core="^0.9")
        stamp = (self.project / ".yup/packages/acme_gain.json").read_text()

        outdated = self.tool("outdated")["data"]["outdated"]
        assert outdated[1] == {"name": "acme_gain", "locked": "1.2.3", "wanted": "1.2.4", "latest": "2.0.0"}
        assert (self.versions()["acme_gain"], (self.project / ".yup/packages/acme_gain.json").read_text()) == ("1.2.3", stamp)

        lines = self.run_tool("-C", "project", "outdated", env=self.environment).stdout.splitlines()
        assert [line.split() for line in lines[:3]] == [["name", "locked", "wanted", "latest"], ["acme_core", "0.9.0", "0.9.0", "1.0.0"], ["acme_gain", "1.2.3", "1.2.4", "2.0.0"]]

        self.tool("update")
        assert self.tool("outdated")["data"]["outdated"][1] == {"name": "acme_gain", "locked": "1.2.4", "wanted": "1.2.4", "latest": "2.0.0"}

    def test_outdated_tells_the_releases_of_the_framework(self):
        self.write_manifest(framework='version: "=9.0.0"')
        self.tool("sync")
        self.write_manifest(framework='version: "^9.0"')
        self.tool("sync")

        assert self.tool("outdated")["data"]["outdated"] == [{"name": "yup", "locked": "9.0.0", "wanted": "9.1.0", "latest": "10.0.0"}]
        self.tool("update", "yup")
        assert self.tool("outdated")["data"]["outdated"] == [{"name": "yup", "locked": "9.1.0", "wanted": "9.1.0", "latest": "10.0.0"}]
        assert self.tool("outdated", "--offline")["data"]["outdated"] == []
        assert self.run_tool("-C", "project", "outdated", "--offline", env=self.environment).stdout == "Everything is as new as it can be\n"

    def test_why_tells_what_needs_a_module_and_with_which_ranges(self):
        self.tool("add", "acme_gain")

        document = self.tool("why", "acme_core")
        assert document["data"] == {"name": "acme_core", "version": "1.0.0", "isFramework": False, "requiredBy": [{"name": "acme_gain", "version": "1.3.0", "range": "^1.0"}]}
        assert self.tool("why", "acme_gain")["data"]["requiredBy"] == [{"name": "the project", "range": "^1.3.0"}]

        framework = self.tool("why", "yup_core")["data"]
        assert (framework["isFramework"], framework["requiredBy"]) == (True, [{"name": "acme_core", "version": "1.0.0"}, {"name": "acme_gain", "version": "1.3.0"}])

        text = self.run_tool("-C", "project", "why", "acme_core", env=self.environment).stdout
        assert text == "acme_core 1.0.0 is needed by:\n  acme_gain 1.3.0 (^1.0)\n"
        assert self.tool("why", "acme_missing", exit_code=10)["error"]["code"] == "not_found"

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

        server = self.serve(Handler)
        environment = {"YUP_REGISTRY": f"http://127.0.0.1:{server.server_address[1]}/"}

        self.tool("add", "acme_gain", env=environment)
        assert self.versions() == {"acme_core": "1.0.0", "acme_gain": "1.3.0"}
        assert ("/config.json", 200) in requests
        assert ("/modules/acme_gain.json", 200) in requests

        # What was read is not downloaded twice
        requests.clear()
        self.tool("update", env=environment)
        assert sorted(set(requests)) == [("/config.json", 304), ("/modules/acme_core.json", 304), ("/modules/acme_gain.json", 304)]

        error = self.tool("add", "acme_missing", env=environment, exit_code=4)["error"]
        assert "acme_missing is neither a module of YUP 9.1.0 nor of the registry http://127.0.0.1" in error["message"]

        # Offline and without the server, the index is the one of the cache
        requests.clear()
        self.tool("update", "--offline", env=environment)
        assert requests == []

        server.shutdown()
        self.tool("update", env=environment)

        shutil.rmtree(self.root / "home")
        assert self.tool("update", env=environment, exit_code=5)["error"]["code"] == "network"
        assert self.tool("update", "--offline", env=environment, exit_code=5)["error"]["code"] == "network"


class TestAuthoring(RegistryWorkspace):
    """Modules made, published and yanked in a checkout of the registry, or through a fork with a gh that is a script."""

    @pytest.fixture(autouse=True)
    def git_identity(self, registry_workspace):
        self.environment.update({"GIT_AUTHOR_NAME": "yup", "GIT_AUTHOR_EMAIL": "yup@example.com", "GIT_COMMITTER_NAME": "yup", "GIT_COMMITTER_EMAIL": "yup@example.com"})

    def tool(self, *args, exit_code=0, env=None):
        result = self.run_tool(*args, "--json", env={**self.environment, **(env or {})})
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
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
        assert document["data"] == {"name": "acme_filter", "root": str(self.root / "acme_filter"), "version": "0.1.0"}
        assert sorted(file.name for file in (self.root / "acme_filter").iterdir()) == ["LICENSE", "README.md", "acme_filter.cpp", "acme_filter.h", "yup.yaml"]
        assert "Acme Audio\n" in (self.root / "acme_filter/LICENSE").read_text()

        checked = self.tool("module", "check", "acme_filter")["data"]
        assert (checked["vendor"], checked["version"], checked["license"], checked["yup"], checked["dependencies"]) == ("acme", "0.1.0", "ISC", ">=2.0", ["yup_core"])

        self.tool("module", "new", "acme_reverb", "--dir", "modules", "--license", "MIT", "--yup", "^9.0")
        assert not (self.root / "modules/acme_reverb/LICENSE").exists()
        assert self.tool("module", "check", "modules/acme_reverb", exit_code=12)["error"]["details"]["problems"] == ["the folder has no LICENSE file"]

        # A module can have the name of its vendor, alone
        self.tool("module", "new", "acme", "--holder", "Acme Audio")
        assert (self.root / "acme/acme.h").is_file()
        assert self.tool("module", "check", "acme")["data"]["vendor"] == "acme"

        for arguments in (["acme_filter"], ["Filter"], ["acme_"], ["acme_delay", "--license", "Proprietary"], ["acme_delay", "--yup", "two"], []):
            assert self.tool("module", "new", *arguments, exit_code=2)["error"]["code"] == "usage", arguments

    # ==== publish, in a checkout of the registry

    def test_publish_writes_the_entry_of_a_version_from_its_repository(self):
        work = self.clone_gain()
        self.write_module("work/acme_gain", "acme_gain", "1.3.0", "yup_core acme_core")
        self.write("work/acme_gain/yup.yaml", (work / "yup.yaml").read_text().replace("  acme_core:\n", '  acme_core: "^0.9"\n'))

        assert "changes that are not committed" in self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"]
        commit = self.commit(work, "1.3.0")
        assert "is not pushed" in self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"]
        subprocess.run(["git", "-C", str(work), "push", "--quiet", "origin", "HEAD:refs/heads/release"], env={**os.environ, **self.environment}, check=True, capture_output=True)

        dry = self.tool("publish", "work/acme_gain", "--registry-dir", "market", "--dry-run")
        assert [file["path"] for file in dry["data"]["files"]] == ["registry/modules/acme_gain/module.yaml", "registry/modules/acme_gain/versions/1.3.0.yaml"]
        assert not (self.market / "registry/modules/acme_gain/versions/1.3.0.yaml").exists()

        document = self.tool("publish", "work/acme_gain", "--registry-dir", "market")
        assert {key: document["data"][key] for key in ("name", "version", "treeHash", "isNewModule", "isNewVendor", "registry")} == (
                         {"name": "acme_gain", "version": "1.3.0", "treeHash": tree_hash(work), "isNewModule": False, "isNewVendor": False, "registry": str(self.market)})
        assert self.read("registry/modules/acme_gain/versions/1.3.0.yaml") == (
                         f'version: 1.3.0\nsource:\n  git: "https://git.example/acme_gain.git"\n  commit: "{commit}"\n  subdir: "."\ntreeHash: {tree_hash(work)}\n'
                         'license: ISC\nyup: ">=9.0"\ndependencies:\n  yup_core:\n  acme_core: "^0.9"\nplatforms: [mac, windows, linux]\n')

        # The maintainers the registry has stay, and the rest is what the manifest of the module says
        assert self.read("registry/modules/acme_gain/module.yaml") == 'name: acme_gain\nsummary: "A module"\ncategories: [dsp]\nmaintainers: [mona]\n'

        # What was written is a change the registry accepts from a maintainer of the module
        validated = self.tool("registry", "validate", "market", "--base", "main", "--author", "mona")["data"]
        assert (validated["verified"], validated["change"]["reasons"]) == (["acme_gain 1.3.0"], ["a new version: acme_gain 1.3.0"])

        assert "is published already" in self.tool("publish", "work/acme_gain", "--registry-dir", "market", exit_code=2)["error"]["message"]

    def test_publish_hosts_the_sources_of_a_module_of_a_new_vendor(self):
        self.tool("module", "new", "beta_delay", "--dir", "work", "--summary", "A delay", "--yup", ">=9.0")
        self.write("work/beta_delay/.DS_Store", "left by the desktop")
        arguments = ["publish", "work/beta_delay", "--hosted", "--registry-dir", "market"]

        assert "--owner <login>" in self.tool(*arguments, exit_code=2)["error"]["hint"]

        document = self.tool(*arguments, "--owner", "stranger", "--vendor-name", "Beta Audio")
        assert (document["data"]["isNewModule"], document["data"]["isNewVendor"]) == (True, True)
        assert self.read("registry/vendors/beta.yaml") == 'name: "Beta Audio"\nowners: [stranger]\n'
        assert "source:\n  hosted: true\n" in self.read("registry/modules/beta_delay/versions/0.1.0.yaml")
        assert self.read("registry/modules/beta_delay/README.md") == "# beta_delay\n\nA delay\n"
        assert sorted(file.name for file in (self.market / "hosted/beta_delay").iterdir()) == ["LICENSE", "README.md", "beta_delay.cpp", "beta_delay.h", "yup.yaml"]

        validated = self.tool("registry", "validate", "market", "--base", "main", "--author", "stranger")["data"]
        assert validated["verified"] == ["beta_delay 0.1.0"]
        assert validated["change"]["reasons"][:2] == ["a new vendor: beta", "a new module: beta_delay"]

    def test_module_tests_run_in_isolation(self):
        self.write("releases/CMakeLists.txt", """project (yup)
add_library (yup_gui INTERFACE)
add_library (yup::yup_gui ALIAS yup_gui)
add_library (widgets INTERFACE)
set_property (TARGET widgets PROPERTY YUP_MODULE_DEPENDENCIES yup::yup_gui)
function (yup_add_module folder)
    get_filename_component (name "${folder}" NAME)
    add_library (${name} INTERFACE)
    if (name STREQUAL beta_widgets)
        set_property (TARGET ${name} PROPERTY YUP_MODULE_DEPENDENCIES widgets)
    elseif (name STREQUAL beta_gui)
        set_property (TARGET ${name} PROPERTY YUP_MODULE_DEPENDENCIES yup_gui)
    endif()
endfunction()
function (yup_standalone_app)
    cmake_parse_arguments (APP "" "TARGET_CONSOLE;MODULES" "" ${ARGN})
    if (APP_MODULES STREQUAL beta_delay)
        if (NOT APP_TARGET_CONSOLE)
            message (FATAL_ERROR "Expected a console test")
        endif()
    elseif (APP_TARGET_CONSOLE)
        message (FATAL_ERROR "Expected a GUI test")
    endif()
    add_executable (${YUP_PROJECT_NAME})
    target_include_directories (${YUP_PROJECT_NAME} PRIVATE "${MODULE_DIR}/..")
endfunction()
""")
        self.commit(self.releases, "test framework")
        self.git(self.releases, "tag", "v10.0.1")
        for name in ("beta_delay", "beta_gui", "beta_widgets"):
            self.tool("module", "new", name, "--dir", "market/hosted", "--yup", ">=10.0")
            self.write(f"market/hosted/{name}/{name}.h", declaration(name, "beta", "0.1.0", "yup_core"))
            assert self.tool("test", f"market/hosted/{name}")["data"]["module"] == name
        folder = "market/hosted/beta_delay"
        self.write(f"{folder}/tests/main.cpp", "int main() { return 1; }\n")
        before = tree_hash(self.root / folder)
        assert self.tool("test", folder, exit_code=9)["error"]["message"] == "the tests failed"
        assert tree_hash(self.root / folder) == before

    def test_publish_in_place_only_writes_registry_files(self):
        self.tool("module", "new", "beta_delay", "--dir", "market/hosted", "--yup", ">=9.0")
        self.write("market/hosted/beta_delay/tests/main.cpp", "int main() { return 0; }\n")
        module = self.market / "hosted/beta_delay"
        before = tree_hash(module)
        args = ["publish", "market/hosted/beta_delay", "--hosted", "--registry-dir", "market", "--owner", "stranger"]
        for extra in (["--dry-run"], []):
            data = self.tool(*args, *extra)["data"]
            assert all(file["path"].startswith("registry/") for file in data["files"])
            assert tree_hash(module) == before
        assert f"treeHash: {before}" in self.read("registry/modules/beta_delay/versions/0.1.0.yaml")

    def test_publish_refuses_a_module_that_is_not_ready(self):
        self.tool("module", "new", "acme_filter", "--license", "MIT")
        error = self.tool("publish", "acme_filter", "--hosted", "--registry-dir", "market", exit_code=12)["error"]
        assert error["details"]["problems"] == ["the folder has no LICENSE file"]

        self.write("acme_filter/LICENSE", "MIT\n")
        assert "is not in a git repository" in self.tool("publish", "acme_filter", "--registry-dir", "market", exit_code=2)["error"]["message"]
        assert self.tool("publish", "acme_filter", "--hosted", "--registry-dir", "framework", exit_code=10)["error"]["code"] == "not_found"
        self.write("index/config.json", '{"index": 1, "repository": "https://git.example/hub/market.git"}')
        env = {"YUP_GH": "nowhere", "YUP_REGISTRY": str(self.root / "index")}
        assert self.tool("publish", "acme_filter", "--hosted", exit_code=8, env=env)["error"]["code"] == "toolchain_missing"

    # ==== yank

    def test_yank_marks_a_version_and_undoes_it(self):
        published = self.read("registry/modules/acme_gain/versions/1.2.3.yaml")

        self.tool("yank", "acme_gain@1.2.3", "--reason", "It crashes: use 1.3.0", "--registry-dir", "market", "--dry-run")
        assert self.read("registry/modules/acme_gain/versions/1.2.3.yaml") == published

        document = self.tool("yank", "acme_gain@1.2.3", "--reason", "It crashes: use 1.3.0", "--registry-dir", "market")
        assert {key: document["data"][key] for key in ("name", "version", "yanked")} == {"name": "acme_gain", "version": "1.2.3", "yanked": True}
        assert self.read("registry/modules/acme_gain/versions/1.2.3.yaml") == published + 'yanked: "It crashes: use 1.3.0"\n'

        change = self.tool("registry", "validate", "market", "--base", "main", "--author", "octocat")["data"]["change"]
        assert (change["yanked"], change["needsMaintainer"]) == ([{"module": "acme_gain", "version": "1.2.3"}], True)

        self.tool("yank", "acme_gain@1.2.3", "--undo", "--registry-dir", "market")
        assert self.read("registry/modules/acme_gain/versions/1.2.3.yaml") == published

        for arguments, code in ((["acme_gain@1.2.3", "--undo"], 2), (["acme_gain@1.2.3"], 2), (["acme_gain", "--reason", "x"], 2), (["acme_gain@1.2.3", "--undo", "--reason", "x"], 2), (["acme_gain@9.9.9", "--reason", "x"], 10)):
            assert self.tool("yank", *arguments, "--registry-dir", "market", exit_code=code)["error"]["exit"] == code, arguments

    # ==== publish and yank, through a fork and a pull request

    @pytest.mark.skipif(os.name == "nt", reason="the gh of the test is a script, which Windows does not run")
    def test_publish_and_yank_open_a_pull_request_from_a_fork(self):
        fork = self.root / "fork"
        subprocess.run(["git", "clone", "--quiet", str(self.market), str(fork)], check=True, capture_output=True)

        check_environment = ("#!/usr/bin/env python3\nimport os, sys\nfrom pathlib import Path\n"
                             "assert os.environ['GH_TOKEN'] == 'marketplace-token'\n"
                             "assert os.environ['GH_HOST'] == 'git.example'\n"
                             "assert os.environ['GH_CUSTOM'] == 'a=b'\n"
                             "assert os.environ['GH_EMPTY'] == 'inherited'\n"
                             "assert os.environ['GH_UNCHANGED'] == 'original'\n")
        self.write("bin/git-wrapper", check_environment + "os.execvp('git', ['git', *sys.argv[1:]])\n")
        (self.root / "bin/git-wrapper").chmod(0o755)
        self.write("bin/gh", check_environment +
                             "with (Path(__file__).parent / 'gh.log').open('a') as log:\n    log.write(' '.join(sys.argv[1:]) + '\\n')\n"
                             "print(os.environ.get('TEST_LOGIN', 'tester') if sys.argv[1] == 'api' else 'https://git.example/hub/market/pull/7' if sys.argv[1] == 'pr' else '')\n")
        (self.root / "bin/gh").chmod(0o755)

        self.environment.update({
            "YUP_GH": str(self.root / "bin/gh"),
            "YUP_GIT": str(self.root / "bin/git-wrapper"),
            "GH_TOKEN": "other-token", "YUP_GH_TOKEN": "marketplace-token",
            "GH_HOST": "other.example", "YUP_GH_HOST": "git.example",
            "YUP_GH_CUSTOM": "a=b",
            "GH_EMPTY": "inherited", "YUP_GH_EMPTY": "",
            "GH_UNCHANGED": "original",
            "YUP_REGISTRY": str(self.root / "index"),
            "GIT_CONFIG_COUNT": "3",
            "GIT_CONFIG_KEY_1": f"url.{self.market.as_posix()}.insteadOf", "GIT_CONFIG_VALUE_1": "https://git.example/hub/market.git",
            "GIT_CONFIG_KEY_2": f"url.{fork.as_posix()}.insteadOf", "GIT_CONFIG_VALUE_2": "https://git.example/tester/market.git",
        })
        self.run_tool("registry", "build-index", "market", "--output", "index", "--repository", "https://git.example/hub/market.git", env=self.environment)

        self.tool("module", "new", "beta_delay", "--dir", "work", "--yup", ">=9.0")
        document = self.tool("publish", "work/beta_delay", "--hosted", "--vendor-name", "Beta Audio")
        assert document["data"]["pullRequest"] == "https://git.example/hub/market/pull/7"
        assert document["data"]["registry"] == str(self.root / "home/cache/publish/market")

        # The fork has the change on a branch, made from the registry as it is
        branch = "publish/beta_delay-0.1.0"
        assert self.git(fork, "log", "-1", "--format=%s", branch) == "beta_delay 0.1.0"
        assert self.git(fork, "rev-parse", f"{branch}~1") == self.git(self.market, "rev-parse", "HEAD")
        assert "registry/vendors/beta.yaml" in self.git(fork, "show", "--name-only", "--format=", branch).splitlines()
        assert self.git(fork, "show", f"{branch}:registry/vendors/beta.yaml") == 'name: "Beta Audio"\nowners: [tester]'

        log = (self.root / "bin/gh.log").read_text().splitlines()
        assert log[:2] == ["api user --hostname git.example --jq .login", "repo fork https://git.example/hub/market --clone=false"]
        assert log[2].startswith(f"pr create --repo https://git.example/hub/market --head tester:{branch} --title beta_delay 0.1.0 --body "), log[2]

        # A second change starts from the registry again, in the same clone
        assert self.run_tool("yank", "acme_gain@1.2.3", "--reason", "It crashes", env=self.environment).stdout == "Opened https://git.example/hub/market/pull/7\nIt is checked, then approved by a maintainer of the registry before it is merged.\n"
        assert self.git(fork, "show", "--name-only", "--format=%s", "yank/acme_gain-1.2.3").split() == ["Yank", "acme_gain", "1.2.3", "registry/modules/acme_gain/versions/1.2.3.yaml"]
        assert self.tool("publish", "work/beta_delay", "--hosted", "--offline", exit_code=5)["error"]["code"] == "network"

        # The owner reuses the clone, but pushes to the registry rather than its cached origin.
        self.environment["TEST_LOGIN"] = "hub"
        (self.root / "bin/gh.log").unlink()
        self.tool("publish", "work/beta_delay", "--hosted", "--vendor-name", "Beta Audio")
        assert self.git(self.market, "show", f"{branch}:registry/vendors/beta.yaml") == 'name: "Beta Audio"\nowners: [hub]'
        log = (self.root / "bin/gh.log").read_text().splitlines()
        assert log[0] == "api user --hostname git.example --jq .login"
        assert log[1].startswith(f"pr create --repo https://git.example/hub/market --head {branch} --title ")


class TestBuild(ProjectWorkspace):
    """A project in C that CMake configures in a moment: it reads the lock through the bootstrap, and builds a program with tests."""

    PLATFORM = {"darwin": "mac", "win32": "win"}.get(sys.platform, "linux")

    CMAKELISTS = """cmake_minimum_required (VERSION 3.20)

include (cmake/yup_bootstrap.cmake)

project (${YUP_PROJECT_NAME} VERSION ${YUP_PROJECT_VERSION} LANGUAGES C)

add_executable (demo main.c)
target_compile_definitions (demo PRIVATE DEMO_VERSION="${YUP_PROJECT_VERSION}" DEMO_CONFIG="$<CONFIG>" DEMO_EXTRA="${DEMO_EXTRA}")

enable_testing()
add_test (NAME passes COMMAND demo)
"""

    MAIN = """#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main (int argc, char** argv)
{
    printf ("demo %s %s [%s]", DEMO_VERSION, DEMO_CONFIG, DEMO_EXTRA);

    for (int i = 1; i < argc; ++i)
        printf (" <%s>", argv[i]);

    printf ("\\n");
    return argc > 2 && strcmp (argv[1], "--exit") == 0 ? atoi (argv[2]) : 0;
}
"""

    @pytest.fixture(autouse=True)
    def synced_project(self, project_workspace):
        self.write_manifest()
        self.write("project/CMakeLists.txt", self.CMAKELISTS)
        self.write("project/main.c", self.MAIN)
        self.sync()
        self.build = self.project / "build" / self.PLATFORM

    def tool(self, *args, exit_code=0, json_output=True):
        result = self.run_tool("-C", "project", *args[:1], *(["--json"] if json_output else []), *args[1:], timeout=900)
        assert result.returncode == exit_code, result.stdout + result.stderr
        return json.loads(result.stdout) if json_output else result

    def cache(self, name):
        lines = (self.build / "CMakeCache.txt").read_text().splitlines()
        return next((line.split("=", 1)[1] for line in lines if line.startswith(name + ":")), None)

    def test_configure_fetches_what_the_lock_pins_and_runs_cmake(self):
        document = self.tool("configure", "--", "-DDEMO_EXTRA=more")
        assert document["command"] == "configure"
        assert document["data"]["root"] == str(self.project)
        assert document["data"]["build"] == str(self.build)
        assert document["data"]["generator"] == self.cache("CMAKE_GENERATOR")
        assert self.cache("DEMO_EXTRA") == "more"

        # A generator that builds one configuration builds Debug, until another is asked for
        if self.cache("CMAKE_CONFIGURATION_TYPES") is None:
            assert (document["data"]["config"], self.cache("CMAKE_BUILD_TYPE")) == ("Debug", "Debug")
            assert self.tool("configure", "--config", "Release")["data"]["config"] == "Release"
            assert self.cache("CMAKE_BUILD_TYPE") == "Release"
            assert self.tool("configure")["data"]["config"] == "Release"

        # What CMake prints is not the result
        result = self.tool("configure", json_output=False)
        assert result.stdout.startswith(f"Configured build/{self.PLATFORM} with ")
        assert "Configuring done" in result.stderr
        assert "Configuring done" not in self.tool("configure", "--quiet", json_output=False).stderr

        other = self.tool("configure", "--platform", "other")
        assert other["data"]["build"] == str(self.project / "build/other")
        assert (self.project / "build/other/CMakeCache.txt").exists()

    def test_configure_stops_at_a_lock_that_is_not_the_one_of_the_manifest(self):
        self.write_manifest("  yup_gui:\n  yup_core:\n")
        assert self.tool("configure", exit_code=7)["error"]["code"] == "lock_stale"
        assert not self.build.exists()

        self.sync()
        self.write("project/CMakeLists.txt", "this is not CMake\n")
        error = self.tool("configure", exit_code=9)["error"]
        assert (error["code"], error["message"]) == ("build_failed", "CMake could not configure the project")

        assert self.tool("configure", "extra", exit_code=2)["error"]["code"] == "usage"
        assert self.tool("configure", "--platform", "../outside", exit_code=2)["error"]["code"] == "usage"
        assert self.run_json("configure", exit_code=3)["error"]["hint"] == "yup init creates one"

    def test_build_configures_first_and_run_passes_on_what_follows_the_dashes(self):
        document = self.tool("build")
        assert document["data"]["build"] == str(self.build)
        assert document["data"]["config"] == "Debug"

        # The program gets its arguments as they are, also those that look like options of the tool
        result = self.tool("run", "--", "one", "two words", "--json", "-C", "-v", json_output=False)
        assert result.stdout == "demo 0.3.0 Debug [] <one> <two words> <--json> <-C> <-v>\n"

        # Its exit code is the one of the tool, and as JSON what it prints is not the result
        assert self.tool("run", "demo", "--", "--exit", "3", exit_code=3, json_output=False).stdout.startswith("demo 0.3.0 Debug")
        result = self.run_tool("-C", "project", "run", "--json", "--", "--exit", "3", timeout=900)
        assert result.returncode == 3
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        assert (document["ok"], document["data"]["target"], document["data"]["exitCode"]) == (True, "demo", 3)
        assert Path(document["data"]["executable"]).is_file()
        assert "demo 0.3.0" in result.stderr

        # Another configuration is another build
        assert self.tool("run", "--config", "Release", json_output=False).stdout == "demo 0.3.0 Release []\n"
        assert self.tool("build", "--config", "Release", "--target", "demo")["data"] == {"build": str(self.build), "config": "Release", "target": "demo"}

        assert self.tool("run", "other", exit_code=10)["error"]["hint"] == "it builds demo"
        assert self.tool("build", "extra", exit_code=2)["error"]["code"] == "usage"

    def test_run_asks_which_program_when_there_are_several(self):
        self.write("project/CMakeLists.txt", self.CMAKELISTS + "\nadd_executable (other main.c)\ntarget_compile_definitions (other PRIVATE DEMO_VERSION=\"other\" DEMO_CONFIG=\"\" DEMO_EXTRA=\"\")\n")

        error = self.tool("run", exit_code=2)["error"]
        assert (error["message"], error["hint"]) == ("the project builds 2 programs: demo, other", "yup run <target> runs one of them")
        assert self.tool("run", "other", json_output=False).stdout == "demo other  []\n"

    def test_a_build_that_fails_tells_what_the_compiler_said(self):
        self.write("project/main.c", "int main (void) { return missing; }\n")

        result = self.tool("build", exit_code=9, json_output=False)
        assert "error: the build failed\n" in result.stderr
        assert "missing" in result.stderr
        assert result.stdout == ""

        # Quiet shows what was printed once it fails
        assert "missing" in self.tool("build", "--quiet", exit_code=9, json_output=False).stderr
        assert self.tool("run", exit_code=9)["error"]["code"] == "build_failed"

    def test_test_builds_and_runs_the_tests(self):
        result = self.tool("test", json_output=False)
        assert result.stdout == "The tests pass\n"
        assert "100% tests passed" in result.stderr

        self.write("project/CMakeLists.txt", self.CMAKELISTS + "add_test (NAME fails COMMAND demo --exit 1)\n")
        error = self.tool("test", exit_code=9)["error"]
        assert (error["code"], error["message"]) == ("build_failed", "the tests failed")

        # The arguments of CTest choose the tests
        assert self.tool("test", "--", "-R", "passes")["data"]["build"] == str(self.build)

    def test_the_tools_of_mcp_build_and_run_the_project(self):
        project = str(self.project)
        manifest = (self.project / "yup.yaml").read_text()

        # A tool is its command: the same document, with the options and the arguments it is given
        got = self.call("yup_get", directory=project, arguments=["project.version"])
        assert got["structuredContent"] == self.tool("get", "project.version")
        assert json.loads(got["content"][0]["text"]) == got["structuredContent"]
        assert "isError" not in got or got["isError"] is False

        changed = self.call("yup_set", **{"directory": project, "arguments": ["project.version", "9.9.9"], "dry-run": True})
        assert changed["structuredContent"]["ok"] is True
        assert (self.project / "yup.yaml").read_text() == manifest

        # What CMake and the program print follows the document, and what comes after -- is for the program
        ran = self.call("yup_run", directory=project, passedOn=["--exit", "3"])
        assert (ran["structuredContent"]["ok"], ran["structuredContent"]["data"]["exitCode"]) == (True, 3)
        assert "demo 0.3.0 Debug [] <--exit> <3>" in ran["content"][1]["text"]

        failed = self.call("yup_build", directory=project, target="nothing")
        assert failed["isError"] is True
        assert failed["structuredContent"]["error"]["code"] == "build_failed"
        assert "nothing" in failed["content"][1]["text"]

    def test_doctor_tells_what_the_machine_has_and_what_it_lacks(self):
        document = self.run_json("doctor")
        checks = {check["name"]: check for check in document["data"]["checks"]}
        assert {name for name, check in checks.items() if check["required"]} == {"cmake", "git", "c++ compiler"}
        assert all(checks[name]["ok"] for name in ("cmake", "git", "c++ compiler"))
        assert re.search(r"^\d+\.\d+", checks["cmake"]["detail"])
        assert {"ninja", "emscripten", "android ndk", "gh"} <= set(checks)
        assert all("hint" in check for check in checks.values() if not check["ok"])

        text = self.run_tool("doctor").stdout
        assert re.search(r"^ok       cmake +\d+\.\d+", text, re.M)
        assert text.endswith("This machine can build YUP projects\n")

        result = self.run_tool("doctor", "--json", env={"YUP_CMAKE": "nowhere", "YUP_GIT": "nowhere"})
        assert result.returncode == 8
        error = json.loads(result.stdout)["error"]
        assert (error["code"], error["message"]) == ("toolchain_missing", "this machine can't build YUP projects: it lacks cmake, git")
        assert any("install CMake 3.31 or later" in problem for problem in error["details"]["problems"])

        assert self.run_json("doctor", "extra", exit_code=2)["error"]["code"] == "usage"

    def test_clean_removes_the_builds_and_what_is_fetched_when_asked(self):
        self.tool("configure")
        self.tool("configure", "--platform", "other")
        (self.project / ".yup").mkdir(exist_ok=True)

        assert self.tool("clean", "--dry-run")["data"]["removed"] == ["build"]
        assert self.build.exists()

        assert self.tool("clean", "--platform", "other")["data"]["removed"] == ["build/other"]
        assert self.build.exists() and not (self.project / "build/other").exists()

        result = self.tool("clean", "--all", json_output=False)
        assert result.stdout == "Removed build, .yup\n"
        assert not (self.project / "build").exists() and not (self.project / ".yup").exists()
        assert self.tool("clean", json_output=False).stdout == "There is nothing to remove\n"


class TestAgentSurface(Workspace):
    """What a program learns the tool from, and uses it through: the schemas, the completions of the shells and the tools of `yup mcp`."""

    SHELLS = ("bash", "zsh", "fish", "powershell")

    # What is typed after "yup", the last word being the one to complete, and what completes it
    COMPLETIONS = [(["ad"], ["add"]),
                   (["module", ""], ["new", "check"]),
                   (["-C", "somewhere", "module", "n"], ["new"]),
                   (["add", "--g"], ["--git", "--group"]),
                   (["sync", "--lo"], ["--locked"]),
                   (["cache", "c"], ["clean"]),
                   (["help", "regi"], ["registry"]),
                   (["completions", ""], ["bash", "zsh", "fish", "powershell"])]

    def test_schema_prints_the_schemas_of_the_formats(self):
        files = {re.sub(r"^(yup-|cli-)?(.*)-v1\.schema\.json$", r"\2", file.name): file for file in (ROOT / "schemas").glob("*.schema.json")}
        assert {"manifest", "lock", "output", "template"} <= set(files)

        listed = self.run_json("schema")["data"]["schemas"]
        assert [schema["name"] for schema in listed] == sorted(files)
        assert self.run_tool("schema").stdout.splitlines()[0].split() == ["index-config", "index/v1/config.json"]

        for schema in listed:
            text = files[schema["name"]].read_text(encoding="utf-8")
            assert self.run_json("schema", schema["name"])["data"] == {"name": schema["name"], "schema": json.loads(text)}
            assert self.run_tool("schema", schema["name"]).stdout == text
            assert schema == {"name": schema["name"], "title": json.loads(text)["title"]}

        error = self.run_json("schema", "nothing", exit_code=10)["error"]
        assert (error["code"], error["message"]) == ("not_found", "there is no schema named 'nothing'")
        assert "manifest" in error["hint"]
        assert self.run_json("schema", "lock", "manifest", exit_code=2)["error"]["code"] == "usage"

    def test_cache_shows_and_empties_what_was_fetched(self):
        cache = self.root / "home/cache"
        assert self.run_json("cache", "dir")["data"] == {"dir": str(cache), "exists": False, "size": 0}
        assert self.run_tool("cache", "clean").stdout == "There is nothing to remove\n"

        self.write("home/cache/git/one/HEAD", "ref\n")
        self.write("home/cache/index/modules.json", "{}\n")
        self.write("home/kept.txt", "kept\n")
        assert self.run_json("cache", "dir")["data"] == {"dir": str(cache), "exists": True, "size": 7}
        assert self.run_tool("cache", "dir").stdout == f"{cache}\n"

        assert self.run_json("cache", "clean", "--dry-run")["data"] == {"dir": str(cache), "removed": False, "size": 7}
        assert cache.is_dir()

        assert self.run_tool("cache", "clean").stdout == f"Removed {cache} (7 bytes)\n"
        assert not cache.exists() and (self.root / "home/kept.txt").exists()

        assert self.run_json("cache", "dir", "extra", exit_code=2)["error"]["code"] == "usage"
        assert self.run_json("cache", exit_code=2)["error"]["message"] == "unknown command 'cache'"

    def test_completions_tell_every_command_and_option(self):
        described = self.run_json("help")["data"]

        for shell in self.SHELLS:
            script = self.run_json("completions", shell)["data"]["script"]
            assert self.run_tool("completions", shell).stdout == script

            for command in described["commands"]:
                names = [name for option in command["options"] for name in option["names"]]
                assert all(word in script for word in command["name"].split()), (shell, command["name"])
                assert all(name.lstrip("-") in script for name in names), (shell, command["name"])

            assert all(name.lstrip("-") in script for option in described["globalOptions"] for name in option["names"]), shell

        assert self.run_json("completions", exit_code=2)["error"]["message"] == "yup completions takes a shell: bash, zsh, fish, powershell"
        assert self.run_json("completions", "tcsh", exit_code=2)["error"]["hint"] == "the shells are bash, zsh, fish, powershell"

    def complete(self, shell, driver, suffix):
        """Runs a shell on a script that loads the completions and prints what completes each case, one per line."""
        self.write(f"completions.{suffix}", self.run_tool("completions", "powershell" if shell == "pwsh" else shell).stdout)
        self.write(f"driver.{suffix}", driver)

        options = {"bash": [], "zsh": ["-f"], "fish": ["--no-config"], "pwsh": ["-NoProfile", "-File"]}[shell]
        result = subprocess.run([shell, *options, f"driver.{suffix}"], cwd=self.root, capture_output=True, text=True, timeout=120)
        assert result.returncode == 0, result.stdout + result.stderr
        return [line.split() for line in result.stdout.split("\n")[:len(self.COMPLETIONS)]]

    @pytest.mark.skipif(os.name == "nt" or not shutil.which("bash"), reason="there is no bash")
    def test_bash_completes(self):
        cases = "\n".join("complete_words yup " + " ".join(f"'{word}'" for word in words) for words, _ in self.COMPLETIONS)
        completed = self.complete("bash", "source completions.sh\n"
                                          'complete_words() { COMP_WORDS=("$@"); COMP_CWORD=$((${#COMP_WORDS[@]} - 1)); COMPREPLY=(); _yup; echo "${COMPREPLY[*]}"; }\n'
                                          f"{cases}\n", "sh")
        assert completed == [expected for _, expected in self.COMPLETIONS]

    @pytest.mark.skipif(not shutil.which("zsh"), reason="there is no zsh")
    def test_zsh_completes(self):
        # zsh chooses among what it is described by what is typed: the test does it in its place
        cases = "\n".join("complete_words yup " + " ".join(f"'{word}'" for word in words) for words, _ in self.COMPLETIONS)
        completed = self.complete("zsh", "autoload -U compinit && compinit -u -d zcompdump\n"
                                         "source completions.zsh\n"
                                         '_describe() { local described="${@[-1]}"; print -r -- "${(@P)described%%:*}"; }\n'
                                         'complete_words() { words=("$@"); CURRENT=${#words}; _yup; }\n'
                                         f"{cases}\n", "zsh")
        assert [[name for name in names if name.startswith(words[-1])] for names, (words, _) in zip(completed, self.COMPLETIONS)] == [expected for _, expected in self.COMPLETIONS]

    @pytest.mark.skipif(not shutil.which("fish"), reason="there is no fish")
    def test_fish_completes(self):
        cases = "\n".join("complete_line 'yup " + " ".join(words) + "'" for words, _ in self.COMPLETIONS)
        completed = self.complete("fish", "source completions.fish\n"
                                          "function complete_line\n"
                                          "    echo (complete -C $argv[1] | string replace -r '\\t.*' '')\n"
                                          "end\n"
                                          f"{cases}\n", "fish")

        # Some fish versions also return fuzzy matches, e.g. --tag for --g.
        prefixes = [[name for name in names if name.startswith(words[-1])]
                    for names, (words, _) in zip(completed, self.COMPLETIONS)]
        assert prefixes == [sorted(expected) for _, expected in self.COMPLETIONS]

    @pytest.mark.skipif(not shutil.which("pwsh"), reason="there is no PowerShell")
    def test_powershell_completes(self):
        cases = "\n".join("Complete-Line 'yup " + " ".join(words) + "'" for words, _ in self.COMPLETIONS)
        completed = self.complete("pwsh", ". ./completions.ps1\n"
                                          "function Complete-Line($line) {\n"
                                          "    (TabExpansion2 -inputScript $line -cursorColumn $line.Length).CompletionMatches.CompletionText -join ' '\n"
                                          "}\n"
                                          f"{cases}\n", "ps1")
        assert completed == [expected for _, expected in self.COMPLETIONS]

    def test_mcp_serves_the_commands_as_tools(self):
        listed, version, missing = self.mcp(("tools/list", {}),
                                            ("tools/call", {"name": "yup_version", "arguments": {}}),
                                            ("tools/call", {"name": "yup_metadata", "arguments": {"directory": str(self.root)}}))

        # Every command but the ones about the tool itself, by its name
        commands = [command["name"] for command in self.run_json("help")["data"]["commands"]]
        tools = {tool["name"]: tool for tool in listed["tools"]}
        assert sorted(tools) == sorted("yup_" + re.sub("[ -]", "_", name) for name in commands if name not in ("mcp", "help", "completions", "self update"))

        # It takes the options of the command by their names, what follows its name, and what follows --
        add = tools["yup_add"]["inputSchema"]["properties"]
        assert (add["arguments"]["type"], add["git"]["type"], add["dry-run"]["type"], add["directory"]["type"]) == ("array", "string", "boolean", "string")
        assert "passedOn" in tools["yup_run"]["inputSchema"]["properties"] and "passedOn" not in add
        assert "arguments" not in tools["yup_list"]["inputSchema"]["properties"]
        assert tools["yup_list"]["description"].endswith("It changes nothing.")
        assert not tools["yup_add"]["description"].endswith("It changes nothing.")

        # It answers with the document of the command, as text and as an object
        assert version["structuredContent"] == self.run_json("version")
        assert json.loads(version["content"][0]["text"]) == version["structuredContent"]
        assert missing["isError"] is True
        assert missing["structuredContent"]["error"]["code"] == "manifest_invalid"

        assert self.run_tool("mcp", "extra").returncode == 2
        assert self.run_json("mcp", exit_code=2)["error"]["code"] == "usage"


@pytest.mark.skipif(os.name == "nt", reason="the release of the test is a shell script, which Windows does not run")
class TestSelfUpdate(Workspace):
    """A copy of the tool that updates itself from releases served by a local server."""

    @pytest.fixture(autouse=True)
    def releases(self, workspace):
        self.platform = "macos-universal" if sys.platform == "darwin" else "linux-arm64" if platform.machine() in ("aarch64", "arm64") else "linux-x64"
        self.tool = self.root / "bin/yup"
        self.tool.parent.mkdir()
        shutil.copy2(self.binary, self.tool)

        # The latest release is one of the releases: the same files at another address
        self.make_release("download/v9.0.0", "9.0.0")
        self.make_release("download/v9.9.9", "9.9.9")
        shutil.copytree(self.root / "releases/download/v9.9.9", self.root / "releases/latest/download")

        class Handler(http.server.SimpleHTTPRequestHandler):
            def log_message(self, *args):
                pass

        server = self.serve(lambda *args: Handler(*args, directory=str(self.root / "releases")))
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
        assert result.returncode == exit_code, result.stdout + result.stderr
        document = json.loads(result.stdout)
        assert [error.message for error in OUTPUT_SCHEMA.iter_errors(document)] == []
        return document

    def version(self):
        return subprocess.run([str(self.tool), "version"], capture_output=True, text=True, timeout=60).stdout.strip()

    def test_self_update_replaces_the_binary_with_the_latest_release(self):
        current = self.version()

        document = self.update("--dry-run")
        assert document["data"] == {"from": current.removeprefix("yup "), "to": "9.9.9", "platform": self.platform, "executable": str(self.tool)}
        assert self.version() == current

        assert self.update()["data"]["to"] == "9.9.9"
        assert self.version() == "yup 9.9.9"
        assert os.access(self.tool, os.X_OK)
        assert sorted(file.name for file in self.tool.parent.iterdir()) == ["yup"]

    def test_self_update_takes_the_release_it_is_given(self):
        assert self.update("--to", "v9.0.0")["data"]["to"] == "9.0.0"
        assert self.version() == "yup 9.0.0"

    def test_self_update_changes_nothing_when_there_is_nothing_to_take(self):
        current = self.version()
        self.make_release("latest/download", current.removeprefix("yup "))
        assert self.run_tool("self", "update", env=self.environment).stdout == f"{current} is the latest release\n"

        assert self.update("--to", "8.0.0", exit_code=10)["error"]["code"] == "not_found"
        assert self.update("--to", "newest", exit_code=2)["error"]["code"] == "usage"
        assert self.update("--offline", exit_code=5)["error"]["code"] == "network"

        self.make_release("latest/download", "9.9.9", platforms=["plan9-mips"])
        assert self.update(exit_code=10)["error"]["message"] == f"yup 9.9.9 has no binary for {self.platform}"
        assert self.version() == current

    def test_self_update_refuses_an_archive_that_is_not_the_one_published(self):
        current = self.version()
        archive = self.root / f"releases/download/v9.9.9/yup-{self.platform}.tar.gz"
        archive.write_bytes(archive.read_bytes() + b"more")

        error = self.update(exit_code=6)["error"]
        assert error["code"] == "integrity"
        assert "is not what was published" in error["message"]
        assert (self.version(), sorted(file.name for file in self.tool.parent.iterdir())) == (current, ["yup"])

