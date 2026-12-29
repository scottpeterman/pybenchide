#!/usr/bin/env bash
# scripts/bundle-mac.sh
#
# Packages pybenchide as pybenchide.app, deployed with macdeployqt. Finder shows
# it as "PyBenchIDE", from CFBundleDisplayName.
#
#   ./scripts/bundle-mac.sh
#   ./scripts/bundle-mac.sh --qt ~/Qt/6.10.3/macos
#   ./scripts/bundle-mac.sh --arch x86_64
#   ./scripts/bundle-mac.sh --install
#   ./scripts/bundle-mac.sh --sign "Developer ID Application: ..." --dmg
#   ./scripts/bundle-mac.sh --zip
#   ./scripts/bundle-mac.sh --sdk /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
#
# anyfileqt's bundle-mac.sh, with anyeditqt's grammar-corpus checks put back:
# pybenchide ships Resources/grammars.json, which anyfile does not. Every guard
# is there for the reason given in those scripts' comments, kept here.
#
# WHAT IS NOT IN THE BUNDLE: Python and debugpy. The app runs the user's own
# interpreter, which needs `python3 -m pip install debugpy`. Nothing here can
# check that, and nothing here should try to ship it.
#
# WHICH Qt, echoed before the build: macdeployqt must come from the SAME Qt the
# application linked against. Resolution is --qt, then $CMAKE_PREFIX_PATH, then
# the newest ~/Qt/6.*/macos, then whatever find_package finds.
#
# ONE ARCHITECTURE, by default the one this Mac is. --arch overrides.
#
# WHICH SDK is chosen by LINKING, not by asking xcrun. Command Line Tools can
# carry an SDK newer than its own linker understands -- MacOSX27.0.sdk beside
# MacOSX26.5.sdk, with xcrun defaulting to 27 -- and then every link fails
# with "ld: tapi error: malformed file ... libSystem.tbd: unknown
# architecture", starting with CMake's own compiler check. So each installed
# SDK, newest first, links a trivial program, and the first that links is
# passed as CMAKE_OSX_SYSROOT. --sdk overrides.
#
# THE ORDER MATTERS:
#   1. cmake configure and build, with MACOSX_BUNDLE on the target. The build
#      copies grammars.json into Contents/Resources itself (POST_BUILD).
#   2. licence texts into Contents/Resources (macdeployqt copies only Qt's).
#   3. macdeployqt. Copies the Qt frameworks and rewrites install names.
#   4. rpaths normalised, then an ad-hoc re-sign, because install_name_tool
#      invalidates the signature and arm64 kills an invalidly signed binary.
#   5. codesign, LAST.

set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

BUILD_DIR="build-mac"
QTPREFIX="${CMAKE_PREFIX_PATH:-}"
SIGN_ID=""
SDK=""
MAKE_DMG=0
MAKE_ZIP=0
INSTALL=0
TARGET="pybenchide"
ARCH="$(uname -m)"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --qt) QTPREFIX="$2"; shift 2 ;;
        --qt=*) QTPREFIX="${1#*=}"; shift ;;
        --target) TARGET="$2"; shift 2 ;;
        --target=*) TARGET="${1#*=}"; shift ;;
        --arch) ARCH="$2"; shift 2 ;;
        --arch=*) ARCH="${1#*=}"; shift ;;
        --sign) SIGN_ID="$2"; shift 2 ;;
        --sdk) SDK="$2"; shift 2 ;;
        --sdk=*) SDK="${1#*=}"; shift ;;
        --dmg) MAKE_DMG=1; shift ;;
        --zip) MAKE_ZIP=1; shift ;;
        --install) INSTALL=1; shift ;;
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        -h|--help) sed -n '3,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

die() { echo "error: $*" >&2; exit 1; }
say() { echo "==> $*"; }

[[ "$(uname -s)" == "Darwin" ]] || die "this one is macOS only"

# sort -V, not sort: text order puts 6.9.1 above 6.10.3, and deploying one Qt's
# frameworks over a binary linked against another is the exact failure the
# verify section below exists to catch.
if [[ -z "${QTPREFIX}" ]]; then
    for base in "${HOME}/Qt" /opt/Qt; do
        [[ -d "${base}" ]] || continue
        for ver in $(ls -1 "${base}" 2>/dev/null | grep -E '^6\.[0-9]+' | sort -Vr); do
            if [[ -d "${base}/${ver}/macos/lib/cmake/Qt6" ]]; then
                QTPREFIX="${base}/${ver}/macos"; break 2
            fi
        done
    done
    [[ -n "${QTPREFIX}" ]] && echo "==> found Qt at ${QTPREFIX} (pass --qt to choose a different one)"
fi
if [[ -n "${QTPREFIX}" ]]; then
    [[ -d "${QTPREFIX}/lib/cmake/Qt6" ]] \
        || die "${QTPREFIX} has no lib/cmake/Qt6 in it. The prefix is the
     directory holding bin/, lib/ and include/ -- e.g. ~/Qt/6.10.3/macos."
fi

