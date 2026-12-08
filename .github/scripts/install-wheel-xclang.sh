#!/usr/bin/env bash
set -eu

version=23.1.5.2
case "$(uname -s)-$(uname -m)" in
    Linux-x86_64) target=x86_64-unknown-linux-gnu; sha=6eb5f493c1c2171fed2ece3da2d234d24208953e833cb042de23f269c6870579 ;;
    Linux-aarch64) target=aarch64-unknown-linux-gnu; sha=5775946a3c20a6ef4a323057156815253d29ea02368f8ae69411c7d52a192aca ;;
    Darwin-x86_64) target=x86_64-apple-darwin; sha=611fd7cc97d1afc58c6c51a0d2fa60b5f1722ef46ccbead7baace835c48831dd ;;
    Darwin-arm64) target=aarch64-apple-darwin; sha=8b47f2f964a57597cb7d478484f31157397550bfde66920dee2aaad51df8d276 ;;
    *) echo "Unsupported xclang host: $(uname -sm)" >&2; exit 1 ;;
esac

archive=$(mktemp)
trap 'rm -f "$archive"' EXIT
curl --fail --location --retry 3 --output "$archive" \
    "https://github.com/clice-io/xclang/releases/download/$version/xclang-$version-$target.tar.xz"
if command -v sha256sum >/dev/null; then
    echo "$sha  $archive" | sha256sum -c -
else
    echo "$sha  $archive" | shasum -a 256 -c -
fi
mkdir -p "$1"
tar -xJf "$archive" -C "$1"
