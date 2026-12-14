# /// script
# requires-python = ">=3.11"
# dependencies = ["jsonschema>=4.20", "pyyaml>=6"]
# ///
# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""Checks that every schema is valid and that every example follows its schema.

Run with: uv run tools/check_examples.py
"""

import hashlib
import json
import sys
from pathlib import Path

import yaml
from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parent.parent

# Glob of examples, relative to examples/ -> schema of schemas/
EXAMPLES = {
    "project/yup.yaml": "yup-manifest-v1",
    "module/yup.yaml": "yup-manifest-v1",
    "module-cmake/yup.yaml": "yup-manifest-v1",
    "project/yup.lock": "yup-lock-v1",
    "template/template.yaml": "template-v1",
    "output/*.json": "cli-output-v1",
    "registry/registry/vendors/*.yaml": "registry-vendor-v1",
    "registry/registry/modules/*/module.yaml": "registry-module-v1",
    "registry/registry/modules/*/versions/*.yaml": "registry-version-v1",
    "registry/builds/*/*.json": "registry-build-v1",
    "index/v1/config.json": "index-config-v1",
    "index/v1/modules.json": "index-modules-v1",
    "index/v1/modules/*.json": "index-module-v1",
    "index/v1/yup.json": "index-yup-v1",
}


def load(path):
    text = path.read_text(encoding="utf-8")
    return json.loads(text) if path.suffix in (".json", ".lock") else yaml.safe_load(text)


def main():
    errors = []
    used = set()
    checked = 0

    for pattern, schema_name in EXAMPLES.items():
        schema = json.loads((ROOT / "schemas" / f"{schema_name}.schema.json").read_text(encoding="utf-8"))
        Draft202012Validator.check_schema(schema)
        used.add(schema_name)

        paths = sorted((ROOT / "examples").glob(pattern))
        if not paths:
            errors.append(f"no example matches {pattern}")

        for path in paths:
            checked += 1
            for error in Draft202012Validator(schema).iter_errors(load(path)):
                where = "/".join(str(part) for part in error.absolute_path) or "(root)"
                errors.append(f"{path.relative_to(ROOT)}: {where}: {error.message}")

    for path in sorted((ROOT / "schemas").glob("*.schema.json")):
        if path.name.removesuffix(".schema.json") not in used:
            errors.append(f"{path.relative_to(ROOT)} has no example")

    # The example lock is the lock of the example manifest
    manifest_path = ROOT / "examples/project/yup.yaml"
    manifest = load(manifest_path)
    lock = load(ROOT / "examples/project/yup.lock")
    manifest_hash = "sha256-" + hashlib.sha256(manifest_path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()

    if lock["manifestHash"] != manifest_hash:
        errors.append(f"examples/project/yup.lock: manifestHash should be {manifest_hash}")

    for section in ("project", "app", "plugin", "custom"):
        if lock.get(section) != manifest.get(section):
            errors.append(f"examples/project/yup.lock: '{section}' differs from the manifest")

    if lock["dependencies"] != list(manifest["dependencies"]):
        errors.append("examples/project/yup.lock: 'dependencies' differs from the manifest")

    for error in errors:
        print(f"error: {error}", file=sys.stderr)

    print(f"{checked} examples checked against {len(used)} schemas, {len(errors)} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
