#!/usr/bin/env bash
# scripts/bundle-linux.sh
#
# Packages pybenchide as a relocatable directory, then a tarball.
#
#   ./scripts/bundle-linux.sh                       # -> dist/pybenchide-<ver>-linux-x86_64.tar.gz
#   ./scripts/bundle-linux.sh --install             # and install it for this user
#   ./scripts/bundle-linux.sh --install --tools     # and set up ~/.pybenchide/tools
#   ./scripts/bundle-linux.sh --qt ~/Qt/6.10.3/gcc_64
#   ./scripts/bundle-linux.sh --no-tar              # leave the tree, skip the archive
#
# anyeditqt's bundle-linux.sh, made for pybenchide: every guard is there for
# the reason given in its comments, kept here. The differences are the target,
# the grammar corpus (copied beside the binary by the build's POST_BUILD, as on
# the Mac), a desktop entry written here with its icons, and the
# two install options.
#
# TO BUILD on Ubuntu or Debian:
#
#   sudo apt install build-essential cmake git qt6-base-dev qt6-wayland libgl-dev python3-venv
#
# WHAT IS NOT IN THE TREE: Python, debugpy and jedi-language-server. The app
# runs them from the tools interpreter (tools.python in ~/.pybenchide/settings.json)
# or the project's. --tools makes the tools venv; nothing ships them.
#
# WHICH Qt, and it is echoed before the build. A machine with both a
# distribution Qt and an installed one will let find_package reach whichever
# comes first, and this script then deploys the libraries THAT Qt resolves to.
# Resolution order:
#
#   --qt <prefix>
#   $CMAKE_PREFIX_PATH
#   $Qt6_DIR          (walked back up from lib/cmake/Qt6)
#   the newest ~/Qt/6.*/gcc_64, then /opt/Qt/6.*/gcc_64
#   whatever find_package finds on its own (usually the distribution's)
#
# NOT AN APPIMAGE, as in anyeditqt: a directory somebody untars anywhere and
# runs, with a launcher that sets LD_LIBRARY_PATH and QT_PLUGIN_PATH.
#
#   pybenchide/
#     bin/pybenchide            launcher; bin/pybenchide.bin is the binary
#     bin/Resources/grammars.json   found via applicationDirPath()/Resources
#     lib/                      Qt and ICU
#     plugins/                  Qt's platform plugin and friends
#     Resources/                licence texts
#     install.sh                ~/.local/bin link and a menu entry

set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

MAKE_TAR=1
INSTALL=0
TOOLS=0
BUILD_DIR="build-linux"
QTPREFIX="${CMAKE_PREFIX_PATH:-}"
TARGET="pybenchide"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --qt) QTPREFIX="$2"; shift 2 ;;
        --qt=*) QTPREFIX="${1#*=}"; shift ;;
        --target) TARGET="$2"; shift 2 ;;
        --target=*) TARGET="${1#*=}"; shift ;;
        --no-tar) MAKE_TAR=0; shift ;;
        --install) INSTALL=1; shift ;;
        --tools) TOOLS=1; shift ;;
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        -h|--help) sed -n '3,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

die() { echo "error: $*" >&2; exit 1; }
say() { echo "==> $*"; }

[[ "$(uname -s)" == "Linux" ]] || die "this one is Linux only; on a Mac, scripts/bundle-mac.sh"

# The build tools, asked for before anything runs rather than discovered as a
# configure error three screens in.
MISSING=()
for tool in cmake git g++ readelf ldd; do
    command -v "${tool}" >/dev/null 2>&1 || MISSING+=("${tool}")
