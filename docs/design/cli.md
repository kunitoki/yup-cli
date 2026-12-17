# Command line interface (v1)

`yup` is one self-contained binary. It manages the manifest and the lock of a
project ([manifest-and-lock.md](manifest-and-lock.md)), talks to the registry and
wraps CMake. It is written to be driven by people and by programs alike.

## Principles

- **Same result for people and programs.** Every command has a `--json` output
  with a stable shape. Results go to stdout, progress and diagnostics to stderr.
- **Never blocks.** A prompt appears only on a terminal. Everything a prompt
  asks for has an option.
- **Says what it will do.** Commands that change files or the network take
  `--dry-run`.
- **Idempotent.** Running a command twice gives the same state and exit code.
- **Stable contracts.** Exit codes, error codes and JSON shapes only change with
  the major version of the CLI.

## Global options

They can be given before or after the command.

| Option | Meaning |
| --- | --- |
| `--json` | Print one JSON document on stdout instead of text. |
| `--directory <dir>`, `-C <dir>` | Run as if started in that folder. |
| `--quiet`, `-q` | Only print results and errors. |
| `--verbose`, `-v` | Print what is run and fetched, a line each, on stderr. |
| `--color <auto\|always\|never>` | Colors on stderr and stdout. `auto` uses them on a terminal. |
| `--no-input` | Never prompt. |
| `--offline` | Never use the network: only caches and what is already fetched. |
| `--help`, `-h` | Help for the command. |
| `--version`, `-V` | Same as `yup version`. |

The project is found by walking up from the working folder to the first
`yup.yaml`.

## Environment

| Variable | Meaning |
| --- | --- |
| `YUP_HOME` | Caches and configuration. Defaults to `~/.yup`. |
| `YUP_REGISTRY` | Base URL of the default registry index, or the folder of one. |
| `YUP_RELEASES` | Where the releases of the tool are, instead of `https://github.com/kunitoki/yup-cli/releases`: for `yup self update` and the install scripts. |
| `YUP_REPOSITORY` | The git repository the releases of the framework come from, instead of `https://github.com/kunitoki/yup.git`. |
| `YUP_TEMPLATE_REPOSITORY` | The git repository `yup new` takes its templates from, instead of `https://github.com/kunitoki/yup-template.git`. |
| `YUP_OFFLINE` | `1` is `--offline`. |
| `YUP_NO_INPUT`, `CI` | Set is `--no-input`. |
| `NO_COLOR` | Set is `--color never`. |
| `YUP_GIT`, `YUP_GH`, `YUP_CMAKE` | The `git`, `gh` and `cmake` executables to run. `ctest` is the one next to `cmake`. |
| `YUP_GH_*` | Nonempty values override the corresponding `GH_*` variables for `yup` and all its subprocesses, including Git credential helpers and build tools. Empty or missing overrides leave inherited values unchanged. |

`YUP_HOME` holds `cache/git` (bare clones, shared by every project),
`cache/index` (registry indexes with their ETags) and `cache/templates`.

## Prompts

A command prompts only when stdin and stdout are terminals and none of `--json`,
`--no-input`, `YUP_NO_INPUT` and `CI` is given. Otherwise a missing value is a
`usage` error that names the option to pass.

## Progress

What takes time is git and the network: fetching the framework and the modules,
listing releases, reading a registry, downloading a release of the tool.

- **On a terminal**, the step a command is at is one line of stderr, redrawn
  while it lasts with how far it is and, after a few seconds, how long it has
  lasted, then erased: nothing of it is left once the command ends.

  ```
  / Fetching github.com/kunitoki/yup at 7ba2d41: Receiving objects: 45% (8s)
  ```

- **Anywhere else, nothing.** The line is only drawn when stderr is a terminal
  and none of `--json`, `--quiet`, `--no-input`, `YUP_NO_INPUT`, `CI` and
  `TERM=dumb` is given: a program, an agent or a CI log never gets it, and
  stdout never does.
