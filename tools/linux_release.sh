#!/usr/bin/env bash
# linux_release.sh <version> <kit> <out> [make_release options]: the two Linux downloads, in <out>.
#
#   Moto_GP4_Recomp-<version>-linux.tar.gz       tools/make_release.py --linux
#   Moto_GP4_Recomp-<version>-x86_64.AppImage    the same with its compiler (BozoEngine's tools/appimage, at the commit
#                                                tools/appimage.json names), and its -sources.tar
#
# Needs Docker and the network. It works in an Ubuntu 22.04 container: a program needs the glibc it was linked with or a
# newer one, so the launcher has to be built on an old system to start on a player's. The compiler set stays in the Docker
# volume mgp4-appimage from one release to the next. Every folder but <out> is read-only. JOBS: compiler jobs (8).
set -euo pipefail
export MSYS_NO_PATHCONV=1 # Git Bash: the container's paths are not Windows'
if [ "${1:-}" = --inside ]; then
    shift; version=$1; shift
    git config --global --add safe.directory '*'
    cd /repo
    export PYTHONDONTWRITEBYTECODE=1
    python3 tools/make_release.py --linux --version "$version" --kit /kit --out /tmp/release --downloads /cache/downloads \
        --jobs "$JOBS" "$@"
    commit=$(python3 -c 'import json; print(json.load(open("tools/appimage.json"))["engine_commit"])')
    if [ "$(git -C /tmp/engine rev-parse HEAD 2>/dev/null || true)" != "$commit" ]; then
        git init -q /tmp/engine
        git -C /tmp/engine fetch -q --depth 1 https://github.com/TheBozos/BozoEngine "$commit"
        git -C /tmp/engine checkout -q FETCH_HEAD
    fi
    /tmp/engine/tools/appimage/toolset.sh /cache/toolset
    python3 /tmp/engine/tools/appimage/appimage.py --release "/tmp/release/Moto_GP4_Recomp-$version-linux.tar.gz" \
        --toolset /cache/toolset --port tools/appimage.json --out /tmp/release --sources
    # As RecompLauncher takes it: unpacked, never run, its prepare step without the system's compiler.
    mkdir -p "/tmp/as/Jérôme Games"
    cd "/tmp/as/Jérôme Games"
    "/tmp/release/Moto_GP4_Recomp-$version-x86_64.AppImage" --appimage-extract > /dev/null
    head -c 1048576 /dev/zero > not_a_disc.iso
    python3 /repo/tools/check_recomplauncher.py squashfs-root not_a_disc.iso
    cd /tmp/release
    for f in "Moto_GP4_Recomp-$version"-{linux.tar.gz,x86_64.AppImage,x86_64.AppImage-sources.tar}; do
        sha256sum -c "$f.sha256"
        cp "$f" "$f.sha256" /out/
    done
    exit
fi
[ $# -ge 3 ] || { sed -n '2,12s/^# \{0,1\}//p' "$0" >&2; exit 2; }
version=$1 kit=$2 out=$3
shift 3
mkdir -p "$out"
folder() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); } # Git Bash: D:/...
docker build -q -t mgp4-linux-release - <<'DOCKERFILE'
FROM ubuntu:22.04
RUN apt-get update -q && DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends \
    ca-certificates curl git python3 g++ make cmake ninja-build pkg-config xz-utils squashfs-tools \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxfixes-dev libxkbcommon-dev \
    libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev libgles-dev libpipewire-0.3-dev libpulse-dev \
    libasound2-dev libudev-dev libdbus-1-dev && rm -rf /var/lib/apt/lists/*
DOCKERFILE
exec docker run --rm -m 6g --memory-swap 7g --cpus "${JOBS:-8}" -e JOBS="${JOBS:-8}" -v "$(folder "$(dirname "$0")/.."):/repo:ro" -v "$(folder "$kit"):/kit:ro" \
    -v "$(folder "$out"):/out" -v mgp4-appimage:/cache mgp4-linux-release \
    bash /repo/tools/linux_release.sh --inside "$version" "$@"
