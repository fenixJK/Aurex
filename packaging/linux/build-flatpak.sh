#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
mkdir "$stage/src"
cd "$root"
git ls-files -co --exclude-standard -z -- CMakeLists.txt LICENSE assets cmake licenses movement packaging/linux patterns src |
    tar -c --null -T - | tar -x -C "$stage/src"
mkdir -p "$root/dist"
flatpak-builder --user --install-deps-from=flathub --arch=x86_64 --force-clean \
    --state-dir="$stage/state" --repo="$stage/repo" "$stage/build" "$stage/src/packaging/linux/app.renova.desktop.yml"
version="$(sed -n 's/^project(Aurex VERSION \([0-9.]*\) LANGUAGES .*$/\1/p' "$stage/src/CMakeLists.txt")"
test -n "$version"
flatpak build-bundle --arch=x86_64 --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo \
    "$stage/repo" "$root/dist/Aurex-$version-Linux-x64.flatpak" app.renova.desktop