- **`--verbose`** prints each step as a line of stderr instead, on a terminal
  or not, for a log that tells what was fetched.

## Exit codes

One error code per exit code.

| Exit | Error code | Meaning |
| --- | --- | --- |
| 0 | - | Success. |
| 1 | `internal` | A bug in the CLI, or a failure with no better code. |
| 2 | `usage` | Unknown command or option, missing or invalid argument. |
| 3 | `manifest_invalid` | `yup.yaml` or `yup.lock` is missing, unreadable or invalid. |
| 4 | `resolution_failed` | No set of versions satisfies the manifest. |
| 5 | `network` | A registry or a repository cannot be reached, or `--offline` lacks what is needed. |
| 6 | `integrity` | A commit or a tree hash is not the locked one. |
| 7 | `lock_stale` | The lock does not match the manifest and `--locked` forbids changing it. |
| 8 | `toolchain_missing` | `git`, `cmake`, a compiler or an SDK is missing. |
| 9 | `build_failed` | CMake, the build or the tests failed. |
| 10 | `not_found` | A module, version, template or project does not exist. |
| 11 | `auth` | Missing or refused credentials. |
| 12 | `validation_failed` | `module check` or `registry validate` found errors. |

## JSON output

With `--json` a command prints exactly one JSON document followed by a newline,
whether it succeeds or fails. Schema:
[`cli-output-v1.schema.json`](../../schemas/cli-output-v1.schema.json).

```json
{
  "schema": "yup.cli/1",
  "command": "add",
  "ok": true,
  "data": { "added": [{ "name": "acme_knobs", "version": "0.4.2" }] },
  "warnings": [],
  "error": null
}
```

```json
{
  "schema": "yup.cli/1",
  "command": "add",
  "ok": false,
  "data": null,
  "warnings": [],
  "error": {
    "code": "not_found",
    "exit": 10,
    "message": "no module named 'acme_knob' in the registry",
    "hint": "did you mean 'acme_knobs'?"
  }
}
```

| Key | Meaning |
| --- | --- |
| `schema` | `yup.cli/1`. The number changes with an incompatible change of the envelope. |
| `command` | The command that ran, such as `module new`. Empty when none was recognised. |
| `ok` | Whether it succeeded. The exit code is `0` exactly when it is `true`. |
| `data` | The result, an object. `null` on failure. |
| `warnings` | A list of `{ "code", "message" }`. |
| `error` | `null` on success. Otherwise `code` and `exit` from the table above, a `message`, and optionally a `hint` and `details`. A failure that finds several things wrong lists them in `details.problems`. |

Without `--json`, an error is printed on stderr as `error: <message>`, followed
by its problems, one per line, and by `hint: <hint>`.

`yup schema output` prints the schema of this document, and `yup schema` lists
the schemas of the other formats.

## Commands

### Project

| Command | Does |
| --- | --- |
| `yup new <name>` | Creates a project in `./<name>` from a template, pins the framework, writes the manifest, the lock and the bootstrap. |
| `yup init` | Adds a manifest, a lock and the bootstrap to an existing CMake project. |
| `yup add <module>[@<range>]...` | Adds dependencies, resolves and fetches them. |
| `yup remove <module>...` | Removes dependencies, and the packages nothing needs any more. |
| `yup update [<name>...]` | Moves locked versions to the newest the manifest allows. `yup update yup` moves the framework. |
| `yup sync` | Makes the lock, `.yup/` and the bootstrap match the manifest. |
| `yup list` | Lists the framework and every package with its version and source. |
| `yup tree` | Shows the dependency graph as a tree. |
| `yup graph` | Prints the dependency graph in the DOT language of Graphviz. |
| `yup why <module>` | Shows what requires a module, and with which ranges. |
| `yup outdated` | Lists newer versions, allowed by the manifest or not. |
| `yup vendor` | Copies the locked packages into the project, so that it builds offline. |

