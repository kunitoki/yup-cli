# Manifest and lock formats (v1)

A YUP project is described by two files at its root:

- `yup.yaml` - the manifest. Written by people, edited by the CLI on request.
- `yup.lock` - the lock. Written only by the CLI, read by `cmake/yup_bootstrap.cmake`.

The CLI resolves the manifest into the lock. CMake builds from the lock alone, so
a fresh clone builds with only CMake and git.

Schemas: [`yup-manifest-v1.schema.json`](../../schemas/yup-manifest-v1.schema.json),
[`yup-lock-v1.schema.json`](../../schemas/yup-lock-v1.schema.json). Examples are in
[`examples/`](../../examples).

## Manifest: `yup.yaml`

YAML, parsed with the core schema. A manifest describes either a project or a
module: exactly one of `project` and `module` is present.

```yaml
manifest: 1

project:
  name: Retrace
  version: 1.2.0
  description: A spectral FM synthesiser
  company: My Company
  bundleId: com.mycompany.retrace
  url: https://example.com
  email: support@example.com

plugin:
  name: Retrace Synth
  code: Rtrc
  manufacturerCode: Myco
  formats: [clap, vst3, au, lv2, standalone]

yup:
  version: ^2.0

dependencies:
  yup_gui:
  yup_audio_processors:
  acme_knobs: ^0.4
  acme_meters: { git: https://github.com/acme/meters.git, tag: v1.1.0, subdir: acme_meters }
  my_widgets: { path: ../my_widgets }
```

### Top level keys

