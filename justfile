yup_path := env("YUP_PATH", "")
yup_source := if yup_path == "" { "" } else { "-DFETCHCONTENT_SOURCE_DIR_YUP=" + absolute_path(yup_path) }
binary := if os() == "windows" { "build/Release/yup.exe" } else { "build/yup" }
unit_tests := if os() == "windows" { "build/Release/yup_cli_tests.exe" } else { "build/yup_cli_tests" }
yup_checkout := if yup_path == "" { "build/_deps/yup-src" } else { yup_path }
pytest := "uv run --with-requirements tests/requirements.txt pytest"

[doc("list available recipes")]
default:
  @just --list

[doc("configure and build the tool (YUP_PATH=<dir> builds with a local checkout of YUP instead of fetching it)")]
build:
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release {{yup_source}}
  cmake --build build --config Release --parallel

[doc("build the tool, then run its unit tests and its command line tests (FILTER selects unit tests)")]
test FILTER="*": build
  {{unit_tests}} --gtest_filter={{FILTER}}
  {{pytest}} tests/test_cli.py --binary {{binary}} -n auto

[doc("build the tool, then run its command line tests with pytest (ARGS: -k new, -x, -n 0, ...)")]
test_cli *ARGS="-n auto": build
  {{pytest}} tests/test_cli.py --binary {{binary}} {{ARGS}}

[doc("build the tool, then build and run a real project through the bootstrap it writes (slow: it compiles yup_core)")]
test_bootstrap: build
  {{pytest}} tests/test_bootstrap.py --binary {{binary}} --yup {{yup_checkout}}

[doc("build and run the tool")]
run *ARGS: build
  {{binary}} {{ARGS}}

[doc("set the version of the tool: the build, the locks it writes and the tag of a release follow the VERSION file")]
bump VERSION:
  @echo "{{VERSION}}" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' || { echo "a version is MAJOR.MINOR.PATCH, and this is '{{VERSION}}'"; exit 1; }
  echo "{{VERSION}}" > VERSION
  @echo "Commit VERSION, then tag the commit v{{VERSION}} to release it"

[doc("check the schemas and the examples of the formats")]
check:
  uv run tools/check_examples.py

[confirm("Are you sure you want to remove the build folder? [y/N]")]
[doc("remove the build folder")]
clean:
  rm -rf build