# --- SDK -------------------------------------------------------------------
#
# A trivial C program linked against each candidate. Linking, not compiling:
# the 27.0 SDK compiles fine and fails only when ld reads libSystem.tbd, which
# is also why CMake's error appears under "Check for working C compiler".

sdkLinks() {
    local sdk="$1" tmp
    tmp="$(mktemp -d)"
    printf 'int main(void){return 0;}\n' > "${tmp}/t.c"
    if xcrun clang -isysroot "${sdk}" -arch "${ARCH}" "${tmp}/t.c" -o "${tmp}/t" >/dev/null 2>&1; then
        rm -rf "${tmp}"; return 0
    fi
    rm -rf "${tmp}"; return 1
}

if [[ -n "${SDK}" ]]; then
    [[ -d "${SDK}" ]] || die "--sdk ${SDK}: no such directory"
    sdkLinks "${SDK}" || die "--sdk ${SDK} cannot link a trivial program for ${ARCH}"
else
    # Every versioned SDK in Command Line Tools and in Xcode, plus whatever
    # xcrun calls the default. Versioned names only from the globs: the
    # unversioned MacOSX.sdk is a symlink to one of them.
    CANDIDATES=()
    for d in /Library/Developer/CommandLineTools/SDKs \
             "$(xcode-select -p 2>/dev/null)/Platforms/MacOSX.platform/Developer/SDKs"; do
        [[ -d "${d}" ]] || continue
        for sdk in "${d}"/MacOSX[0-9]*.sdk; do
            [[ -d "${sdk}" ]] && CANDIDATES+=("${sdk}")
        done
    done
    DEFAULT_SDK="$(xcrun --sdk macosx --show-sdk-path 2>/dev/null || true)"
    [[ -n "${DEFAULT_SDK}" ]] && CANDIDATES+=("${DEFAULT_SDK}")
    [[ ${#CANDIDATES[@]} -gt 0 ]] || die "no macOS SDK found; install the Command Line Tools
     with: xcode-select --install"

    # Newest first by the version in the name; sort -V, for the 6.9/6.10
    # reason given for Qt above.
    SORTED="$(for c in "${CANDIDATES[@]}"; do
                  v="$(basename "$(cd "${c}" && pwd -P)" .sdk)"; v="${v#MacOSX}"
                  echo "${v:-0} ${c}"
              done | sort -Vr -k1,1 | awk '!seen[$1]++ {print $2}')"
    while read -r sdk; do
        [[ -z "${sdk}" ]] && continue
        if sdkLinks "${sdk}"; then
            SDK="${sdk}"; break
        fi
        say "skipping $(basename "$(cd "${sdk}" && pwd -P)"): this linker cannot link against it"
    done <<<"${SORTED}"
    [[ -n "${SDK}" ]] || die "none of the installed SDKs can link a trivial program:
$(sed 's/^/     /' <<<"${SORTED}")
     The Command Line Tools may need reinstalling."
fi
SDK="$(cd "${SDK}" && pwd -P)"
# Exported as well as passed to CMake, so anything that calls xcrun on its
# own agrees with the build.
export SDKROOT="${SDK}"
say "SDK: ${SDK}"

# THE TREE HAS TO MATCH THE SCRIPT. Checked before the build, not after it: a
# script copied into an older checkout otherwise builds for minutes and then
# dies on a bare "cp: No such file or directory" at the licence step, with
# nothing saying the tree is the problem. CMakeLists.txt naming the plist is
# the check that catches an old CMakeLists beside new files.
MISSING=()
for f in LICENSE THIRD_PARTY_NOTICES.md licenses/GPL-3.0.txt licenses/LGPL-3.0.txt \
         licenses/vendor src/Info.plist.in; do
    [[ -e "${f}" ]] || MISSING+=("${f}")
done
grep -q 'MACOSX_BUNDLE_INFO_PLIST' CMakeLists.txt || MISSING+=("MACOSX_BUNDLE_INFO_PLIST in CMakeLists.txt")
if [[ ${#MISSING[@]} -gt 0 ]]; then
    printf '     %s\n' "${MISSING[@]}" >&2
    die "this checkout is older than this script; the files above are missing.
     Update the whole tree (git pull), not only scripts/bundle-mac.sh."
fi

VERSION="$(sed -n 's/^project(pybenchide VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "${VERSION}" ]] || die "could not read the version out of CMakeLists.txt"

# --- 1. build --------------------------------------------------------------

# A CMAKE CACHE RECORDS THE ABSOLUTE PATH IT WAS CREATED AT and cannot be
# relocated: a build directory that travelled with the tree fails every cmake
# call with "is different than the directory ... where CMakeCache.txt was
# created", naming somebody else's home. Wipe it.
if [[ -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    CACHED_SRC="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "${BUILD_DIR}/CMakeCache.txt")"
    CACHED_BLD="$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "${BUILD_DIR}/CMakeCache.txt")"
    HERE_SRC="$(cd "${ROOT}" && pwd -P)"
    HERE_BLD="$(cd "${BUILD_DIR}" && pwd -P)"
    if [[ -n "${CACHED_SRC}" && "${CACHED_SRC}" != "${ROOT}" && "${CACHED_SRC}" != "${HERE_SRC}" ]] \
    || [[ -n "${CACHED_BLD}" && "${CACHED_BLD}" != "${HERE_BLD}" ]]; then
        say "${BUILD_DIR} was configured under ${CACHED_SRC:-?}, not ${HERE_SRC}; wiping it"
        rm -rf "${BUILD_DIR}"
    fi
fi

say "building ${VERSION} into ${BUILD_DIR}"
# A cached Qt6_DIR beats -DCMAKE_PREFIX_PATH and says nothing about it, so a
# build directory configured against a different Qt is wiped rather than reused.
if [[ -n "${QTPREFIX}" && -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    CACHED="$(sed -n 's/^Qt6_DIR:PATH=//p' "${BUILD_DIR}/CMakeCache.txt")"
    if [[ -n "${CACHED}" && "${CACHED}" != "${QTPREFIX}"/* ]]; then
        say "${BUILD_DIR} was configured against ${CACHED}; wiping it"
        rm -rf "${BUILD_DIR}"
    fi
fi

# A build directory configured against a different SDK is wiped too. That
# covers the one left behind by a configure that failed on the broken SDK:
# CMake caches its compiler checks, and would go on reporting a "broken"
# compiler that is now fine.
if [[ -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    CACHED_SDK="$(sed -n 's/^CMAKE_OSX_SYSROOT:[A-Z]*=//p' "${BUILD_DIR}/CMakeCache.txt")"
    if [[ "${CACHED_SDK}" != "${SDK}" ]]; then
        say "${BUILD_DIR} was configured against SDK '${CACHED_SDK:-default}'; wiping it"
        rm -rf "${BUILD_DIR}"
    fi
fi

# Every option passed EXPLICITLY. option() honours an existing cache entry, so
# a default changed in CMakeLists.txt does not reach a build directory that
# already exists.
CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=Release -DPYBENCHIDE_BUILD_TESTS=OFF
            "-DCMAKE_OSX_ARCHITECTURES=${ARCH}" "-DCMAKE_OSX_SYSROOT=${SDK}")
# NOT -DCMAKE_MACOSX_BUNDLE=ON: that applies to every executable, tests
# included. pybenchide carries MACOSX_BUNDLE as a target property instead.
[[ -n "${QTPREFIX}" ]] && CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=${QTPREFIX}")
# THE OLDEST macOS IT RUNS ON is Qt's, read out of Qt itself: 13 for Qt 6.10's
# installer build. Left alone the compiler takes this Mac's own version, and
# 0.13.1 went out for macOS 26 and newer only.
minMacos() {  # of a Mach-O file, for ARCH; nothing if it does not say
    otool -arch "${ARCH}" -l "$1" 2>/dev/null \
        | awk '$1 == "minos" || ($1 == "version" && old) {print $2; exit}
               $1 == "cmd" {old = ($2 == "LC_VERSION_MIN_MACOSX")}' || true
}
MIN_MACOS=""
QTCORE="${QTPREFIX}/lib/QtCore.framework/QtCore"
[[ -n "${QTPREFIX}" && -f "${QTCORE}" ]] && MIN_MACOS="$(minMacos "${QTCORE}")"
if [[ -n "${MIN_MACOS}" ]]; then
    say "for macOS ${MIN_MACOS} and newer, as this Qt is"
    CMAKE_ARGS+=("-DCMAKE_OSX_DEPLOYMENT_TARGET=${MIN_MACOS}")
fi
# Configure fetches anyeditqt, PCRE2 and nlohmann/json from github.com into
# ${BUILD_DIR}/_deps. Behind a TLS-inspecting proxy that is where it fails,
# and the message is git's, not ours.
cmake -S . -B "${BUILD_DIR}" "${CMAKE_ARGS[@]}"
# WHICH Qt find_package settled on, said out loud. With no --qt and no
# ~/Qt/6.*/macos it is whatever is on CMAKE_PREFIX_PATH or PATH -- often
# Homebrew's, which works but drags dozens of Homebrew dylibs into the bundle
# (brotli, icu, glib, pcre2, zstd...), each one more thing to rewrite and sign.
QT_FOUND="$(sed -n 's/^Qt6_DIR:PATH=//p' "${BUILD_DIR}/CMakeCache.txt")"
say "Qt: ${QT_FOUND:-unknown}"
case "${QT_FOUND}" in
    /opt/homebrew/*|/usr/local/Cellar/*|/usr/local/opt/*)
        say "that is Homebrew's Qt. An installer Qt (--qt ~/Qt/6.x/macos) bundles fewer libraries" ;;
esac

# CHECKED BEFORE THE BUILD, not after: a missing --target otherwise reads as
# a broken CMakeLists. Captured to a variable first, NOT piped into `grep -q`.
# Under `set -o pipefail` grep -q exits as soon as it matches, cmake gets
# SIGPIPE, the pipeline reports failure, and `if !` turns a successful match
# into "no such target".
TARGETS="$(cmake --build "${BUILD_DIR}" --target help 2>/dev/null || true)"
if ! grep -qx "\.\.\. ${TARGET}" <<<"${TARGETS}"; then
    echo >&2
    echo "no target named '${TARGET}' in ${BUILD_DIR}." >&2
    echo "  targets in this build directory:" >&2
    grep -E '^\.\.\. [a-z_]+$' <<<"${TARGETS}" | grep -v autogen \
        | sed 's/^\.\.\. /      /' >&2
    exit 1
fi

cmake --build "${BUILD_DIR}" --target "${TARGET}" -j"$(sysctl -n hw.ncpu)"

# BY NAME, not "the first .app under the build directory": `find | head -1`
# returns whichever the filesystem hands back first.
APP="$(find "${BUILD_DIR}" -maxdepth 4 -type d -name "${TARGET}.app" | head -1)"
if [[ -z "${APP}" ]]; then
    # Executability tested in the shell, not with find -perm: `+111` is BSD
    # syntax that GNU find rejects, and an error path that errors is worse
    # than none.
    PLAIN="$(find "${BUILD_DIR}" -type f -name "${TARGET}" | head -1)"
    if [[ -n "${PLAIN}" && -x "${PLAIN}" ]]; then
        die "${TARGET} built as a plain executable, not a .app.
     pybenchide carries MACOSX_BUNDLE as a target property in CMakeLists.txt;
     check that the property is still there."
    fi
    die "no ${TARGET}.app and no ${TARGET} binary after the build"
fi
say "bundle: ${APP}"
BIN="${APP}/Contents/MacOS/$(basename "${APP}" .app)"
[[ -x "${BIN}" ]] || die "no executable inside ${APP}"

# --- 2. resources ----------------------------------------------------------

mkdir -p "${APP}/Contents/Resources"

# THE GRAMMAR CORPUS is copied by the build (POST_BUILD in CMakeLists.txt), not
# here, so a plain `cmake --build` gives a runnable .app too. Checked rather
# than trusted: without it the editor is uncoloured, and nothing else fails.
# Contents/MacOS/pybenchide finds it as ../Resources/grammars.json, the second
# place src/grammarpath.cpp looks.
CORPUS_FILE="${APP}/Contents/Resources/grammars.json"
[[ -f "${CORPUS_FILE}" ]] || die "Resources/grammars.json is not in the bundle; the
     POST_BUILD copy in CMakeLists.txt did not run"
CORPUS="$(stat -f%z "${CORPUS_FILE}")"
[[ "${CORPUS}" -ge 1000000 ]] || die "grammars.json is ${CORPUS} bytes; that is not the corpus"
say "grammar corpus in the bundle ($((CORPUS / 1024)) KB)"

# LICENCE TEXTS ARE A DISTRIBUTION OBLIGATION, not documentation. GPLv3 s4 wants
# a copy of the licence conveyed with the work, and LGPLv3 s4d wants the Qt
# notices and both licence texts with any package that links it. The grammar
# corpus brings ace's BSD and the Network Tech Apache-2.0 with it. A package
# missing these is not merely undocumented, it is non-compliant -- and nothing
# about it looks wrong.
cp LICENSE "${APP}/Contents/Resources/LICENSE"
cp THIRD_PARTY_NOTICES.md "${APP}/Contents/Resources/THIRD_PARTY_NOTICES.md"
mkdir -p "${APP}/Contents/Resources/licenses"
cp -R licenses/. "${APP}/Contents/Resources/licenses/"
for f in LICENSE THIRD_PARTY_NOTICES.md licenses/GPL-3.0.txt licenses/LGPL-3.0.txt \
         licenses/vendor/PCRE2-LICENCE.txt licenses/vendor/nlohmann-json-LICENSE.MIT.txt \
         licenses/vendor/ace-LICENSE.txt licenses/vendor/Scintilla-License.txt \
         licenses/vendor/network_tech-LICENSE-Apache-2.0.txt; do
    [[ -s "${APP}/Contents/Resources/${f}" ]] || die "Resources/${f} missing from the bundle;
    it is required to be distributed with the binary, not optional."
done

# --- 3. macdeployqt --------------------------------------------------------
#
# macdeployqt is not reliably idempotent: it rewrites install names in place,
# and running it twice over the same bundle can leave paths pointing at
# themselves. The build directory is therefore disposable for packaging.

# From the Qt prefix first, PATH only as a fallback. macdeployqt must come from
# the same Qt the application linked against: a Homebrew macdeployqt over an
# installer build (or the reverse) copies frameworks that do not match the
# install names in the binary, and the result runs here and fails on a clean Mac.
MACDEPLOYQT=""
[[ -n "${QTPREFIX}" && -x "${QTPREFIX}/bin/macdeployqt" ]] && MACDEPLOYQT="${QTPREFIX}/bin/macdeployqt"
[[ -z "${MACDEPLOYQT}" ]] && MACDEPLOYQT="$(command -v macdeployqt || true)"
if [[ -z "${MACDEPLOYQT}" ]]; then
    QTBIN="$(qmake6 -query QT_INSTALL_BINS 2>/dev/null || qmake -query QT_INSTALL_BINS 2>/dev/null || true)"
    [[ -n "${QTBIN}" && -x "${QTBIN}/macdeployqt" ]] \
        || die "macdeployqt not found; put your Qt's bin on PATH"
    MACDEPLOYQT="${QTBIN}/macdeployqt"
fi
say "deploying with ${MACDEPLOYQT}"
otool -L "${BIN}" | awk '/QtCore/{print "    linked against: " $1}'

"${MACDEPLOYQT}" "${APP}" -verbose=1

# --- 3b. rpaths ------------------------------------------------------------
#
# @rpath IS THE MODERN LAYOUT AND IS NOT A FAULT. A Qt 6 CMake build links
# against @rpath/QtCore.framework/... and carries an LC_RPATH that says where to
# look; macdeployqt copies the frameworks in and leaves the @rpath install names
# alone.
#
# What actually matters is the LC_RPATH list, and there the hazard is real: the
# build adds an absolute rpath to the Qt that was linked against
# (~/Qt/6.10.3/macos/lib). Leave it in and the application resolves Qt through
# it on THIS machine -- so the bundle looks perfect here and fails on any Mac
# without that directory.
#
# So: make sure the bundle's own rpath is there, and take out any absolute one
# that can still resolve Qt.

rpathsOf() { otool -l "$1" | awk '/LC_RPATH/{getline; getline; print $2}'; }

say "normalising rpaths"
TOUCHED=0
RPATHS="$(rpathsOf "${BIN}")"
if ! grep -qx -- '@executable_path/../Frameworks' <<<"${RPATHS}"; then
    install_name_tool -add_rpath '@executable_path/../Frameworks' "${BIN}"
    TOUCHED=1
    echo "    added   @executable_path/../Frameworks"
fi
while read -r rp; do
    [[ -z "${rp}" ]] && continue
    case "${rp}" in @*) continue ;; esac
    # Absolute, and it holds Qt frameworks: this is the one that would win.
    if compgen -G "${rp}/Qt*.framework" >/dev/null; then
        install_name_tool -delete_rpath "${rp}" "${BIN}" || true
        TOUCHED=1
        # Said only if it actually went. install_name_tool can decline quietly.
        if grep -qxF -- "${rp}" <<<"$(rpathsOf "${BIN}")"; then
            echo "    COULD NOT REMOVE ${rp}"
        else
            echo "    removed ${rp}"
        fi
    fi
done <<<"${RPATHS}"

# RE-SIGNED NOW, EVERY MACH-O IN THE BUNDLE, and not left to step 5. On Apple
# Silicon a binary or dylib with an invalid signature is killed the moment it
# loads -- "quit unexpectedly", no output -- which the smoke test would report
# with a message pointing nowhere near the cause.
#
# EVERYTHING, not just the app: signing only the bundle's top level leaves the
# dylibs inside it as they were. macdeployqt signs what it copies, but not
# reliably -- with Homebrew's Qt it printed "invalid signature" for
# libbrotlicommon and carried on -- and install_name_tool above breaks the
# main binary's. --deep re-signs nested code inside out; for an ad-hoc
# signature that is what is wanted. (TOUCHED is kept for the message only.)
[[ "${TOUCHED}" -eq 1 ]] && echo "    rpaths rewritten; the signature is now invalid"
say "re-signing the whole bundle ad-hoc"
codesign --force --deep --sign - "${APP}" \
    || die "ad-hoc signing of ${APP} failed; see codesign's message above"
# Verified, not assumed: a nested library that would not take the signature is
# the difference between a smoke test that runs and one that is killed.
if ! VERIFY="$(codesign --verify --deep --strict "${APP}" 2>&1)"; then
    echo "${VERIFY}" | sed 's/^/    /' >&2
    die "the bundle's signature does not verify after re-signing. On Apple
     Silicon it would be killed at launch; the file named above is the one."
fi
say "signature verifies, nested code included"

# --- 4. verify -------------------------------------------------------------

say "verifying"

# An install name that is an ABSOLUTE path is a real fault -- nothing resolves
# it relative to the bundle. @rpath, @executable_path and @loader_path are all
# fine and all mean "inside".
STRAY="$(otool -L "${BIN}" | awk '/Qt[A-Za-z]*\.framework/{print $1}' | grep '^/' || true)"
if [[ -n "${STRAY}" ]]; then
    echo "${STRAY}" | sed 's/^/    /' >&2
    die "the Qt frameworks above are referenced by absolute path"
fi

LEFT="$(rpathsOf "${BIN}" | grep -v '^@' || true)"
while read -r rp; do
    [[ -z "${rp}" ]] && continue
    if compgen -G "${rp}/Qt*.framework" >/dev/null; then
        die "an absolute rpath that still resolves Qt survived: ${rp}
     The bundle would load that Qt on this Mac and fail on any other."
    fi
done <<<"${LEFT}"

# The frameworks have to actually BE in the bundle. QtNetwork too: the DAP
# client is a QTcpSocket, so without it the app starts and every debug run
# fails to connect.
for fw in QtCore QtGui QtWidgets QtNetwork; do
    [[ -d "${APP}/Contents/Frameworks/${fw}.framework" ]] \
        || die "${fw}.framework is not in the bundle; macdeployqt did not copy it"
done

# PCRE2 is pinned and linked statically by anyeditqt's core. A dynamic libpcre2
# here means the build found some other PCRE2 and used it instead.
if otool -L "${BIN}" | grep -q 'libpcre2'; then
    die "the binary links libpcre2 dynamically; anyeditqt's core pins a
     static PCRE2, so the build is not using the pinned one"
fi

# PARSES FIRST. Every check below reads a key out of the plist, and on an
# unparseable one they all come back empty -- so a malformed plist reports
# itself as a missing icon. A double hyphen inside an XML comment in
# src/Info.plist.in is enough to cause it.
plutil -lint "${APP}/Contents/Info.plist" >/dev/null \
    || die "Contents/Info.plist is not valid XML; run plutil -lint on it.
     A double hyphen inside an XML comment in src/Info.plist.in will do this."

ICON="$(plutil -extract CFBundleIconFile raw "${APP}/Contents/Info.plist" 2>/dev/null || true)"
if [[ -z "${ICON}" ]]; then
    say "no app icon yet; the Dock will show the generic one"
elif [[ ! -f "${APP}/Contents/Resources/${ICON}" && ! -f "${APP}/Contents/Resources/${ICON}.icns" ]]; then
    die "Info.plist names ${ICON} but it is not in Contents/Resources; reconfigure"
fi
for key in CFBundleIdentifier CFBundleDisplayName NSPrincipalClass CFBundleDocumentTypes; do
    plutil -extract "${key}" raw "${APP}/Contents/Info.plist" >/dev/null 2>&1 \
    || plutil -extract "${key}" json "${APP}/Contents/Info.plist" >/dev/null 2>&1 \
        || die "Info.plist has no ${key}. The bundle is using CMake's default
     plist, not src/Info.plist.in: check MACOSX_BUNDLE_INFO_PLIST."
done
say "Info.plist parses and has the keys Finder and Spotlight use"

say "Qt resolves through the bundle's own rpath, and the frameworks are in it"

[[ -d "${APP}/Contents/PlugIns/platforms" ]] \
    || die "no platform plugin in the bundle; it would not start on a clean Mac"
[[ -f "${APP}/Contents/PlugIns/platforms/libqcocoa.dylib" ]] \
    || die "libqcocoa.dylib is not in the bundle; the directory is there but the
     plugin that actually draws a window is not"

# macdeployqt does not always bring the offscreen plugin, and the smoke test
# below asks for it. Checked rather than assumed: forcing QT_QPA_PLATFORM to a
# plugin that is not there turns a working bundle into "could not load the Qt
# platform plugin". On a Mac, cocoa answers the same question just as well.
QPA=""
if [[ -f "${APP}/Contents/PlugIns/platforms/libqoffscreen.dylib" ]]; then
    QPA="offscreen"
    say "offscreen plugin present; the smoke test will use it"
else
    say "no offscreen plugin in the bundle; the smoke test will use the default"
fi

say "architecture: $(lipo -archs "${BIN}")"
say "runs on macOS $(minMacos "${BIN}") and newer"

# pybenchide --check: no window, no event loop, nothing written. It loads the
# grammar corpus the way the app does, prints where from, the mode count and
# the Qt version, and exits. Given NO path on purpose: this is the only run
# that proves the bundle finds its own corpus.
say "smoke test: pybenchide --check from inside the bundle"
# macOS has no timeout(1) unless coreutils is installed. Either way the script
# must not depend on it being there.
TIMEOUT=""
command -v timeout >/dev/null 2>&1 && TIMEOUT="timeout 30"
command -v gtimeout >/dev/null 2>&1 && TIMEOUT="gtimeout 30"

# EXPORTED OR UNSET, never set to the empty string. QT_QPA_PLATFORM="" is a
# request for a plugin whose name is the empty string, and aborts exactly like
# a bundle missing its plugins. PYBENCHIDEQT_GRAMMARS unset for the same reason
# the corpus path is not passed: an override would hide a broken bundle.
if [[ -n "${QPA}" ]]; then
    export QT_QPA_PLATFORM="${QPA}"
else
    unset QT_QPA_PLATFORM
fi
unset PYBENCHIDEQT_GRAMMARS
# DYLD_PRINT_LIBRARIES turns the smoke test into the one check that actually
# settles the question. Every check above reads what the binary SAYS it wants;
# this reads what dyld actually opened.
export DYLD_PRINT_LIBRARIES=1
# The exit status is kept: a crash and a clean exit with the wrong output are
# different faults and are reported differently.
RC=0
CHECK="$(${TIMEOUT} "${BIN}" --check 2>&1)" || RC=$?
EXPECT="modes:"
unset DYLD_PRINT_LIBRARIES

# `|| true` IS LOAD-BEARING. When every line is dyld noise -- which is exactly
# what a crashed run prints -- grep -v matches nothing and exits 1, and under
# `set -o pipefail` the whole script stopped right here, silently, with the
# crash dialog the only sign anything happened.
grep -vE "OpenType support missing|dyld\[|^dyld:" <<<"${CHECK}" | sed 's/^/    /' || true

# 128+N is death by signal N: 137 is SIGKILL (an invalid signature on arm64),
# 139 SIGSEGV, 134 SIGABRT. 124 is timeout(1) giving up.
if [[ "${RC}" -eq 124 ]]; then
    die "pybenchide --check did not exit within 30s"
fi
if [[ "${RC}" -ge 128 ]]; then
    REPORT="$(ls -t "${HOME}"/Library/Logs/DiagnosticReports/pybenchide*.ips 2>/dev/null | head -1 || true)"
    die "pybenchide --check crashed (exit ${RC}, signal $((RC - 128))).
     Exit 137 is SIGKILL: on Apple Silicon, almost always an invalid code
     signature on the binary or on a library inside the bundle.
     Crash report: ${REPORT:-none found in ~/Library/Logs/DiagnosticReports}"
fi

if grep -qiE "could not load the Qt platform plugin|no Qt platform plugin could be initialized" \
        <<<"${CHECK}"; then
    die "the bundle could not load its platform plugin; the plugins in
     ${APP}/Contents/PlugIns/platforms are what macdeployqt left there"
fi
if grep -qi "bad CPU type" <<<"${CHECK}"; then
    die "the bundle was built for ${ARCH} and will not run on this Mac.
     Pass --arch $(uname -m)."
fi
grep -q "${EXPECT}" <<<"${CHECK}" \
    || die "the bundle started but did not report '${EXPECT}'; see above"
if grep -q "^grammars: (none)" <<<"${CHECK}"; then
    die "the bundle did not find any grammars.json"
fi

# FROM THE BUNDLE, not merely found. src/grammarpath.cpp falls back to the copy
# in the fetched anyeditqt source tree, which exists only on the machine that
# built it -- so a bundle missing its corpus still colours Python HERE, and
# ships uncoloured. The path it reports settles which one it used.
APP_ABS="$(cd "${APP}" && pwd -P)"
GRAMMARS_AT="$(sed -n 's/^grammars: //p' <<<"${CHECK}" | head -1)"
GRAMMARS_REAL="$(cd "$(dirname "${GRAMMARS_AT}")" 2>/dev/null && pwd -P)/$(basename "${GRAMMARS_AT}")"
case "${GRAMMARS_REAL}" in
    "${APP_ABS}"/*) say "grammars loaded from inside the bundle" ;;
    *) die "the bundle loaded ${GRAMMARS_AT}, outside itself. It would ship
     without syntax colouring; the corpus in Contents/Resources was not found." ;;
esac

# Which Qt dyld actually opened. SIP strips DYLD_* from some processes, so an
# empty result is "could not check" and is said as such rather than treated as
# a pass.
LOADED="$(grep -oE '/[^ ]*Qt[A-Za-z]+\.framework/[^ ]*' <<<"${CHECK}" | sort -u || true)"
if [[ -z "${LOADED}" ]]; then
    say "dyld reported nothing; the load path could not be confirmed"
else
    APP_LOGICAL="$(cd "${APP}" && pwd)"
    OUTSIDE="$(grep -v -e "^${APP_LOGICAL}/" -e "^${APP_ABS}/" <<<"${LOADED}" || true)"
    if [[ -n "${OUTSIDE}" ]]; then
        echo "${OUTSIDE}" | sed 's/^/    /' >&2
        die "the bundle ran, but dyld loaded the Qt frameworks above from
     OUTSIDE it. It works on this Mac and will not start on a clean one."
    fi
    say "dyld loaded $(wc -l <<<"${LOADED}" | tr -d ' ') Qt frameworks, all from inside the bundle"
fi
say "the bundle starts and loads its own Qt and its own grammars"
# Said last here, so that it is seen. By name rather than by position: the line
# --check prints it on may move.
if grep -qiE '^qt.*6\.11\.[01]([^0-9]|$)' <<<"${CHECK}"; then
    say "WARNING: this is Qt 6.11.0 or 6.11.1, which crash on recent macOS when a"
    say "         cursor is made from a picture (QTBUG-147602). Use 6.11.2 or later"
    say "         for a build that others will get: --qt ~/Qt/6.x/macos"
fi

# --- 5. sign ---------------------------------------------------------------

if [[ -n "${SIGN_ID}" ]]; then
    say "signing with ${SIGN_ID}"
    codesign --force --options runtime --timestamp \
             --sign "${SIGN_ID}" --deep "${APP}"
    codesign --verify --deep --strict --verbose=2 "${APP}"
    echo
    echo "signed, but NOT notarized. For distribution outside your own machine:"
    echo "      xcrun notarytool submit <zip> --keychain-profile <profile> --wait"
    echo "      xcrun stapler staple ${APP}"
else
    say "ad-hoc signing (local use only)"
    codesign --force --deep --sign - "${APP}"
fi

# --- 6. dmg ----------------------------------------------------------------

if [[ "${MAKE_DMG}" -eq 1 ]]; then
    mkdir -p dist
    # pybenchide-<version>-<os>-<arch>.<ext>, the same shape as the other
    # projects' artifacts. Release asset names cannot be changed once anyone
    # has linked one.
    DMG="dist/pybenchide-${VERSION}-macos-${ARCH}.dmg"
    say "writing ${DMG}"
    rm -f "${DMG}"
    hdiutil create -volname "PyBenchIDE ${VERSION}" -srcfolder "${APP}" \
                   -ov -format UDZO "${DMG}"
    ls -lh "${DMG}"
    # Bare filename inside, so `shasum -a 256 -c` works wherever it is
    # downloaded to rather than only where it was built.
    ( cd dist && shasum -a 256 "$(basename "${DMG}")" > "$(basename "${DMG}").sha256" )
    cat "${DMG}.sha256"
fi

# --- 6b. zip ---------------------------------------------------------------
#
# ditto, NOT zip -r, and this is not a preference. A Qt framework inside a .app
# is symlinks all the way down; zip -r follows them, carries four copies of
# every framework binary, and unpacks to a layout macOS will not load. It also
# drops the extended attributes part of the signature lives in, so the unzipped
# app fails with "damaged and can't be opened". --keepParent puts
# pybenchide.app INSIDE the zip rather than spilling Contents/ out.
if [[ "${MAKE_ZIP}" -eq 1 ]]; then
    mkdir -p dist
    ZIP="dist/pybenchide-${VERSION}-macos-${ARCH}.zip"
    say "writing ${ZIP}"
    rm -f "${ZIP}"
    ditto -c -k --sequesterRsrc --keepParent "${APP}" "${ZIP}"
    ls -lh "${ZIP}"
    ( cd dist && shasum -a 256 "$(basename "${ZIP}")" > "$(basename "${ZIP}").sha256" )
    cat "${ZIP}.sha256"

    # A zip that unpacks to something macOS rejects is not obviously different
    # from one that does not, so the round trip is checked rather than assumed.
    TMPCHECK="$(mktemp -d)"
    trap 'rm -rf "${TMPCHECK}"' EXIT
    ditto -x -k "${ZIP}" "${TMPCHECK}"
    if [[ ! -d "${TMPCHECK}/$(basename "${APP}")" ]]; then
        die "the zip did not unpack to $(basename "${APP}"); --keepParent did not take"
    fi
    if ! codesign --verify --deep --strict "${TMPCHECK}/$(basename "${APP}")" 2>/dev/null; then
        die "the unpacked app fails signature verification.
    The archive lost extended attributes or symlinks, which is what zip -r does
    and ditto is here to avoid."
    fi
    say "the zip round-trips and the unpacked bundle still verifies"
fi

# --- 7. install ------------------------------------------------------------
#
# /Applications, not ~/Applications: only /Applications is searched by every
# user and shown in the Finder sidebar. Copied with ditto rather than cp, which
# does not preserve the extended attributes a signed bundle relies on.

if [[ "${INSTALL}" -eq 1 ]]; then
    DEST="/Applications/$(basename "${APP}")"
    say "installing to ${DEST}"
    if [[ -e "${DEST}" ]]; then
        # Removed rather than copied over. ditto merges, so an old build's
        # frameworks survive alongside the new ones and the app loads a mixture.
        rm -rf "${DEST}" || die "could not replace ${DEST}; is it running?"
    fi
    ditto "${APP}" "${DEST}" || die "could not copy to ${DEST}"
    # Registers the bundle with Launch Services now, so the icon, Open With and
    # the Spotlight hit appear immediately rather than at the next rescan.
    LSREG="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"
    [[ -x "${LSREG}" ]] && "${LSREG}" -f "${DEST}" >/dev/null 2>&1 || true
    say "installed. Spotlight should find it as PyBenchIDE within a few seconds."
    echo
    echo "open it with:"
    echo "      open -a PyBenchIDE"
else
    echo
    echo "open it with:"
    echo "      open ${APP}"
    echo
    echo "install it into /Applications, so Spotlight and Launchpad see it:"
    echo "      $0 --install"
fi

# Said last, where it will be read. Started from Finder, the app does not get
# the shell's PATH; it looks for python3 in /opt/homebrew/bin, /usr/local/bin,
# ~/.pyenv/shims and ~/.local/bin before Apple's /usr/bin/python3. The Python
# box on the toolbar takes a full path when that guess is wrong.
echo
echo "debugging needs debugpy in the Python the app runs:"
echo "      python3 -m pip install debugpy"
echo "the console prints which interpreter each run used, as '[pybenchide] python: ...'"
