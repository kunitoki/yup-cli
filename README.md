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
exit codes and no prompt unless it runs on a terminal.

The rule that keeps it simple: **the CLI resolves, CMake builds.** `yup` turns
`yup.yaml` into a pinned `yup.lock`, and one CMake file committed in the project
builds from that lock. A fresh clone builds with only CMake and git.

## Status

Early. Projects work with a framework and modules that are folders or git
repositories; the registry comes next:

| Area | State |
| --- | --- |
| Formats: manifest, lock, registry, index, output | Specified, with schemas and checked examples |
| `help`, `version`, global options, `--json`, exit codes | Implemented |
| Versions and ranges, module declarations, hashes, manifest, lock, `module check` | Implemented |
| Git fetching, the package store and `cmake/yup_bootstrap.cmake` | Implemented |
| Projects: `new`, `init`, `add`, `remove`, `set`, `update`, `sync`, `list`, `tree`, `graph`, `metadata`, `get` | Implemented |
| Registry: `registry validate` and `registry build-index` | Implemented |
| Registry modules in projects: the resolver and the index over HTTP with a cache, `search`, `info`, `outdated`, `why` | Implemented |
| Releases, install scripts, publishing | Next |
| Build wrappers, `mcp`, `schema` | Later |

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
The tests need [`uv`](https://docs.astral.sh/uv/).

```sh
just build      # fetches YUP at the pinned commit and builds build/yup
just test       # builds, then runs the unit tests and tests/test_cli.py against the binary
just check      # checks the schemas against the examples
just run help
```

`YUP_PATH=../yup just build` builds with a local checkout of YUP instead of
fetching it. The pinned commit is `YUP_CLI_YUP_COMMIT` in `CMakeLists.txt`.

## Layout

```
source/         the tool
tests/          unit tests (tests/unit) and command line tests, run against the built binary
docs/design/    the specifications
schemas/        JSON Schemas of the formats
examples/       documents in each format, checked against the schemas
tools/          scripts used while developing
```

## License

ISC, like YUP. See [LICENSE](LICENSE).
