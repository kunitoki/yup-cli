# Registry and index formats (v1)

A registry is a git repository of module entries, changed only through pull
requests. The YUP marketplace, `kunitoki/yup-marketplace`, is the default one.
From it a static **index** is generated, which is what the CLI and the website
read.

`yup registry validate` and `yup registry build-index` are the one
implementation of both formats, used by the registry CI and by every client.

Schemas are in [`schemas/`](../../schemas): `registry-vendor-v1`,
`registry-module-v1`, `registry-version-v1`, `registry-build-v1`, and
`index-config-v1`, `index-modules-v1`, `index-module-v1`, `index-yup-v1`.
A small registry and its index are in [`examples/registry`](../../examples/registry)
and [`examples/index`](../../examples/index).

## Registry layout

```
registry/
  vendors/<vendor>.yaml             who owns a name prefix
  modules/<name>/
    module.yaml                     how the module is presented
    README.md                       long description, optional
    images/                         icon, cover, screenshots
    versions/<version>.yaml         one file per published version
hosted/<name>/                      the sources of a module kept in the registry
```

Build results are machine written and live on the branch `builds`, never on
`main`:

```
builds/<name>/<version>.json
```

### Names

- A vendor id is `[a-z][a-z0-9]{1,31}`.
- A module name is the vendor id, alone or with an underscore and the rest:
  `acme` or `acme_knobs`. Lowercase letters, digits and underscores, at most 64
  characters. The vendor id makes target names unique and tells who publishes a
  module. A library published as a module can be a vendor of its own, named
  after it: `bullet3`.
- The vendor `yup` is reserved, and so is every name a release of the framework
  provides (`yup_gui`, `zlib`, `libpng`, ...).
- The `vendor` of a module declaration is its vendor id, so that the module is
  linked as `<vendor>::<name>`.

### `vendors/<vendor>.yaml`

```yaml
name: Acme Audio
url: https://acme.example
owners: [octocat, hubot]
```

`owners` are GitHub logins. They can publish every module of the vendor.

### `modules/<name>/module.yaml`

```yaml
name: acme_knobs
summary: Rotary knobs and faders with skeuomorphic and flat looks
categories: [widgets]
keywords: [knob, fader, slider]
repository: https://github.com/acme/yup-knobs
maintainers: [mona]
images:
  icon: images/icon.png
  cover: images/cover.jpg
```

