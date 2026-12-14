#!/bin/sh
# Installs yup, the command line tool of YUP, on macOS and Linux.
#
#   curl -fsSL https://raw.githubusercontent.com/kunitoki/yup-cli/main/install.sh | sh
#
# YUP_VERSION      the version to install, the latest release otherwise
# YUP_INSTALL_DIR  where to put the binary, ~/.yup/bin otherwise
# YUP_RELEASES     where the releases are, https://github.com/kunitoki/yup-cli/releases otherwise

set -eu

releases="${YUP_RELEASES:-https://github.com/kunitoki/yup-cli/releases}"
directory="${YUP_INSTALL_DIR:-$HOME/.yup/bin}"

fail() {
    echo "error: $1" >&2
    exit 1
}

case "$(uname -s)" in
    Darwin) platform="macos-universal" ;;
    Linux)
        case "$(uname -m)" in
            x86_64 | amd64) platform="linux-x64" ;;
            aarch64 | arm64) platform="linux-arm64" ;;
            *) fail "there is no yup for $(uname -m): build it from https://github.com/kunitoki/yup-cli" ;;
        esac
        ;;
    *) fail "this script installs yup on macOS and Linux: on Windows, use install.ps1" ;;
esac

if [ -n "${YUP_VERSION:-}" ]; then
    base="$releases/download/v${YUP_VERSION#v}"
else
    base="$releases/latest/download"
fi

archive="yup-$platform.tar.gz"
temporary="$(mktemp -d)"
trap 'rm -rf "$temporary"' EXIT

echo "Downloading $base/$archive"
curl -fsSL "$base/$archive" -o "$temporary/$archive" || fail "can't download $base/$archive"
curl -fsSL "$base/checksums.txt" -o "$temporary/checksums.txt" || fail "can't download $base/checksums.txt"

# The archive is the one the release was published with
expected="$(awk -v name="$archive" '$2 == name { print $1 }' "$temporary/checksums.txt")"

if command -v sha256sum > /dev/null 2>&1; then
    actual="$(sha256sum "$temporary/$archive" | awk '{ print $1 }')"
else
    actual="$(shasum -a 256 "$temporary/$archive" | awk '{ print $1 }')"
fi

[ -n "$expected" ] || fail "checksums.txt has no checksum for $archive"
[ "$expected" = "$actual" ] || fail "$archive is not what was published: its checksum is $actual and not $expected"

tar -xzf "$temporary/$archive" -C "$temporary"
mkdir -p "$directory"
mv -f "$temporary/yup" "$directory/yup"
chmod 755 "$directory/yup"

echo "Installed $("$directory/yup" version) in $directory"

case ":$PATH:" in
    *":$directory:"*) ;;
    *) echo "Add it to your PATH:  export PATH=\"$directory:\$PATH\"" ;;
esac