| Key | Required | Meaning |
| --- | --- | --- |
| `manifest` | yes | Format version, the integer `1`. |
| `project` | one of the two | Metadata of an application or plugin project. |
| `module` | one of the two | Metadata of a module, see [Module manifests](#module-manifests). |
| `app`, `plugin`, `custom` | no | Product sections, exported to CMake. Projects only. |
| `yup` | yes | The framework requirement. |
| `dependencies` | no | The modules the project or module uses. |
| `groups` | no | Named sets of extra dependencies, such as `test`. |
| `registries` | no | Extra or replacement registries. |

Any other top level key is an error, so that a misspelled `dependencies` is
caught instead of ignored.

### `project`

| Key | Required | Meaning |
| --- | --- | --- |
| `name` | yes | CMake project name and target prefix: `[A-Za-z][A-Za-z0-9_]*`. |
| `version` | yes | Full semantic version, `MAJOR.MINOR.PATCH`. |
| `description`, `company`, `bundleId`, `url`, `email` | no | Free text. |

### Product sections: `app`, `plugin`, `custom`

Free-form values a build reads: product names, four character codes, plugin
formats, installer ids. `app` and `plugin` hold what belongs to each product,
`custom` anything else.

- Keys are camelCase: `[a-z][A-Za-z0-9]*`.
- Values are strings, numbers, booleans, or lists of those. No nested mappings.

### Export to CMake

Every key of `project` and of the product sections becomes a CMake variable,
named `YUP_<SECTION>_<KEY>` with the key turned from camelCase into upper snake
case:

| Manifest | CMake |
| --- | --- |
| `project.name` | `YUP_PROJECT_NAME` |
| `project.bundleId` | `YUP_PROJECT_BUNDLE_ID` |
| `plugin.manufacturerCode` | `YUP_PLUGIN_MANUFACTURER_CODE` |
| `plugin.formats: [clap, vst3]` | `YUP_PLUGIN_FORMATS` = `clap;vst3` |
| `custom.copyAfterBuild: true` | `YUP_CUSTOM_COPY_AFTER_BUILD` = `ON` |

A `_` is inserted before each uppercase letter that follows a lowercase letter
or a digit, then the name is uppercased.

### `yup`

The framework the project builds with. Exactly one of:

| Form | Meaning |
| --- | --- |
| `version: <range>` | A release of `https://github.com/kunitoki/yup.git`: the newest tag `v<version>` matching the range. |
| `git: <url>` with one of `rev`, `tag`, `branch` | A fork or an unreleased commit. `rev` is a full commit id. Without a ref, the default branch. |
| `path: <dir>` | A local checkout, relative to the manifest. Never fetched nor pinned. |

Releases are found with `git ls-remote --tags`, so no registry is needed to pin
the framework.

### `dependencies`

A mapping from module name to where it comes from:

| Value | Source |
| --- | --- |
| empty | A module of the pinned framework (`yup_*` and its bundled third-party modules), or the newest compatible version of a registry module. |
| `<range>` | A registry module in that version range. |
| `{ version: <range>, registry: <name> }` | The same, from a named registry. |
| `{ git: <url>, rev \| tag \| branch: <ref>, subdir: <dir> }` | A module folder of a git repository. `subdir` defaults to the repository root. |
| `{ path: <dir> }` | A local module folder, relative to the manifest. |

- A name the pinned framework provides is always the framework's module: giving
  it a version or a source is an error.
- The last component of `subdir` and `path` must be the module name, as
  `yup_add_module` requires.
- Version ranges are strings. YAML reads `0.4` as a number, so write `"0.4"` or
  `^0.4`: a number is rejected with that hint.

### Version ranges

Versions are `MAJOR.MINOR.PATCH` with an optional `-prerelease`. Ranges follow
cargo:

| Range | Matches |
| --- | --- |
| `1.2.3`, `^1.2.3` | `>=1.2.3, <2.0.0` |
| `^0.4`, `"0.4"` | `>=0.4.0, <0.5.0` |
| `^0.0.3` | `>=0.0.3, <0.0.4` |
| `~1.2.3` | `>=1.2.3, <1.3.0` |
| `=1.2.3` | exactly `1.2.3` |
| `>=1.2, <1.8` | comparators `=`, `>`, `>=`, `<`, `<=` joined by commas, all of which must hold |
| `*`, `1.*` | any version, any `1.x` |

A pre-release only matches a range that names a pre-release of the same
`MAJOR.MINOR.PATCH`.

### `groups`

```yaml
groups:
  test:
    acme_testing: ^1.0
```

Each group is a `dependencies` mapping. All groups are resolved and locked
together with the main dependencies, so a module has one version across them.
Group `test` is exported as `YUP_PROJECT_MODULES_TEST`.

### `registries`

```yaml
registries:
  company: https://packages.example.com/index/v1/
```

A mapping from name to the base URL of an index, or to the folder of one.
`default` is the YUP marketplace and can be replaced, for a mirror. A URL
starting with `git+` is cloned with git instead of read over HTTPS, which is how
a private registry reuses the git credentials of the machine (not implemented
yet).

### Module manifests

A module keeps a `yup.yaml` in its folder, next to `<name>.h`. The
`BEGIN_YUP_MODULE_DECLARATION` block stays what the build reads. The manifest
adds what the declaration cannot say: the version ranges of its dependencies,
the framework versions it supports and how it is presented.

```yaml
manifest: 1

module:
  summary: Rotary knobs and faders with skeuomorphic and flat looks
  categories: [widgets]
  keywords: [knob, fader, slider]
  platforms: [mac, windows, linux, ios, android, wasm]
  repository: https://github.com/acme/yup-knobs
  images:
    icon: docs/icon.png
    cover: docs/cover.jpg

yup:
  version: ">=2.0, <4"

dependencies:
  yup_gui:
  acme_core: ^1.0
```

| Key of `module` | Required | Meaning |
| --- | --- | --- |
| `summary` | yes | One line, at most 120 characters. |
| `categories` | yes | One to three of: `audio`, `dsp`, `midi`, `plugins`, `graphics`, `gui`, `widgets`, `3d`, `data`, `network`, `scripting`, `ai`, `platform`, `utilities`. |
| `keywords` | no | Up to ten search words. |
| `platforms` | yes | The platforms the module supports: `mac`, `ios`, `windows`, `linux`, `android`, `wasm`. |
| `homepage`, `repository`, `documentation` | no | Links. |
| `readme` | no | Path of the long description, `README.md` by default. |
| `images` | no | `icon` (square PNG), `cover` (JPG or PNG) and `screenshots` (a list), relative to the module folder. |
| `cmake` | no | The CMake file of a module that brings CMake functions with it, see [Modules with CMake support](module-cmake.md). |
| `example` | with `cmake` | A folder with a `CMakeLists.txt` that uses the module, built by the registry checks. |

Rules that `yup module check` enforces:

- Name, vendor, version and license come from the declaration. The version is a
  full `MAJOR.MINOR.PATCH`.
- `yup` is a `version` range: the framework versions the module supports.
- The names in `dependencies` are exactly the `dependencies` of the declaration,
  platform specific ones included (`linuxDeps`, `appleDeps` and so on).
- `optionalDeps` of the declaration are not dependencies: a project adds them
  itself to turn the feature on.

A dependency fetched from git or from a path that has no `yup.yaml` is taken
with the dependency names of its declaration, in any version.

A module folder has no lock of its own, since everything in it is part of its
tree hash. A module is built and tested from a project that depends on it by
`path`.

### Editing by the CLI

`yup add`, `yup remove` and `yup set` change single lines, so comments, order
and layout are kept. A manifest the CLI cannot edit in place (for instance
`dependencies` written as one flow mapping) is rewritten whole, with a warning
that its comments are lost.

## Resolution

- A build holds one version of a module, because target names, include paths
  and `YUP_MODULE_AVAILABLE_<name>` are global. The resolver picks one version
  per name: the newest that satisfies every requirer, backtracking on conflict.
  A conflict names both requirers and their ranges.
- A version is a candidate only if the pinned framework is in its `yup` range.
- Dependencies of a module are the union over all platforms, so the lock is the
  same on every machine.
- Yanked versions are never chosen. One already in the lock stays, with a
  warning.
- With an existing lock, locked versions are kept when they still satisfy the
  manifest: a release still in its range, a branch that is still the one asked
  for. `yup update` is what moves them. A tag or a `rev` is always what the
  manifest says.
- While the manifest is the one the lock was written for, no registry is asked:
  `yup sync` needs no network once everything is fetched.
- A registry module is looked up in the registry of what needs it, then in the
  default one. What a module from a folder or a repository needs, and that
  nothing else provides, comes from the default registry, in any version.
- The sources of a registry module have the version and the tree hash its
  registry tells, or the resolution fails with `integrity`.

## Lock: `yup.lock`

JSON, committed, never edited by hand. Two space indent, one item per line, keys
in the order shown, `packages` sorted by name, LF line endings and a final
newline, so that the same resolution always writes the same bytes. The example
is shortened: [`examples/project/yup.lock`](../../examples/project/yup.lock) is
a lock as the tool writes it.

```json
{
  "lockVersion": 1,
  "generator": "yup 0.1.0",
  "manifestHash": "sha256-...",
  "project": { "name": "Retrace", "version": "1.2.0" },
  "plugin": { "name": "Retrace Synth", "formats": ["clap", "vst3"] },
  "yup": {
    "source": "git",
    "version": "2.0.1",
    "git": "https://github.com/kunitoki/yup.git",
    "commit": "fe799f81288d893f6288d58f4014be97f149fcfa"
  },
  "dependencies": ["yup_gui", "yup_audio_processors", "acme_knobs"],
  "groups": {},
  "packages": [
    {
      "name": "acme_knobs",
      "vendor": "acme",
      "version": "0.4.2",
      "source": "registry",
      "registry": "default",
      "git": "https://github.com/acme/yup-knobs.git",
      "commit": "0123456789abcdef0123456789abcdef01234567",
      "subdir": "acme_knobs",
      "treeHash": "sha256-...",
      "dependencies": ["yup_gui"]
    }
  ]
}
```

| Key | Meaning |
| --- | --- |
| `lockVersion` | Format version, `1`. |
| `generator` | The CLI that wrote the file. |
| `manifestHash` | Hash of the manifest the lock was resolved from, see below. |
| `project`, `app`, `plugin`, `custom` | Copied from the manifest, for CMake and scripts (`jq -r .project.name yup.lock`). |
| `yup` | The pinned framework: `source` is `git` (with `git`, `commit`, `version`) or `path` (with `path`, `version`). |
| `dependencies` | The direct dependencies, in manifest order. They become `YUP_PROJECT_MODULES`. |
| `groups` | The direct dependencies of each group. |
| `packages` | Every module that is not part of the framework, direct or transitive. |

A package has `name`, `vendor`, `version`, `dependencies` (names, sorted) and a
`source`:

| `source` | Extra keys |
| --- | --- |
| `registry` | `registry`, `git`, `commit`, `subdir`, `treeHash` |
| `git` | `git`, `ref`, `commit`, `subdir`, `treeHash` |
| `path` | `path`, relative to the lock with `/` separators |

`commit` is always a full 40 digit commit id. `ref` is the branch or the tag it
was found at, as `refs/heads/main`, `refs/tags/v1.1.0` or `HEAD`, and is left
out for a `rev`. A pin is kept only while the manifest asks for the same
repository and reference, so going from a tag to a branch looks the commit up
again. A framework from `git` has `ref` too. Framework modules are not
packages: the bootstrap checks that the pinned framework has them.

A package that brings CMake functions also has `cmake`, the path of its CMake
file in the module folder. See [Modules with CMake support](module-cmake.md).

### Manifest hash

`sha256-` followed by the SHA-256, in lowercase hex, of the bytes of `yup.yaml`
after replacing every CRLF with LF. The line endings of a checkout therefore do
not matter.

The bootstrap compares it at configure time and stops with "run `yup sync`"
when the manifest changed, so that a build never silently uses stale metadata
or dependencies. `-DYUP_ALLOW_STALE_LOCK=ON` turns the error into a warning.
Any edit of the manifest, a comment included, needs a `yup sync`.

Example: the manifest `manifest: 1` followed by one LF hashes to
`sha256-fb6c22cc6e58f10e93af1f5ca29b1b8d17ce051cf6c3e17a068427d805676a7c`.

### Tree hash

The integrity of a module folder, independent of git and of how it was
transferred. It is the directory hash Go modules use (`h1:`), in hex:

1. List the regular files of the module folder, recursively, as paths relative
   to it with `/` separators. Skip `.git`, `.DS_Store`, `Thumbs.db` and
   `desktop.ini`. A symbolic link is an error, and so is a file or a folder with
   `;`, `[`, `]` or `\` in its name: CMake keeps file names in lists, which those
   characters split or join.
2. Sort the paths by their bytes.
3. For each path write one line: the SHA-256 of the file in lowercase hex, two
   spaces, the path, LF.
4. The tree hash is `sha256-` followed by the SHA-256, in lowercase hex, of
   those lines.

Sources are fetched with `core.autocrlf=false` and `core.eol=lf`, so a file has
the same bytes on every platform.

Example: a module with `acme_gain.h` (`#pragma once` and LF), `LICENSE` (`ISC`
and LF) and `dsp/acme_Gain.h` (`struct Gain {};` and LF) gives the lines