Options:

- `new`: `--template <name\|url\|path>`, `--variant <name>`, `--yup <range\|path>`,
  `--dir <dir>`, `--company`, `--bundle-id`, `--description`, `--no-git`, `--no-sync`.
  A project that can't be locked is not created.
- `add`: `--git <url>` with `--rev`, `--tag` or `--branch`, and `--subdir`; `--path <dir>`;
  `--registry <name>`; `--group <name>`. A registry module added without a range is
  written with the caret range of the version found, `^0.4.2`, as cargo does.
- `update`: takes `yup`, dependencies and what they need.
- `outdated`: for the framework and each registry module, `locked`, `wanted` (what
  `yup update` would take) and `latest`. It changes nothing.
- `remove`: `--group <name>`.
- `sync`: `--locked` fails with `lock_stale` instead of changing the lock, for CI;
  `--verify` hashes every fetched package again. With `--dry-run` the lock and the
  bootstrap stay as they are, but what is missing is still fetched into `.yup`,
  which is a cache.
- `graph`: `--output <file>` writes the graph to a file instead of printing it.

`yup graph` has the project, its packages with their versions, and the modules
of the framework in one cluster, down to the third-party modules they need.
Dependencies of a group are dashed and labelled with the group. With `--json`
the same graph comes as `nodes` and `edges`, next to the `dot` text.

```sh
yup graph | dot -Tsvg -o modules.svg
```
- `new`, `init`, `add`, `remove`, `update`, `sync`, `vendor`: `--dry-run`.

### Metadata

| Command | Does |
| --- | --- |
| `yup metadata` | Prints the whole resolved project: manifest, lock and the folders in use. |
| `yup get <key>` | Prints one value, with a dotted key such as `project.version`. |
| `yup set <key> <value>` | Changes one value of the manifest and refreshes the lock. |

### Registry

| Command | Does |
| --- | --- |
| `yup search [<word>...]` | Searches names, summaries and keywords: every word has to be there. `--category`, `--platform`, `--limit` (20). |
| `yup info <module>[@<version>]` | Shows a module: versions, framework range, platforms, dependencies, links. |
| `yup registry validate [<dir>]` | Checks a registry checkout: its files, then the sources of its versions. `--base <ref>` also checks the change since that ref, and `--author <login>` tells whether who makes it owns what it changes. |
| `yup registry build-index [<dir>] --output <dir>` | Writes the static index of a registry. `--builds <dir>`, `--repository <url>`, `--name <name>`, `--website <url>`. |
| `yup registry builds [<dir>]` | Lists the builds that have no result: the newest version of each module, on each of its platforms, with the oldest and the newest release of YUP it supports. `--builds <dir>` is where the results are, `--all` lists the builds that have one too. |
| `yup registry record [<dir>]` | Writes the result of a build in `builds/<name>/<version>.json`: `--module`, `--module-version`, `--platform`, `--yup`, `--result <ok\|failed>`, and `--run <url>`, `--date <date>`, `--builds <dir>`. |

### Modules

| Command | Does |
| --- | --- |
| `yup module new <name>` | Creates a module folder: master header with its declaration, source, manifest, README and, for ISC, the license. `--dir`, `--summary`, `--license`, `--yup`, `--holder`. |
| `yup module check [<dir>]` | Checks that a module is ready to be published: layout, declaration, manifest, license, files and CMake file. Tells its tree hash. |
| `yup publish [<dir>]` | Writes the registry entry of the current version and opens the pull request. `--hosted` puts the sources in the registry. `--dry-run` prints the files instead. |
| `yup yank <module>@<version>` | Opens the pull request that yanks a version. `--reason <text>`, `--undo`. |

