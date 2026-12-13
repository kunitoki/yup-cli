yup_path := env("YUP_PATH", "")
yup_source := if yup_path == "" { "" } else { "-DFETCHCONTENT_SOURCE_DIR_YUP=" + absolute_path(yup_path) }
binary := if os() == "windows" { "build/Release/yup.exe" } else { "build/yup" }

[doc("list available recipes")]
default:
  @just --list

[doc("configure and build the tool (YUP_PATH=<dir> builds with a local checkout of YUP instead of fetching it)")]
build:
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release {{yup_source}}
  cmake --build build --config Release --parallel

[doc("build the tool and run its command line tests")]
test: build
  uv run tests/test_cli.py {{binary}}

[doc("build and run the tool")]
run *ARGS: build
  {{binary}} {{ARGS}}

[doc("check the schemas and the examples of the formats")]
check:
  uv run tools/check_examples.py

[confirm("Are you sure you want to remove the build folder? [y/N]")]
[doc("remove the build folder")]
clean:
  rm -rf build
