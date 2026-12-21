#!/usr/bin/env sh
# Copyright (C) 2026 Naisu Xu
# SPDX-License-Identifier: GPL-3.0-only

set -eu
cd "$(dirname "$0")/.."

build_root="${NICEECATM_BUILD_DIR:-build/linux-release}"
executable="$build_root/NiceECatM"
version_header="$build_root/generated/build_version.hpp"

if [ ! -f "$executable" ] || [ ! -f "$version_header" ]; then
    printf 'Build the Linux release first: sh scripts/build-linux.sh\n' >&2
    exit 1
fi

version="$(sed -n 's/^#define NICEECATM_VERSION "\([0-9][0-9]*\)"/\1/p' "$version_header" | head -n 1)"
case "$version" in
    [0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]) ;;
    *) printf 'Expected a yyyymmddhhmm build version, received: %s\n' "${version:-<empty>}" >&2; exit 1 ;;
esac

architecture="$(uname -m)"
package_name="NiceECatM-${version}-linux-${architecture}"
output_root="dist"
archive_path="$output_root/$package_name.tar.gz"
checksum_path="$archive_path.sha256"
stage_parent="$(mktemp -d "$build_root/package.XXXXXX")"
stage_root="$stage_parent/$package_name"
temporary_archive="$stage_parent/$package_name.tar.gz"
temporary_checksum="$temporary_archive.sha256"

cleanup() { rm -rf "$stage_parent"; }
trap cleanup EXIT HUP INT TERM

mkdir -p "$output_root"
cmake --install "$build_root" --prefix "$stage_root" --strip

for required_file in NiceECatM LICENSE README.md README.zh-CN.md THIRD_PARTY.md; do
    if [ ! -f "$stage_root/$required_file" ]; then
        printf 'The installed package is missing %s. Rebuild the Linux release.\n' "$required_file" >&2
        exit 1
    fi
done

tar -C "$stage_parent" -czf "$temporary_archive" "$package_name"
hash="$(sha256sum "$temporary_archive" | awk '{print $1}')"
printf '%s  %s\n' "$hash" "$(basename "$archive_path")" > "$temporary_checksum"
mv -f "$temporary_archive" "$archive_path"
mv -f "$temporary_checksum" "$checksum_path"

printf 'Package: %s\n' "$archive_path"
printf 'SHA256: %s\n' "$hash"
printf 'Checksum: %s\n' "$checksum_path"