```
4df359b6d20c271d266828f2467c4112ae8186267445b49c4ad2d3e7e53e6136  LICENSE
b3adf106d95b8934f690943f2921308b90be5b766c4c8ba250c792de56400201  acme_gain.h
52b10c77839fbc08fa719d80c8bd9390be0fda2a538d39452da6d353e4dc5835  dsp/acme_Gain.h
```

and the tree hash
`sha256-16239d28de553b1f03f1cf8aa46ee3b96e253f6bb3e521999f523ef9edd75e8b`.

The framework itself is pinned by its commit only: git already verifies the
objects of a clone, and hashing its whole tree at configure time would be slow.

## Project layout

```
yup.yaml                    manifest
yup.lock                    lock
cmake/yup_bootstrap.cmake   written by the CLI, committed
.yup/                       fetched sources, never committed
  yup/                      the framework at the locked commit
  packages/<name>/          one module folder per package
  packages/<name>.json      the commit and tree hash that folder was fetched at
```

The CLI and the bootstrap write a `.gitignore` containing `*` inside `.yup/`, so
the project does not have to ignore it.

## CMake bootstrap

`cmake/yup_bootstrap.cmake` is the only reader of the lock at build time. A
project uses it in two steps:

```cmake
cmake_minimum_required (VERSION 3.31)

include (cmake/yup_bootstrap.cmake)          # reads yup.lock, sets the YUP_* variables

project (${YUP_PROJECT_NAME} VERSION ${YUP_PROJECT_VERSION})

yup_bootstrap_dependencies()                 # the framework and every package

yup_standalone_app (
    TARGET_NAME ${YUP_PROJECT_NAME}
    TARGET_VERSION ${YUP_PROJECT_VERSION}
    MODULES ${YUP_PROJECT_MODULES})
```

