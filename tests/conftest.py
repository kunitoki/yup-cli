# Copyright (c) 2026 - kunitoki@gmail.com
# ISC license: https://www.isc.org/licenses/
"""What the tests are told from the command line: the tool to test, and a checkout of YUP to build with."""

import os
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent


def pytest_addoption(parser):
    parser.addoption("--binary", default=os.environ.get("YUP_BINARY"), help="the yup tool to test: the one `just build` makes otherwise")
    parser.addoption("--yup", default=os.environ.get("YUP_CHECKOUT"), help="a checkout of YUP: the tests that build a real project are skipped without it")


@pytest.fixture(scope="session")
def binary(request):
    """The path of the tool the tests run."""
    given = request.config.getoption("--binary")
    built = ROOT / ("build/Release/yup.exe" if os.name == "nt" else "build/yup")
    path = Path(given).resolve() if given else built

    if not path.is_file():
        pytest.exit(f"there is no yup tool at {path}: build it with `just build`, or give one with --binary", returncode=2)

    return str(path)


@pytest.fixture(scope="session")
def framework(request):
    """A checkout of YUP to build real projects with."""
    given = request.config.getoption("--yup")

    if not given:
        pytest.skip("building a real project is slow: give a checkout of YUP with --yup to run it")

    path = Path(given).resolve()

    if not (path / "modules/yup_core/yup_core.h").is_file():
        pytest.exit(f"{path} is not a checkout of YUP", returncode=2)

    return path
