#!/usr/bin/env bash
# scripts/check-linux-arm64.sh
#
# Unpacks the arm64 package in clean Debian 12 and 13 containers, the bases of
# the two current Raspberry Pi OS releases, and checks that it starts there.
# The machine that built it has Debian's Qt installed; these do not, so a
# library the package should have carried shows up here.
#
#   ./scripts/check-linux-arm64.sh [dist/pybenchide-<ver>-linux-aarch64.tar.gz]
#
# GTK 3 and the GL libraries stand in for what the Pi's desktop installs. The
# rest is read from the "sudo apt install" line docs/RASPBERRY-PI.md gives for
# the package, so that page cannot ask for too little.
set -euo pipefail
cd "$(dirname "$0")/.."
TARBALL="${1:-$(ls dist/pybenchide-*-linux-aarch64.tar.gz)}"
[[ -f "$TARBALL" ]] || { echo "error: no package at $TARBALL" >&2; exit 1; }
TARBALL="$(cd "$(dirname "$TARBALL")" && pwd)/$(basename "$TARBALL")"

PACKAGES="$(sed -n 's/^sudo apt install \(libproxy1v5 .*\)$/\1/p' docs/RASPBERRY-PI.md | tr -d '\r')"
[[ -n "$PACKAGES" ]] || { echo "error: no 'sudo apt install libproxy1v5 ...' line in docs/RASPBERRY-PI.md" >&2; exit 1; }

for release in bookworm trixie; do
    echo "==> debian:$release"
    docker run --rm --init --platform linux/arm64 -e PACKAGES="$PACKAGES" -v "$TARBALL":/package.tar.gz:ro "debian:$release" bash -euo pipefail -c '
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends python3 libgtk-3-0 libgl1 libegl1 libopengl0 $PACKAGES >/dev/null
tar -xzf /package.tar.gz -C /opt
cd /opt/pybenchide
missing="$(for f in bin/pybenchide.bin $(ls lib/*.so* | grep -v EglFS) plugins/platforms/libqxcb.so plugins/platforms/libqwayland*.so plugins/wayland-shell-integration/*.so; do LD_LIBRARY_PATH="$PWD/lib" ldd "$f" 2>&1 | grep "not found" | sed "s|^|$f: |" || true; done)"
if [ -n "$missing" ]; then echo "$missing"; echo "error: libraries missing on a clean system"; exit 1; fi
out="$(QT_QPA_PLATFORM=offscreen timeout 60 bin/pybenchide --check 2>&1)" || { echo "$out"; exit 1; }
echo "$out" | grep -v "OpenType support missing"
echo "$out" | grep -q "modes:"'
    echo "==> debian:$release: starts"
done
