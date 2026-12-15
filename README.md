<p align="center">
  <img src="assets/logo.png" alt="YUP CLI" width="160" height="160">
</p>

<h1 align="center">YUP Command Line Tooling</h1>

<p align="center">
  <a href="https://github.com/kunitoki/yup-cli/actions/workflows/build.yml"><img src="https://github.com/kunitoki/yup-cli/actions/workflows/build.yml/badge.svg" alt="CI"></a>
</p>

The command line tool of [YUP](https://github.com/kunitoki/yup): it creates and
manages YUP projects and their modules, cargo style.

```sh
yup new MySynth --template plugin     # a project, with the framework pinned
yup add acme_knobs                    # a module from the marketplace
yup build
```

It is one self-contained binary, written in C++ on YUP itself, and built to be
driven by people and by programs: every command has a `--json` output, stable
exit codes, and no prompt nor progress line unless it runs on a terminal.

The rule that keeps it simple: **the CLI resolves, CMake builds.** `yup` turns
`yup.yaml` into a pinned `yup.lock`, and one CMake file committed in the project
builds from that lock. A fresh clone builds with only CMake and git.

## Installing

On macOS and Linux:

```sh
curl -fsSL https://raw.githubusercontent.com/kunitoki/yup-cli/main/install.sh | sh
```

On Windows, in PowerShell:

```powershell
irm https://raw.githubusercontent.com/kunitoki/yup-cli/main/install.ps1 | iex
```

Both download the binary of the latest release for the machine, check it
against the checksums of the release and put it in `~/.yup/bin`.
`YUP_VERSION` takes another release and `YUP_INSTALL_DIR` another folder.
`yup self update` moves an installed tool to the latest release.

### Completions and agents

`yup completions <shell>` prints the script that completes the commands and
their options:

```sh
eval "$(yup completions bash)"                                 # in ~/.bashrc
source <(yup completions zsh)                                  # in ~/.zshrc, after compinit
yup completions fish > ~/.config/fish/completions/yup.fish
yup completions powershell | Out-String | Invoke-Expression    # in $PROFILE
```

`yup mcp` serves the commands as tools of the
[Model Context Protocol](https://modelcontextprotocol.io) on its standard input
and output: an agent is given the command `yup mcp` as a server, and gets
`yup_add`, `yup_build`, `yup_metadata` and the others, each answering with the
JSON document of its command.

## Releasing

The version of the tool is the one of the `VERSION` file, and nowhere else:
`just bump 0.2.0` changes it. A release is made by committing that file and
pushing the tag `v<version>`: the `Release` workflow builds the binaries for macOS
(universal), Linux and Windows (x64 and arm64), attests where they were built
and publishes them with `checksums.txt` and `release.json`.

## Status

Early, and released. Projects, templates, the registry tools and the
[marketplace](https://kunitoki.github.io/yup-marketplace/) work; the marketplace
has no module yet:

| Area | State |
| --- | --- |
| Formats: manifest, lock, registry, index, output | Specified, with schemas and checked examples |
| `help`, `version`, global options, `--json`, exit codes | Implemented |
| Versions and ranges, module declarations, hashes, manifest, lock, `module check` | Implemented |
| Git fetching, the package store and `cmake/yup_bootstrap.cmake` | Implemented |
| Projects: `new`, `init`, `add`, `remove`, `set`, `update`, `sync`, `list`, `tree`, `graph`, `metadata`, `get` | Implemented |
| Registry: `registry validate` and `registry build-index` | Implemented |
| Registry modules in projects: the resolver and the index over HTTP with a cache, `search`, `info`, `outdated`, `why` | Implemented |
| Releases for macOS, Linux and Windows, the install scripts and `self update` | Implemented |
| Publishing: `module new`, `publish`, `yank` | Implemented; no module was published with them yet |
| Build wrappers: `configure`, `build`, `run`, `test`, `clean`, `doctor` | Implemented, for the machine they run on |
| For programs and shells: `mcp`, `schema`, `completions`, and `cache` | Implemented |

## Design

- [Manifest and lock](docs/design/manifest-and-lock.md) - `yup.yaml`, `yup.lock`,
  version ranges, hashes and the CMake bootstrap.
- [Command line interface](docs/design/cli.md) - commands, global options, JSON
  output, exit codes and templates.
- [Modules with CMake support](docs/design/module-cmake.md) - how a module
  brings CMake functions, build steps and host tools with it.
- [Registry and index](docs/design/registry-and-index.md) - what
  [yup-marketplace](https://github.com/kunitoki/yup-marketplace) holds, its rules
  and the static index generated from it.

[`schemas/`](schemas) has a JSON Schema for every format and [`examples/`](examples)
one or more documents for each.

## Building

Needs CMake 3.31 or later, a C++20 compiler, git and [`just`](https://github.com/casey/just).
The command line tests are run by [pytest](https://docs.pytest.org), in parallel,
through [`uv`](https://docs.astral.sh/uv/), which fetches what `tests/requirements.txt` lists.

```sh
just build      # fetches YUP at the pinned commit and builds build/yup
just test       # builds, then runs the unit tests and tests/test_cli.py against the binary
just test_cli -k resolver   # only the command line tests, with the arguments of pytest
just check      # checks the schemas against the examples
just run help
```

`YUP_PATH=../yup just build` builds with a local checkout of YUP instead of
fetching it. The pinned commit is `YUP_CLI_YUP_COMMIT` in `CMakeLists.txt`.

## Layout

```
source/         the tool: a static library compiled once, linked by the binary (main.cpp) and by the unit tests
tests/          unit tests (tests/unit) and command line tests, run against the built binary
docs/design/    the specifications
schemas/        JSON Schemas of the formats
examples/       documents in each format, checked against the schemas
tools/          scripts used while developing
```

## License

ISC, like YUP. See [LICENSE](LICENSE).
