# /// script
# requires-python = ">=3.11"
# ///
# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Writes checksums.txt and release.json for the archives of a release.

The archives are named yup-<platform>.tar.gz or yup-<platform>.zip. checksums.txt is what the
install scripts verify, release.json is what `yup self update` reads.

Run with: uv run tools/make_release.py <folder of the archives> <version>
"""

import hashlib
import json
import sys
from pathlib import Path


def main():
    folder, version = Path(sys.argv[1]), sys.argv[2].removeprefix("v")
    archives = sorted(file for file in folder.iterdir() if file.name.startswith("yup-") and file.name.endswith((".tar.gz", ".zip")))

    if not archives:
        sys.exit(f"there is no archive in {folder}")

    assets = {}
    lines = []

    for archive in archives:
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        platform = archive.name.removeprefix("yup-").removesuffix(".tar.gz").removesuffix(".zip")
        assets[platform] = {"name": archive.name, "sha256": digest}
        lines.append(f"{digest}  {archive.name}\n")

    (folder / "checksums.txt").write_text("".join(lines), encoding="utf-8", newline="\n")
    (folder / "release.json").write_text(json.dumps({"version": version, "assets": assets}, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"yup {version}: {', '.join(assets)}")


if __name__ == "__main__":
    main()
