# Changelog

All notable changes to the YUP CLI project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

---

## [0.8.0] - Unreleased

### New Features

- Override any `GH_*` variable for `yup` and its subprocesses with the matching `YUP_GH_*` variable. For example, set `YUP_GH_TOKEN` to publish with a different GitHub token without changing `GH_TOKEN` in your shell. Empty overrides leave inherited values unchanged.

---

## [0.7.0] - 2026-12-15

### New Features

- Modules can now use the vendor ID alone as their name. For example, the vendor `acme` can publish both `acme` and `acme_knobs`.

---

## [0.6.0] - 2026-12-15

### New Features

- Git and network operations now show progress on interactive terminals. Progress stays out of JSON output, pipes and CI logs.
- Use `--verbose` (`-v`) to log commands and fetches to standard error.

---

## [0.5.0] - 2026-12-15

### New Features

- Configure, build, run, test and clean projects with `yup configure`, `yup build`, `yup run`, `yup test` and `yup clean`. Use `yup doctor` to check the local toolchain.
- Generate shell completions for Bash, Zsh, Fish and PowerShell with `yup completions`.
- Expose CLI commands as tools through `yup mcp` and inspect JSON schemas with `yup schema`.
- Locate or clear the local cache with `yup cache dir` and `yup cache clean`.
- List pending registry builds with `yup registry builds` and save results with `yup registry record`.

---

## [0.4.0] - 2026-12-15

### New Features

- `yup registry build-index` now copies module images and includes icons in the module list.

### Bug Fixes

- Fixed VST3 builds with Ninja and Makefiles when `CMAKE_BUILD_TYPE` is unset. The CMake bootstrap now defaults to `Debug` for single-configuration generators.

---

## [0.3.0] - 2026-12-14

### New Features

- Project templates can use `set` to derive manifest values from other fields after `yup new` applies command-line options.

---

## [0.2.0] - 2026-12-14

### Breaking Changes

- `yup registry validate` now requires maintainer approval for every registry change, including new versions submitted by the module owner and changes to yank status.

### New Features

- Registry validation now includes source details for new and previous versions so reviewers can compare them.

---

## [0.1.0] - 2026-12-14

### New Features

- Create projects from templates and manage dependencies in `yup.yaml`. The CLI pins the framework and modules in `yup.lock` so a fresh checkout can build with CMake and Git alone.
- Create, check, publish and yank modules, validate registry changes and build a registry index.
- Automate commands with `--json` and stable exit codes.
- Install on macOS, Linux and Windows and upgrade with `yup self update`.