| Key | Required | Meaning |
| --- | --- | --- |
| `name` | yes | The folder name. |
| `summary`, `categories`, `keywords` | yes, yes, no | As in the [module manifest](manifest-and-lock.md#module-manifests). |
| `homepage`, `repository`, `documentation` | no | Links. |
| `maintainers` | no | GitHub logins that can publish versions of this module, besides the owners of its vendor. |
| `images` | no | `icon`, `cover` and `screenshots`, files of `images/`. |
| `deprecated` | no | A message. The module stays installable and is marked on the website. |

Image limits: `icon` is a square PNG of at least 256 pixels and at most 256 KB,
`cover` and up to four `screenshots` are JPG or PNG of at most 512 KB each.

### `modules/<name>/versions/<version>.yaml`

```yaml
version: 0.4.2
source:
  git: https://github.com/acme/yup-knobs.git
  commit: 0123456789abcdef0123456789abcdef01234567
  subdir: acme_knobs
treeHash: sha256-16239d28de553b1f03f1cf8aa46ee3b96e253f6bb3e521999f523ef9edd75e8b
license: MIT
yup: ">=2.0, <4"
dependencies:
  yup_gui:
  acme_core: ^1.0
platforms: [mac, windows, linux]
```

| Key | Required | Meaning |
| --- | --- | --- |
| `version` | yes | The file name, and the `version` of the declaration. |
| `source` | yes | Where the module folder is: `git` (an `https://` URL anyone can fetch), a full `commit` and the `subdir` holding it (`.` for the repository root), or `hosted: true`. |
| `treeHash` | yes | The [tree hash](manifest-and-lock.md#tree-hash) of the module folder. |
| `license` | yes | An SPDX expression, the `license` of the declaration. |
| `yup` | yes | The range of framework versions supported. |
| `dependencies` | no | Names and ranges, as in a manifest. Only framework and registry modules. |
| `platforms` | yes | The platforms supported. |
| `cmake`, `example` | no | The CMake file of the module and the folder that uses it, see [Modules with CMake support](module-cmake.md). `example` is required with `cmake`. |
| `yanked` | no | A reason. See [Yanking](#yanking). |

`yup publish` writes this file from the declaration and the manifest of the
module, and copies `module.yaml`, the README and the images.

`commit` is written between quotes: a commit made of digits alone would be read
as a number. `license` is an expression of the open source licenses in common
use (`MIT`, `Apache-2.0 OR MIT`, `GPL-3.0-or-later WITH ...`), or
`LicenseRef-<name>` for one SPDX does not list.

### Hosted modules

A module can keep its sources in the registry, under `hosted/<name>/`, instead
of in a repository of its author. Its version file says `source: { hosted: true }`.

There is no second way of fetching: when the index is built, a hosted version
becomes a pointer to the registry repository itself, at the commit of `main`
that added the version file, with `subdir: hosted/<name>`. The tree hash is
checked at that commit. Later changes of `hosted/<name>/` belong to later
versions and do not touch the ones already published.

Only the commits of `main` itself count (`git log --first-parent`): for a pull
request merged with its commits, the commit is the merge.

### Yanking

A version is never removed, so that locks keep resolving. Setting `yanked` to a
reason takes it out of new resolutions. A lock that already has it keeps
working, with a warning.

## Rules

`yup registry validate` checks a whole registry: first what its files tell,
then, with git and the network, the releases of the framework and the sources
of every version. `--offline` stops after the files and says so in a warning.

With `--base <ref>` it also checks a change against the state it starts from,
which is the commit the working folder shares with that ref. Only the versions
the change adds have their sources fetched, so a pull request is not failed by
a repository of someone else that went away. `--author <login>` is who makes
the change. The `change` of the JSON output tells what it does:

```json
{
  "base": "0123456789abcdef0123456789abcdef01234567",
  "vendors": ["acme"],
  "newVendors": [],
  "newModules": [],
  "newVersions": [{ "module": "acme_knobs", "version": "0.4.3" }],
  "yanked": [],
  "outside": [],
  "needsMaintainer": true,
  "reasons": ["a new version: acme_knobs 0.4.3"]
}
```

`needsMaintainer` is always true, and `reasons` is what the maintainer has to
look at, from the table of [Who can merge what](#who-can-merge-what). Next to
`change`, `builds` lists what the checks build: each new version with its
`platforms` and, as `yup`, the oldest and the newest release of the framework it
supports. It also has what a review compares: `hosted: true`, or the `source` of
the version, and the `previous` version with its commit. Problems are a failure, with the
exit code 12 and one line each, starting with the file they are in.

For every entry:

- Files match their schemas, names match their folders and the naming rules.
- The source can be fetched and has the stated tree hash.
- The module folder has a valid layout and declaration, and its `ID`, `vendor`,
  `version`, `license` and dependency names are the ones of the entry.
- `license` is a valid SPDX expression and the module folder has a license file.
- Every dependency is a module of the newest supported framework release, or a
  registry module with a version in range.
- The folder has no symbolic links, no file names that differ only by case, no
  `;`, `[`, `]` or `\` in a file name, and no file over 5 MB.
- Images are within their limits.
- A `cmake` file exists, starts with `include_guard (GLOBAL)` and only defines
  functions, macros, options and cache variables named after the module. Its
  `example` exists and has a `CMakeLists.txt`.

For a change:

- **Add only.** A published version file never changes, except for `yanked`.
  A new version does not have to be the greatest one, but its number is new.
- A change stays inside the entries of one vendor.
- Only `module.yaml`, the README, images, new version files and `hosted/<name>/`
  are touched. Anything else, workflows included, is a change of the registry
  itself.

## Who can merge what

Nothing is merged by itself. Every change needs passing checks and the approval
of a registry maintainer on its last commit, so that a new push asks for a new
approval. A module that was fine can be followed by a version that is not: every
version is read, whoever publishes it.

| Change | What the maintainer looks at |
| --- | --- |
| A new version | What changed in the sources since the version before it. |
| A new vendor or a change of its owners | Who claims the prefix. |
| A new module | That the name is fair and the module is what it says. |
| The first version of a module with `cmake` | Its CMake code. |
| A yank or a metadata edit | That it comes from an owner of the vendor or a maintainer of the module. |
| A change by anyone else, or outside `registry/` and `hosted/` | Everything. |

Ownership is always read from the base branch, never from the pull request.

What is approved is what gets used: a version is a commit and the tree hash of
its files, both in the entry that was reviewed, and the tool refuses sources
that do not match them.

## Pull request pipeline

1. **validate**, on `pull_request`: `yup registry validate --base`. Read only
   token, no secrets.
2. **build**, on `pull_request`: for each platform of the new version, with the
   oldest and the newest supported framework release, create a console project
   with the CLI, add the module, configure and build. Builds the `example` of
   the module when it has one. No secrets, no cache writes.
3. **approval**, by a registry maintainer. No workflow merges: the ruleset of
   the default branch asks for the checks above and for the approval of a code
   owner on the last push. The summary of the checks lists what to read, with a
   link to what changed in the sources since the version before.
4. On `main`: the index and the website are built and deployed.
5. On `main` and on a schedule: `yup registry builds` lists the builds that
   have no result, which are the ones of a version that was just published
   and the ones a new release of the framework adds: the newest version of
   each module, on its platforms, with the oldest and the newest release it
   supports. Each is built, `yup registry record` writes how it ended to the
   branch `builds`, and the index is deployed again. A build that fails is
   recorded too, and is not run again by itself.

The checks run the released `yup` binary, verified by its attestation, and
never code from the pull request. The build step compiles and runs the code of
the module, so its result is a statement about quality, not a security boundary:
the boundary is the approval of step 3.

## Build results: `builds/<name>/<version>.json`

```json
{
  "module": "acme_knobs",
  "version": "0.4.2",
  "results": [
    { "platform": "mac", "yup": "2.0.1", "ok": true, "date": "2026-12-13" },
    { "platform": "linux", "yup": "2.0.1", "ok": false, "date": "2026-12-13", "run": "https://github.com/kunitoki/yup-marketplace/actions/runs/1" }
  ]
}
```

One result per platform and framework release, the newest replacing the one
before it.

## Index

Static files under `index/v1/`, generated from `main` and `builds` by
`yup registry build-index --output index/v1`. The registry has to be valid and
committed: dates and hosted sources come from its history. `--builds <dir>` is
the folder of the build results (`builds/` of the registry otherwise), and
`--repository <url>` where the registry is cloned from (its remote `origin`
otherwise, as an `https://` URL), which is where hosted sources are fetched from.

The default
registry serves them at `https://kunitoki.github.io/yup-marketplace/index/v1/`.
The CLI caches them with their ETags. A registry URL starting with `git+` is a
repository holding the same files, cloned shallowly.

| File | Content |
| --- | --- |
| `config.json` | The index version, the registry, the oldest CLI that can read it. |
| `modules.json` | One compact entry per module, for search. |
| `modules/<name>.json` | Everything about one module, with all its versions. |
| `yup.json` | The releases of the framework and the modules each provides. |
| `assets/<name>/` | README and images of each module. |

### `config.json`

```json
{
  "index": 1,
  "name": "yup-marketplace",
  "repository": "https://github.com/kunitoki/yup-marketplace",
  "website": "https://kunitoki.github.io/yup-marketplace/",
  "minimumCli": "0.1.0",
  "generated": "2026-12-13T21:00:00Z"
}
```

A CLI older than `minimumCli` stops and asks for `yup self update`.

### `modules.json`

```json
{
  "index": 1,
  "modules": [
    {
      "name": "acme_knobs",
      "vendor": "acme",
      "summary": "Rotary knobs and faders with skeuomorphic and flat looks",
      "categories": ["widgets"],
      "keywords": ["knob", "fader", "slider"],
      "latest": "0.4.2",
      "yup": ">=2.0, <4",
      "platforms": ["mac", "windows", "linux"],
      "license": "MIT",
      "updated": "2026-12-13"
    }
  ]
}
```

`latest` is the greatest version that is neither yanked nor a pre-release. `yup`,
`platforms` and `license` are the ones of that version, and `updated` is the
day it was published. A module without such a version is left out, and keeps
its `modules/<name>.json` so that the locks that have it resolve.

### `modules/<name>.json`

The entry of `modules.json`, plus `links`, `maintainers`, `readme` and `images`
(paths under the index), `deprecated`, the `vendor` as an object, and `versions`,
newest first:

```json
{
  "version": "0.4.2",
  "published": "2026-12-13",
  "source": {
    "git": "https://github.com/acme/yup-knobs.git",
    "commit": "0123456789abcdef0123456789abcdef01234567",
    "subdir": "acme_knobs"
  },
  "treeHash": "sha256-16239d28de553b1f03f1cf8aa46ee3b96e253f6bb3e521999f523ef9edd75e8b",
  "license": "MIT",
  "yup": ">=2.0, <4",
  "dependencies": { "yup_gui": null, "acme_core": "^1.0" },
  "platforms": {
    "declared": ["mac", "windows", "linux"],
    "verified": { "mac": ["2.0.1"], "windows": ["2.0.1"] }
  }
}
```

- `source` is always a git pointer: hosted versions are already resolved.
- `published` is the date of the commit that added the version file.
- `verified` lists, per platform, the framework releases the version was built
  against successfully. The website shows these as badges.
- A yanked version has `yanked` with its reason.
- A version with CMake support has `cmake`, the path of its CMake file. Its
  entry in `modules.json` has `"cmake": true`.
- A module with an icon has it in its entry of `modules.json` too, as `icon`, so
  that a list of modules shows it without reading every module.

### `yup.json`

```json
{
  "index": 1,
  "repository": "https://github.com/kunitoki/yup.git",
  "releases": [
    {
      "version": "2.0.1",
      "tag": "v2.0.1",
      "commit": "fe799f81288d893f6288d58f4014be97f149fcfa",
      "modules": ["yup_core", "yup_events", "zlib"]
    }
  ]
}
```

It tells which names are reserved and lets the resolver check framework modules
without a checkout. Pinning the framework does not need it: tags are read from
the repository.