`publish` checks the module as `module check` does, then writes `module.yaml`,
the version file, the README and the images, and the vendor file when the
vendor is new (`--owner <login>`, `--vendor-name <name>`). Without `--hosted`
the sources are the commit of the module folder, which has to be committed and
pushed to a remote `origin` reachable over https. A version that is in the
registry is never written again.

From a registry checkout, `yup module new acme_delay --dir hosted` creates a
module in place. `yup publish hosted/acme_delay --hosted --registry-dir .`
writes only its registry entries, leaving the module intact. Supply `--owner`
for a new vendor. Include both directories in the pull request.

A pull request is not a publication: the registry checks it and builds the
module, then one of its maintainers approves it, for every version.

Both commands use `gh` to look up your account on the registry's GitHub host.
If you own the repository, they push a new branch there without force-pushing.
Otherwise they fork the repository and push the branch to your fork. Both paths
use a clone in `YUP_HOME/cache/publish` and run `gh pr create` to open the pull
request. `YUP_GH` is the `gh` to run.

Setting the host alone does not change the token. To use a token with permission
to fork the registry without changing `GH_TOKEN` in your shell:

```sh
YUP_GH_HOST=github.com YUP_GH_TOKEN="${MARKETPLACE_TOKEN:?}" yup publish bullet3 --hosted
```

With `--registry-dir <checkout>` they write the change in a checkout of the
registry and stop there, for a pull request made by hand: this needs no `gh`.
`yup registry validate <checkout> --base origin/main` then tells what the
registry will say of it.

### Build

Thin wrappers over CMake, for one command that works on every platform. A project
never needs them: `cmake` on its own builds it.

| Command | Does |
| --- | --- |
| `yup configure` | Runs `sync --locked`, then configures into `build/<platform>`. `--platform`, `--generator`, `--config`, and CMake arguments after `--`. |
| `yup build` | Builds. `--config <name>`, `--target <name>`, and arguments of the build tool after `--`. Configures first when needed. |
| `yup run [<target>]` | Builds a program of the project and runs it, with its arguments after `--`. |
| `yup test [<module-dir>]` | Tests the project, or builds a temporary consumer of one module using its YUP range. `tests/*.cpp` form one executable; without them it includes the module header in a smoke test. Direct and transitive `yup_gui` dependencies select `TARGET_CONSOLE OFF`. Tests provide `main()` in either mode. Pass CTest arguments after `--`. |
| `yup clean` | Removes `build/`, or `build/<platform>` with `--platform`. `--all` also removes `.yup/`. `--dry-run`. |
| `yup doctor` | Checks CMake, git, a compiler and the optional tools (Ninja, Xcode, Emscripten, the Android NDK, `gh`), and says how to get what is missing. |

- `<platform>` is the name of a folder of `build/`: `mac`, `win` or `linux` for
  the machine, unless `--platform` names another. The wrappers do not cross
  compile by themselves: a toolchain is given to `yup configure` after `--`,
  with a `--platform` of its own.
- A lock that is not the one of the manifest stops `configure` with
  `lock_stale`: `yup sync` is what changes a lock.
- The configuration is `Debug` unless `--config` names another. A generator
  that builds one configuration is configured again when another is asked for,
  and with make what was built for the other one is removed: make tells what
  to build again by times of one second.
- What CMake, the build tool and CTest print goes to stderr as they run. With
  `--quiet` it is only shown when they fail. A failure of any of them is
  `build_failed`.
- `yup run` finds the programs of the project through the file API of CMake:
  the executables of the project itself, not those of the framework nor of its
  packages. With several, it takes the target to run. What the program prints
  goes to stdout, or to stderr with `--json`, and **the exit code of `yup run`
  is the one of the program**: with `--json`, `data.exitCode` tells it too.
- What follows `--` is never read as an option of the tool, so that
  `yup run -- --json -v` gives both to the program.

### Tool