Including it:

1. Reads `yup.lock` with `string (JSON ...)`.
2. Checks the manifest hash.
3. Sets the exported variables and `YUP_PROJECT_MODULES`.

`yup_bootstrap_dependencies()`:

1. Enables the Objective-C languages on Apple platforms, which the modules of
   YUP need and only the project can enable for its own targets. With a
   generator that builds one configuration (Makefiles, Ninja), it sets
   `CMAKE_BUILD_TYPE` to `Debug` when none was given, so that a plain
   `cmake -B build` builds: without a configuration the VST3 SDK does not compile.
2. Uses the framework at its `path`, or fetches it into `.yup/yup` at the locked
   commit, then adds it with `add_subdirectory`. A project sets the options of
   YUP before the call: only its examples and tests are turned off by default.
3. For each package: uses its `path`, or fetches the module folder into
   `.yup/packages/<name>` when its stamp does not match the lock, verifies the
   tree hash, then calls `yup_add_module` and aliases it as `<vendor>::<name>`.
   A package is added after the packages it depends on.
4. Fails when a direct dependency is neither a package nor a module of the
   framework.
5. Includes the `cmake` file of each package that has one, dependencies first,
   in the scope of the project.

`YUP_PROJECT_MODULES` holds target names, so a target never changes when
dependencies do.
