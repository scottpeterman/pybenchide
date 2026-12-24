#!/usr/bin/env bash
# scripts/package-plugins.sh
#
# Zips each plugin in plugins/ as committed, for Manage Plugins > Add from Zip:
# dist/pybenchide-plugin-<id>-<version>.zip, with plugin.json at the top. The
# release job runs it. Uncommitted changes and a .venv are not in the zips.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p dist
for manifest in plugins/*/plugin.json; do
    dir="$(dirname "$manifest")"
    name="$(git show "HEAD:$manifest" | python3 -c 'import json, sys; m = json.load(sys.stdin); print(m["id"] + "-" + m["version"])')"
    git archive --format=zip -o "dist/pybenchide-plugin-$name.zip" "HEAD:$dir"
    echo "dist/pybenchide-plugin-$name.zip"
done