| Command | Does |
| --- | --- |
| `yup help [<command>]` | Usage. With `--json`, the whole command tree, the global options and the exit codes. |
| `yup version` | The version of the CLI. |
| `yup schema [<name>]` | Prints a JSON Schema: `manifest`, `lock`, `output`, `template`, and those of the registry and of the index. Without a name, lists them. |
| `yup completions <shell>` | Prints a completion script for `bash`, `zsh`, `fish` or `powershell`: the commands, their options, and the names `help`, `schema` and `completions` take. |
| `yup mcp` | Serves the commands as MCP tools over stdio. |
| `yup self update` | Replaces the binary with the latest release, after checking its checksum. `--to <version>` takes another release, `--dry-run` tells which. |
| `yup cache dir`, `yup cache clean` | Shows `YUP_HOME/cache` and its size, or removes it: all of it comes back from the network. `--dry-run`. |

## For agents

- `yup help --json` describes every command, option and exit code, so a program
  learns the tool without parsing help text.
- `yup metadata --json` gives the state of a project in one call.
- `yup mcp` exposes each command as a tool named after it (`yup_add`,
  `yup_module_check`), but `mcp`, `help`, `completions` and `self update`.
  - A tool takes the options of its command by their names (`dry-run`, `git`),
    `arguments` for what follows the name of the command, `passedOn` for what
    follows `--`, and `directory` and `offline` for the global options.
  - Its result is the JSON document above, as text and as structured content,
    and it is an error when `ok` is `false`. What CMake, the compiler and the
    program of `yup run` printed follows as a second text, cut to its last
    32 KB.
  - Each call is another process of the tool, so calls share neither a
    working folder nor an output. A build takes the time it takes: the
    timeout is the one of the client.
  - A tool that changes nothing says so in its description.
- `yup new` writes an `AGENTS.md` in the project that explains this workflow,
  unless the template has its own.

## Templates

`yup new` copies a template and fills it in. A template is a real, buildable
project with a `template.yaml` at its root. Schema:
[`template-v1.schema.json`](../../schemas/template-v1.schema.json).

```yaml
template: 1

variants:
  app-plugin:
    summary: A standalone application and an audio plugin from one source tree
    default: true
  app:
    summary: A standalone application
    exclude: [source/plugin, tests/test_Plugin*.cpp]
    remove: [plugin]
  plugin:
    summary: An audio plugin
    exclude: [source/app]
    remove: [app]

exclude: [template.yaml, .github/workflows/template.yml]

replace:
  - from: YupTemplate
    to: "{project.name}"
  - from: YUP Template
    to: "{custom.productName}"
```

| Key | Meaning |
| --- | --- |
| `template` | Format version, `1`. |
| `variants` | What `--template <name>` selects. Each has a `summary`, and optionally `root` (the folder to copy, the repository root by default), `exclude` (globs not copied), `remove` (manifest sections dropped) and `default`. |
| `exclude` | Globs never copied, for every variant. |
| `set` | Values of the new manifest made from others, such as `app.bundleId: "{project.bundleId}.app"`. They are written in order, after the options of `yup new`, and those of a section the variant removes are left out. |
| `replace` | Literal strings replaced in the text files that were copied. `{section.key}` is a value of the new manifest. |

Since the manifest holds the metadata, creating a project is: copy the variant,
write the values given on the command line into its `yup.yaml`, replace the
strings, then `yup sync`.

- `--template <name>` takes the variant from `https://github.com/kunitoki/yup-template.git`,
  at the branch `yup-<major>` when `--yup` tells the framework to pin, or at the
  default branch when it does not or when there is no such branch.
- `--template <url>[#<ref>]` and `--template <path>` take it from any repository
  or folder, at a branch or a tag, with `--variant <name>` to choose one.
- Without `--variant`, the variant is the one marked `default`, or the first.
- The project starts at version `0.1.0`. `yup.lock`, `.git`, `.yup`, `build` and
  `template.yaml` are never copied, and only UTF-8 text files have their strings
  replaced.
