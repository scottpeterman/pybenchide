#!/usr/bin/env bash
# scripts/test-bookworm-arm64.sh
#
# Builds pybenchide and runs the whole test suite in a debian:bookworm arm64
# container: Raspberry Pi OS's base, with Qt 6.4.2 from Debian's archive and
# debugpy and jedi-language-server in a venv, as a Pi needs them (PEP 668).
#
#   ./scripts/test-bookworm-arm64.sh             # build and test
#   ./scripts/test-bookworm-arm64.sh --package   # and dist/pybenchide-<ver>-linux-aarch64.tar.gz
#
# CI's "Linux arm64 (Raspberry Pi)" job runs it with --package. Debian 12 and
# not 13, so the package runs on both: a newer glibc is not in an older one.
# Qt's own arm64 build is not used because it needs glibc 2.38, and Debian 12
# has 2.36. scripts/check-linux-arm64.sh tries the package on both.
#
# On an Apple Silicon Mac or an arm64 Linux the container runs natively;
# elsewhere Docker needs arm64 emulation (binfmt/QEMU) and is much slower.
# Builds in /build inside the container, so no build directory here is
# touched. The last line of the tests is "N cases, 0 failures".
#
# Behind a TLS-inspecting proxy, the configure step's git clones from
# GitHub fail with certificate errors unless the proxy's CA is trusted
# inside the container.
set -euo pipefail
cd "$(dirname "$0")/.."

PACKAGE=0
case "${1:-}" in
    "") ;;
    --package) PACKAGE=1 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
esac

TTY=()
[[ -t 0 && -t 1 ]] && TTY=(-it)

exec docker run --rm --init ${TTY[@]+"${TTY[@]}"} --platform linux/arm64 -v "$PWD":/src -w /src -e PACKAGE="$PACKAGE" debian:bookworm bash -euo pipefail -c '
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends build-essential cmake git ca-certificates qt6-base-dev qt6-wayland libgl-dev libxcb-cursor0 fonts-dejavu-core python3 python3-venv
python3 -m venv /opt/venv
/opt/venv/bin/pip install debugpy jedi-language-server ruff
/opt/venv/bin/pip install "paramiko==4.0.0" "cryptography>=42,<52" "PyYAML>=6"
/opt/venv/bin/pip install "markdown-it-py[linkify]>=3,<5"
export PYBENCHIDE_NEED_PARAMIKO=1 PYBENCHIDE_NEED_MARKDOWN=1
cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release
cmake --build /build -j"$(nproc)"
(cd /build && QT_QPA_PLATFORM=offscreen PYBENCHIDE_PYTHON=/opt/venv/bin/python timeout 1200 ./pybenchide_tests)
if [ "$PACKAGE" = 1 ]; then
    # Whoever owns the checkout owns dist/, not the container root.
    trap "chown -R $(stat -c %u:%g /src) /src/dist" EXIT
    bash scripts/bundle-linux.sh --build-dir /build-package
fi'