done
if [[ ${#MISSING[@]} -gt 0 ]]; then
    die "missing: ${MISSING[*]}. On Ubuntu or Debian:
     sudo apt install build-essential cmake git qt6-base-dev qt6-wayland libgl-dev python3-venv"
fi

# --- which Qt ---------------------------------------------------------------

# Qt6_DIR points at <prefix>/lib/cmake/Qt6, so walk back up three.
if [[ -z "${QTPREFIX}" && -n "${Qt6_DIR:-}" ]]; then
    QTPREFIX="$(cd "${Qt6_DIR}/../../.." && pwd)"
fi

# Newest first, and NOT with `sort`. That orders as text, which puts 6.9.1 above
# 6.10.3 -- and a mismatch between the Qt the build links and the Qt this script
# deploys from is precisely what the whole verify section exists to prevent.
# `sort -V` compares the parts as numbers.
if [[ -z "${QTPREFIX}" ]]; then
    for base in "${HOME}/Qt" /opt/Qt; do
        [[ -d "${base}" ]] || continue
        for ver in $(ls -1 "${base}" 2>/dev/null | grep -E '^6\.[0-9]+' | sort -Vr); do
            for abi in gcc_64 gcc_arm64; do
                if [[ -x "${base}/${ver}/${abi}/bin/qmake" || -d "${base}/${ver}/${abi}/lib/cmake/Qt6" ]]; then
                    QTPREFIX="${base}/${ver}/${abi}"
                    break 3
                fi
            done
        done
    done
    [[ -n "${QTPREFIX}" ]] && say "found Qt at ${QTPREFIX} (pass --qt to choose a different one)"
fi

if [[ -n "${QTPREFIX}" ]]; then
    [[ -d "${QTPREFIX}/lib/cmake/Qt6" ]] \
        || die "${QTPREFIX} has no lib/cmake/Qt6 in it. The prefix is the
     directory holding bin/, lib/ and include/ -- e.g. ~/Qt/6.10.3/gcc_64,
     not ~/Qt and not the lib/cmake/Qt6 inside it."
fi

VERSION="$(sed -n 's/^project(pybenchide VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "${VERSION}" ]] || die "could not read the version out of CMakeLists.txt"
ARCH="$(uname -m)"
STAGE="dist/pybenchide"

# THE TREE HAS TO MATCH THE SCRIPT, checked before minutes of building.
MISSING=()
for f in LICENSE THIRD_PARTY_NOTICES.md licenses/GPL-3.0.txt licenses/LGPL-3.0.txt licenses/vendor; do
    [[ -e "${f}" ]] || MISSING+=("${f}")
done
if [[ ${#MISSING[@]} -gt 0 ]]; then
    printf '     %s\n' "${MISSING[@]}" >&2
    die "this checkout is older than this script; the files above are missing.
     Update the whole tree (git pull), not only scripts/bundle-linux.sh."
fi

# --- build -----------------------------------------------------------------

# A CMAKE CACHE RECORDS THE ABSOLUTE PATH IT WAS CREATED AT, and it cannot be
# relocated. Move the tree, rename it, or hand somebody a zip that happens to
# contain a build directory, and every cmake call against it dies with "is
# different than the directory ... where CMakeCache.txt was created" before it
# builds anything. The message names the ORIGINAL author's home directory, so it
# reads as a path hardcoded somewhere in this script -- there is none. Wipe it
# rather than diagnose it: the directory is worthless on this machine.
#
# Symlinked home directories can make the comparison spuriously unequal. The
# cost of that is one rebuild, which is the right way round.
if [[ -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    CACHED_SRC="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "${BUILD_DIR}/CMakeCache.txt")"
    CACHED_BLD="$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "${BUILD_DIR}/CMakeCache.txt")"
    HERE_SRC="$(cd "${ROOT}" && pwd -P)"
    HERE_BLD="$(cd "${BUILD_DIR}" && pwd -P)"
    if [[ -n "${CACHED_SRC}" && "${CACHED_SRC}" != "${ROOT}" && "${CACHED_SRC}" != "${HERE_SRC}" ]] \
    || [[ -n "${CACHED_BLD}" && "${CACHED_BLD}" != "${HERE_BLD}" ]]; then
        say "${BUILD_DIR} was configured under a different path:"
        echo "        cached: ${CACHED_SRC:-?} -> ${CACHED_BLD:-?}"
        echo "        here:   ${HERE_SRC} -> ${HERE_BLD}"
        echo "    a CMake cache is not relocatable; wiping it."
        rm -rf "${BUILD_DIR}"
    fi
fi

# A CACHED Qt6_DIR BEATS -DCMAKE_PREFIX_PATH, so an existing build directory
# configured against a different Qt keeps using it and says nothing: the binary
# links one Qt while the staging below copies another. CMake offers no way to
# un-cache a find_package result, so the directory is wiped. That also throws
# away the FetchContent clones and costs a minute, which is cheaper than a
# tarball that dies on somebody else's machine.
if [[ -n "${QTPREFIX}" && -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    CACHED="$(sed -n 's/^Qt6_DIR:PATH=//p' "${BUILD_DIR}/CMakeCache.txt")"
    if [[ -n "${CACHED}" && "${CACHED}" != "${QTPREFIX}"/* ]]; then
        say "${BUILD_DIR} was configured against a different Qt:"
        echo "        cached: ${CACHED}"
        echo "        wanted: ${QTPREFIX}"
        echo "    wiping it, or the build and the staging would disagree."
        rm -rf "${BUILD_DIR}"
    fi
fi

say "building ${VERSION} into ${BUILD_DIR}"
# Every option passed EXPLICITLY, none left to its default. CMake's option()
# honours an existing cache entry, so changing a default in CMakeLists.txt has
# no effect on a build directory that already exists -- a tree carried forward
# from before widget/ had sources keeps BUILD_WIDGET:BOOL=OFF forever and the
# app target simply never appears. A -D on the command line overwrites it.
CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=Release -DPYBENCHIDE_BUILD_TESTS=OFF)
[[ -n "${QTPREFIX}" ]] && CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=${QTPREFIX}")

# Configure fetches anyeditqt, anytermqt, PCRE2, nlohmann/json and utf8proc
# from github.com into ${BUILD_DIR}/_deps.
cmake -S . -B "${BUILD_DIR}" "${CMAKE_ARGS[@]}" >/dev/null \
    || { cmake -S . -B "${BUILD_DIR}" "${CMAKE_ARGS[@]}"; die "configure failed"; }
say "Qt: $(sed -n 's/^Qt6_DIR:PATH=//p' "${BUILD_DIR}/CMakeCache.txt")"

# CHECKED BEFORE THE BUILD, not after. CMake says nothing about a --target that
# does not exist until it has already spent a couple of minutes on PCRE2, and
# "No rule to make target" then reads as a broken CMakeLists rather than as
# "that binary has not been written yet".
# Captured to a variable first, NOT piped into `grep -q`. Under `set -o
# pipefail` grep -q exits as soon as it matches, cmake gets SIGPIPE, the
# pipeline reports failure, and `if !` turns a successful match into "no such
# target" -- a false negative that only appears once the target exists.
TARGETS="$(cmake --build "${BUILD_DIR}" --target help 2>/dev/null || true)"
if ! grep -qx "\.\.\. ${TARGET}" <<<"${TARGETS}"; then
    echo >&2
    echo "no target named '${TARGET}' in ${BUILD_DIR}." >&2
    echo "  Available:" >&2
    sed -n 's/^\.\.\. /      /p' <<<"${TARGETS}" | grep -v autogen || true
    exit 1
fi

cmake --build "${BUILD_DIR}" --target "${TARGET}" -j"$(nproc)"

# BY PATH, not `find -name`: _deps holds other executables, and the first one
# find hands back is whichever the filesystem lists first.
BIN="${BUILD_DIR}/${TARGET}"
[[ -x "${BIN}" ]] || die "no ${TARGET} binary at ${BIN} after the build"
# The POST_BUILD copy in CMakeLists.txt puts the corpus here; the staged tree
# keeps the same relation (applicationDirPath()/Resources).
CORPUS_SRC="$(dirname "${BIN}")/Resources/grammars.json"
[[ -f "${CORPUS_SRC}" ]] || die "${CORPUS_SRC} is missing; the POST_BUILD copy in
     CMakeLists.txt did not run"

# --- stage -----------------------------------------------------------------

say "staging into ${STAGE}"
rm -rf "${STAGE}"
mkdir -p "${STAGE}/bin/Resources" "${STAGE}/lib" "${STAGE}/plugins" "${STAGE}/Resources"

cp "${BIN}" "${STAGE}/bin/${TARGET}.bin"
# Beside the binary, because grammarpath.cpp looks in applicationDirPath()
# first: <stage>/bin/Resources.
cp "${CORPUS_SRC}" "${STAGE}/bin/Resources/grammars.json"

# LICENCE TEXTS ARE A DISTRIBUTION OBLIGATION, not documentation. GPLv3 s4 wants
# a copy of the licence conveyed with the work, and LGPLv3 s4d wants the Qt
# notices and both licence texts with any package that links it. A package
# missing these is not merely undocumented, it is non-compliant -- and nothing
# about it looks wrong.
cp LICENSE "${STAGE}/Resources/LICENSE"
cp THIRD_PARTY_NOTICES.md "${STAGE}/Resources/THIRD_PARTY_NOTICES.md"
mkdir -p "${STAGE}/Resources/licenses"
cp -R licenses/. "${STAGE}/Resources/licenses/"

# Every non-system shared object the binary pulls in. The filter is what keeps
# this from copying libc and the graphics stack: those must come from the host,
# and shipping them is how a bundle stops working on a newer distribution than
# the one that built it.
#
# PCRE2 is deliberately absent from the filter. anyeditqt's core links
# pcre2-8-static, so it is inside the binary and there is nothing to copy -- if
# a libpcre2-8.so ever shows up in this list, someone has switched the build to
# the system package and the pin in core/CMakeLists.txt has stopped meaning
# anything.
say "copying libraries"
# readelf -d, NOT ldd. ldd prints the whole transitive closure, and Qt6Core and
# Qt6Gui pull in the system libpcre2 through glib -- so `ldd | grep pcre2` is
# always non-empty and says nothing about how WE linked it. DT_NEEDED is the
# direct dependency list and is the thing to assert on.
if readelf -d "${BIN}" | grep NEEDED | grep -q 'libpcre2'; then
    die "the binary has a direct DT_NEEDED on libpcre2; anyeditqt's core
     pins a static PCRE2 on purpose, so the build is not using the pinned one"
fi
# And the other half of the same problem: a static PCRE2 whose symbols are
# exported globally is worse than a dynamic one, because Qt's own pcre2 calls
# then bind to our version instead of the system's. CMakeLists.txt passes
# --exclude-libs,ALL to prevent it; this is the assertion that it worked.
if readelf --dyn-syms -W "${BIN}" 2>/dev/null | grep -q ' pcre2_compile_8'; then
    die "the static PCRE2's symbols are exported; Qt would resolve its own
     pcre2 calls against our copy. --exclude-libs,ALL did not take effect"
fi
#
# A distribution's Qt also links small libraries of its own that Qt's builds
# have inside them, and a machine without that Qt need not have them.
ldd "${BIN}" | awk '/=> \//{print $3}' | while read -r lib; do
    case "$(basename "${lib}")" in
        libQt6*|libicu*|libdouble-conversion*|libb2.so*|libmd4c.so*|libpcre2-16*) cp -Lu "${lib}" "${STAGE}/lib/" ;;
    esac
done

# The platform plugin is the one nobody remembers and the one whose absence is
# fatal: without libqxcb.so Qt exits with "could not load the Qt platform
# plugin", naming a plugin it did find nothing wrong with.
# Derived from the libQt6Core the binary ACTUALLY resolves to, not from qmake on
# PATH. Those are different things on a machine with two Qts, and taking the
# plugins from the wrong one produces a bundle whose platform plugin refuses to
# load against the Qt beside it -- "The plugin was built against Qt 6.4.2", from
# a tree that contains only 6.10.3.
#
# Two layouts: a distribution package puts plugins under <libdir>/qt6/plugins,
# the official installer and aqtinstall put them under <prefix>/plugins.
say "copying plugins"
QT_CORE_SO="$(ldd "${BIN}" | awk '/libQt6Core/{print $3}')"
[[ -n "${QT_CORE_SO}" ]] || die "the binary does not link libQt6Core"
QT_LIBDIR="$(dirname "${QT_CORE_SO}")"
say "linked against ${QT_CORE_SO}"

QT_PLUGIN_SRC=""
for cand in "${QT_LIBDIR}/qt6/plugins" "${QT_LIBDIR}/../plugins" "${QT_LIBDIR}/qt/plugins"; do
    if [[ -d "${cand}/platforms" ]]; then QT_PLUGIN_SRC="$(cd "${cand}" && pwd)"; break; fi
done
[[ -n "${QT_PLUGIN_SRC}" ]] \
    || die "could not find the plugin directory for ${QT_CORE_SO};
     looked in ${QT_LIBDIR}/qt6/plugins and ${QT_LIBDIR}/../plugins"
say "plugins from ${QT_PLUGIN_SRC}"

# THE WAYLAND GROUPS ARE NOT OPTIONAL on a current desktop. Ubuntu's default
# session is Wayland, and the wayland platform plugin alone starts no window:
# it needs a shell integration (xdg-shell) and a client buffer integration
# (wayland-egl) from plugin groups of their own. Without them in the tree Qt
# goes looking in the host's plugin directory, finds the host Qt's builds, and
# refuses them ("Plugin uses incompatible Qt library"), and the app shows
# nothing. They are only there if the build machine has qt6-wayland.
PLUGIN_GROUPS="platforms platformthemes platforminputcontexts imageformats iconengines tls xcbglintegrations
               wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client"

# If a Qt prefix was asked for, the plugins must have come from inside it. This
# is the assertion that the -DCMAKE_PREFIX_PATH above actually took effect,
# rather than find_package having quietly preferred something else.
if [[ -n "${QTPREFIX}" && "${QT_PLUGIN_SRC}" != "$(cd "${QTPREFIX}" && pwd)"/* ]]; then
    die "asked for Qt at ${QTPREFIX} but the binary links ${QT_CORE_SO}.
     The build used a different Qt than the one requested; wipe ${BUILD_DIR}
     and try again."
fi

# QT'S OWN, NOT THE DESKTOP'S. A distribution Qt's plugin directory is shared:
# KDE puts its platform theme, image formats and icon engine in it. Its theme
# replaces Qt's file dialog with KDE's, which loads kf6/kio/ from the same
# directory -- not in the tree, so every Browse button showed an empty list
# and "Unable to create KIO worker. Unknown protocol 'file'". Without the
# theme Qt has a KDE one of its own, for the colours and fonts, and its own
# file dialog.
qt_plugins() {  # the plugins of one group that ship
    local f
    for f in "${QT_PLUGIN_SRC}/$1"/*.so; do
        [[ -f "${f}" ]] || continue
        case "$1/$(basename "${f}")" in
            platformthemes/libqgtk3.so|platformthemes/libqxdgdesktopportal.so) ;;
            imageformats/libq*|iconengines/libq*) ;;
            platformthemes/*|imageformats/*|iconengines/*) continue ;;
        esac
        echo "${f}"
    done
}

for group in ${PLUGIN_GROUPS}; do
    [[ -d "${QT_PLUGIN_SRC}/${group}" ]] || continue
    mkdir -p "${STAGE}/plugins/${group}"
    qt_plugins "${group}" | while read -r plugin; do
        cp -Lu "${plugin}" "${STAGE}/plugins/${group}/"
    done
done
[[ -d "${STAGE}/plugins/wayland-shell-integration" ]] \
    || say "WARNING: no wayland-shell-integration plugins (install qt6-wayland and rebuild);
     on a Wayland session the launcher falls back to xcb (XWayland)"
[[ -f "${STAGE}/plugins/platforms/libqxcb.so" ]] \
    || die "libqxcb.so did not get copied; the bundle would not start"
# Shipped so the smoke test below can run headless on a build machine. It is
# also what a user on Wayland-only or over ssh -X falls back to, so it is not
# test-only weight.
[[ -f "${STAGE}/plugins/platforms/libqoffscreen.so" ]] \
    || die "libqoffscreen.so did not get copied; the verify step cannot run"

# Plugins brought their own Qt dependencies with them. Resolved against the
# ORIGINAL plugins, not the copies already in the stage.
#
# Qt from the official installer builds its plugins with RUNPATH
# $ORIGIN/../../lib. Staged at <stage>/plugins/platforms/, that resolves to
# <stage>/lib -- the directory being filled -- so ldd on a staged plugin reports
# the bundle's own libraries and cp is asked to copy a file onto itself:
#
#   cp: '.../plugins/platforms/../../lib/libQt6Gui.so.6' and
#       'dist/pybenchide/lib/libQt6Gui.so.6' are the same file
#
# A distribution Qt has no RUNPATH on its plugins at all, so the same loop reads
# from the system and works. The bug is invisible on a distro Qt and certain on
# an installer one.
for group in ${PLUGIN_GROUPS}; do
    [[ -d "${QT_PLUGIN_SRC}/${group}" ]] || continue
    qt_plugins "${group}" | while read -r plugin; do
        ldd "${plugin}" 2>/dev/null | awk '/=> \//{print $3}' | while read -r lib; do
            case "$(basename "${lib}")" in
                libQt6*|libicu*|libdouble-conversion*|libb2.so*|libmd4c.so*|libpcre2-16*) ;;
                *) continue ;;
            esac
            # Belt and braces: never copy something that is already in the stage.
            [[ "$(readlink -f "${lib}")" == "$(readlink -f "${STAGE}")"/* ]] && continue
            cp -Lu "${lib}" "${STAGE}/lib/"
        done
    done
done

# The licences of the ones that come from the distribution, as it ships them.
if command -v dpkg-query >/dev/null 2>&1; then
    for lib in "${STAGE}"/lib/*; do
        name="$(basename "${lib}")"
        case "${name}" in
            libdouble-conversion*|libb2.so*|libmd4c.so*|libpcre2-16*) ;;
            *) continue ;;
        esac
        pkg="$(dpkg-query -S "*/${name}" 2>/dev/null | head -1 | cut -d: -f1 || true)"
        [[ -n "${pkg}" && -f "/usr/share/doc/${pkg}/copyright" ]] \
            || die "no licence text found for ${name}, which is in the package"
        mkdir -p "${STAGE}/Resources/licenses/distribution"
        cp -L "/usr/share/doc/${pkg}/copyright" "${STAGE}/Resources/licenses/distribution/${pkg}.txt"
    done
fi

# --- desktop entry ---------------------------------------------------------
#
# Staged so install.sh (and anyone unpacking the tarball) has it, NOT installed
# into the system from here. Its icon is staged the same way.

say "staging the desktop entry"
mkdir -p "${STAGE}/share/applications"
for n in 16 24 32 48 64 128 256; do
    mkdir -p "${STAGE}/share/icons/hicolor/${n}x${n}/apps"
    cp "resources/icon/pybenchide-${n}.png" "${STAGE}/share/icons/hicolor/${n}x${n}/apps/pybenchide.png"
done
cat > "${STAGE}/share/applications/pybenchide.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=PyBenchIDE
GenericName=Python Debugger
Comment=Debug Python with debugpy
Exec=pybenchide %F
Icon=pybenchide
Terminal=false
Categories=Development;Debugger;IDE;Qt;
MimeType=text/x-python;text/x-python3;inode/directory;
StartupWMClass=pybenchide
DESKTOP

# --- launcher --------------------------------------------------------------

# qt.conf beside the binary REPLACES the plugin directory compiled into the
# bundled libQt6Core. That one is the build machine's (/usr/lib/.../qt6/plugins
# for a distribution Qt), and on a host with a different Qt it is full of
# plugins built against that Qt: QT_PLUGIN_PATH only ADDS to the search, so
# without this every one of them is opened, refused, and logged.
cat > "${STAGE}/bin/qt.conf" <<'QTCONF'
[Paths]
Prefix = ..
Plugins = plugins
Libraries = lib
QTCONF

cat > "${STAGE}/bin/${TARGET}" <<LAUNCH
#!/usr/bin/env bash
# Resolves through symlinks, so this still works from a link in ~/bin.
HERE="\$(cd "\$(dirname "\$(readlink -f "\${BASH_SOURCE[0]}")")" && pwd)"
# What the desktop had, before the three below replace it. pybenchide puts it
# back once Qt is loaded, so the programs it starts (a PySide6 script, a
# terminal, the language server) never load the bundled Qt. src/launchenv.h.
export PYBENCHIDE_LAUNCHER=1
for v in LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM; do
    if [[ -n "\${!v+x}" ]]; then export "PYBENCHIDE_OUTER_\${v}=\${!v}"; fi
done
export LD_LIBRARY_PATH="\${HERE}/../lib\${LD_LIBRARY_PATH:+:\${LD_LIBRARY_PATH}}"
export QT_PLUGIN_PATH="\${HERE}/../plugins"
# Wayland where it works, X11 (XWayland on a Wayland desktop) where it does
# not. A list, so Qt tries the next one instead of giving up. Left alone when
# set: QT_QPA_PLATFORM=xcb or =wayland forces one.
export QT_QPA_PLATFORM="\${QT_QPA_PLATFORM:-wayland;xcb}"
exec "\${HERE}/${TARGET}.bin" "\$@"
LAUNCH
chmod +x "${STAGE}/bin/${TARGET}"

# Installs into the user's own directories, not the system's. An absolute Exec
# is written at install time because the tarball can be unpacked anywhere, and a
# desktop entry with a relative Exec silently does nothing when launched from a
# menu (the working directory is not where you unpacked it).
cat > "${STAGE}/install.sh" <<'INSTALL'
#!/usr/bin/env bash
# Installs this tree for the current user: a link in ~/.local/bin and a menu
# entry. The tree itself stays where it is; move it, then run this again.
#
#   ./install.sh            the link and the menu entry
#   ./install.sh --tools    and ~/.pybenchide/tools, a venv with debugpy and
#                           jedi-language-server, set as tools.python
set -euo pipefail
HERE="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
APPS="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "${APPS}" "${HOME}/.local/bin"

ln -sf "${HERE}/bin/pybenchide" "${HOME}/.local/bin/pybenchide"
if [[ -f "${HERE}/share/applications/pybenchide.desktop" ]]; then
    sed "s|^Exec=pybenchide |Exec=${HERE}/bin/pybenchide |" \
        "${HERE}/share/applications/pybenchide.desktop" > "${APPS}/pybenchide.desktop"
fi
ICONS="${XDG_DATA_HOME:-$HOME/.local/share}/icons"
if [[ -d "${HERE}/share/icons/hicolor" ]]; then
    mkdir -p "${ICONS}"
    cp -R "${HERE}/share/icons/hicolor" "${ICONS}/"
fi
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "${APPS}" || true

echo "installed:"
echo "    ${HOME}/.local/bin/pybenchide"
echo "    ${APPS}/pybenchide.desktop"

if [[ "${1:-}" == "--tools" ]]; then
    TOOLS="${HOME}/.pybenchide/tools"
    SETTINGS="${PYBENCHIDE_SETTINGS:-${HOME}/.pybenchide/settings.json}"
    # Debian and Ubuntu split ensurepip out of Python: without python3-venv,
    # `python3 -m venv` still exists but leaves a venv with no pip in it.
    # Asked first, so that half-made venv is never created.
    if ! python3 -c "import ensurepip" >/dev/null 2>&1; then
        echo "python3 has no ensurepip, so it cannot make a venv with pip in it." >&2
        echo "On Ubuntu or Debian: sudo apt install python3-venv" >&2
        exit 1
    fi
    # A venv without pip is one an earlier run left half-made: made again.
    if [[ ! -x "${TOOLS}/bin/python" ]] || ! "${TOOLS}/bin/python" -m pip --version >/dev/null 2>&1; then
        echo
        echo "making ${TOOLS}"
        python3 -m venv --clear "${TOOLS}" || {
            echo "python3 -m venv failed. On Ubuntu or Debian: sudo apt install python3-venv" >&2
            exit 1
        }
    fi
    "${TOOLS}/bin/python" -m pip install --quiet --upgrade debugpy jedi-language-server ruff
    "${TOOLS}/bin/python" -c "import debugpy, jedi_language_server; print('    debugpy', debugpy.__version__)"
    # settings.json: set tools.python, keeping everything else in the file.
    # A file that does not parse is left alone, as the app itself does.
    "${TOOLS}/bin/python" - "${SETTINGS}" "${TOOLS}/bin/python" <<'PY'
import json, os, sys
path, python = sys.argv[1], sys.argv[2]
data = {}
if os.path.exists(path):
    try:
        with open(path) as f:
            data = json.load(f)
    except ValueError as e:
        print(f"    {path} does not parse ({e}); set tools.python there by hand:")
        print(f'        "tools": {{ "python": "{python}" }}')
        sys.exit(0)
if not isinstance(data.get("tools"), dict):
    data["tools"] = {}
data["tools"]["python"] = python
os.makedirs(os.path.dirname(path), exist_ok=True)
with open(path, "w") as f:
    json.dump(data, f, indent=4)
    f.write("\n")
print(f"    tools.python = {python} in {path}")
PY
fi
echo
echo "If ~/.local/bin is not on PATH, add it. The menu entry does not need it."
INSTALL
chmod +x "${STAGE}/install.sh"

# --- verify ----------------------------------------------------------------
#
# Not decoration. This packaging has two failure modes that both look perfect on
# the build machine: loading the host's Qt instead of the shipped one, and not
# finding grammars.json. Checking here is the only place either is cheap.

say "verifying"
LIBS="$(ls "${STAGE}/lib" | wc -l)"
for f in LICENSE THIRD_PARTY_NOTICES.md licenses/GPL-3.0.txt licenses/LGPL-3.0.txt \
         licenses/vendor/PCRE2-LICENCE.txt licenses/vendor/nlohmann-json-LICENSE.MIT.txt \
         licenses/vendor/ace-LICENSE.txt licenses/vendor/Scintilla-License.txt \
         licenses/vendor/network_tech-LICENSE-Apache-2.0.txt; do
    [[ -s "${STAGE}/Resources/${f}" ]] || die "Resources/${f} missing from the package;
    it is required to be distributed with the binary, not optional."
done
CORPUS="$(stat -c%s "${STAGE}/bin/Resources/grammars.json")"
echo "    ${LIBS} libraries, corpus ${CORPUS} bytes"
[[ "${LIBS}" -ge 5 ]] || die "only ${LIBS} libraries staged; expected Qt Core, Gui, Widgets, Network and ICU at least"
# QtNetwork: DapClient keeps a QTcpSocket for remote attach, so the app links it.
ls "${STAGE}/lib" | grep -q '^libQt6Network' || die "libQt6Network is not in the tree"
[[ "${CORPUS}" -ge 1000000 ]] || die "grammars.json is ${CORPUS} bytes; that is not the corpus"

# The binary is given NO grammar argument on purpose: this is the only run that
# proves the shipped tree can find its own corpus through applicationDirPath().
# Passing the path would test nothing that matters here.
# pybenchide --check: load the corpus, report, exit, no event loop.
say "smoke test: running the staged binary without telling it where the corpus is"
CHECK="$(env -u PYBENCHIDEQT_GRAMMARS QT_QPA_PLATFORM=offscreen timeout 30 "${STAGE}/bin/${TARGET}" --check 2>&1 || true)"
EXPECT="modes:"
# Font-fallback chatter from the offscreen plugin is noise on a build machine
# with a thin font set, and it buries the three lines that matter.
grep -v "OpenType support missing" <<<"${CHECK}" | sed 's/^/    /'

# The tree's own lib/ must not reach what pybenchide starts: a PySide6 script
# would load the bundled Qt and fail on a symbol from its own version.
if ! grep -q "^launcher env restored: LD_LIBRARY_PATH" <<<"${CHECK}"; then
    die "the binary did not give the launcher's environment back"
fi
if grep "^child LD_LIBRARY_PATH:" <<<"${CHECK}" | grep -q "$(readlink -f "${STAGE}")/lib\|${STAGE}/bin/../lib"; then
    die "a script started from the tree would inherit its LD_LIBRARY_PATH"
fi
if grep -q "^grammars: (none)" <<<"${CHECK}"; then
    die "the staged tree did not find its own grammars.json"
fi
# FROM THE TREE, not merely found: grammarpath.cpp falls back to the copy in
# the fetched anyeditqt sources, which exists only on the build machine.
GRAMMARS_AT="$(sed -n 's/^grammars: //p' <<<"${CHECK}" | head -1)"
case "$(readlink -f "${GRAMMARS_AT}")" in
    "$(readlink -f "${STAGE}")"/*) ;;
    *) die "the staged tree loaded ${GRAMMARS_AT}, outside itself; it would ship
     without syntax colouring" ;;
esac
if grep -qi "could not load the Qt platform plugin" <<<"${CHECK}"; then
    die "the staged tree could not load its platform plugin"
fi
grep -q "${EXPECT}" <<<"${CHECK}" \
    || die "the staged tree started but did not report '${EXPECT}'; see above"
say "the staged tree starts, loads its own Qt, and finds its own corpus"

# The check above proves it RAN; this proves it ran on the SHIPPED Qt rather
# than the host's, which is the failure that looks like success on a build
# machine. ldd resolves against the launcher's environment, not the shell's.
HOSTQT="$(LD_LIBRARY_PATH="${PWD}/${STAGE}/lib" ldd "${STAGE}/bin/${TARGET}.bin" \
          | awk '/libQt6.*=> \//{print $3}' | grep -cv "^${PWD}/${STAGE}/lib" || true)"
if [[ "${HOSTQT}" -ne 0 ]]; then
    LD_LIBRARY_PATH="${PWD}/${STAGE}/lib" ldd "${STAGE}/bin/${TARGET}.bin" \
        | awk '/libQt6.*=> \//{print "    " $0}' >&2
    die "${HOSTQT} Qt libraries still resolve outside the bundle"
fi
say "every Qt library resolves inside the bundle"

# And every PLUGIN is looked for inside it. qt.conf is what stops Qt scanning
# the plugin directory compiled into the bundled libQt6Core; on a host with a
# different Qt that directory is where "Plugin uses incompatible Qt library"
# came from, for every plugin in it.
SCANNED="$(QT_DEBUG_PLUGINS=1 QT_QPA_PLATFORM=offscreen timeout 30 "${STAGE}/bin/${TARGET}" --check 2>&1 \
           | grep -oE '"/[^"]*/plugins[^"]*"' | tr -d '"' | sort -u || true)"
STAGE_ABS="$(readlink -f "${STAGE}")"
OUTSIDE="$(grep -v "^${STAGE_ABS}/" <<<"${SCANNED}" | grep -v '^$' || true)"
if [[ -n "${OUTSIDE}" ]]; then
    echo "${OUTSIDE}" | sed 's/^/    /' >&2
    die "Qt looked for plugins outside the tree; bin/qt.conf is not taking effect"
fi
say "Qt looks for plugins only inside the tree"

# --- archive ---------------------------------------------------------------

if [[ "${MAKE_TAR}" -eq 1 ]]; then
    TARBALL="dist/pybenchide-${VERSION}-linux-${ARCH}.tar.gz"
    say "writing ${TARBALL}"
    tar -czf "${TARBALL}" -C dist pybenchide
    ls -lh "${TARBALL}"
    # Beside the archive, named after it, with a BARE FILENAME inside so
    # `sha256sum -c` works wherever the two are downloaded to. A checksum file
    # carrying "dist/pybenchide-..." verifies only on the machine that built it.
    ( cd dist && sha256sum "$(basename "${TARBALL}")" > "$(basename "${TARBALL}").sha256" )
    cat "${TARBALL}.sha256"
fi

# --- install ---------------------------------------------------------------

if [[ "${INSTALL}" -eq 1 ]]; then
    say "installing for ${USER:-this user}"
    if [[ "${TOOLS}" -eq 1 ]]; then
        "${STAGE}/install.sh" --tools
    else
        "${STAGE}/install.sh"
    fi
elif [[ "${TOOLS}" -eq 1 ]]; then
    say "--tools goes with --install; skipped"
fi

echo
echo "run it with:"
echo "      ${STAGE}/bin/${TARGET}"
