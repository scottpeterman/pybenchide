# CMakeLists.txt
#
# pybenchide -- a Qt front end for debugging Python, on the anyeditqt editor
# widget and the Debug Adapter Protocol. debugpy does the debugging; this is
# the client side of DAP plus the UI.
#
#   src/     the app: DAP client, debug session, main window
#   tests/   framing tests, plus session and UI tests against a real debugpy
#
# The editor comes from anyeditqt (aced::core + acedqt::core), pulled with
# FetchContent at a pinned commit. To build against a local checkout instead:
#
#   cmake -S . -B build -DFETCHCONTENT_SOURCE_DIR_ANYEDITQT=/path/to/anyeditqt

cmake_minimum_required(VERSION 3.21)
project(pybenchide VERSION 0.15.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

option(PYBENCHIDE_BUILD_TESTS "Build the test suites" ON)
option(PYBENCHIDE_BUILD_BENCH "Build scripts/membench's driver (docs/BENCHMARKS.md)" OFF)

# At the top level, or ctest against the build directory finds nothing.
enable_testing()

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network)
message(STATUS "pybenchide: Qt ${Qt6_VERSION} at ${Qt6_DIR}")

# NOT qt_standard_project_setup(): 6.3+, and Ubuntu 24.04 ships 6.4 but older
# distributions satisfy find_package(Qt6 6.2) and then fail on it.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# --- anyeditqt --------------------------------------------------------------
#
# Only core/ and widget/ are wanted: not anyedit, not its tests, not its
# probes. So the source is fetched and those two directories are added by
# hand, rather than FetchContent_MakeAvailable() running anyeditqt's top-level
# CMakeLists, which would build the editor app as well.
#
# PINNED TO A COMMIT, not a branch: a build has to be reproducible, and a
# moving pin turns anyeditqt's next push into a surprise here. e0a972f is
# anyeditqt PR #16: highlighting leaves nested states, YAML blocks and Markdown
# fences. Before it, PR #14: Python, YAML, TOML, INI and Markdown fold properly.
# Before it, PR #13: no edit leaves folded lines hidden for good. Before it,
# PR #12: Ctrl+arrow moves by word. Before it, PR #11: a language's grammar is read when it is first used. Before
# it, PR #8: a save replaces the file whole and keeps CRLF. Before it,
# PR #6: EditorWidget::addUnderline(), the squiggles. Before it, PR
# #5: PCRE2 is built without its JIT for ARM before
# ARMv7, whose JIT segfaulted opening any file on 32-bit Raspberry Pi OS. And
# PR #4 (EditorWidget's read-only mode, for library files the debugger
# steps into) and PR #3 (the line-marker API). No API change from 57e7714.
include(FetchContent)
FetchContent_Declare(anyeditqt
    GIT_REPOSITORY https://github.com/scottpeterman/anyeditqt.git
    GIT_TAG e0a972f99359023bbff8ea431aebf0fbd7894092
)
FetchContent_GetProperties(anyeditqt)
if(NOT anyeditqt_POPULATED)
    if(POLICY CMP0169)
        cmake_policy(SET CMP0169 OLD)  # FetchContent_Populate(), deliberately
    endif()
    FetchContent_Populate(anyeditqt)
endif()
set(ACED_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${anyeditqt_SOURCE_DIR}/core   ${anyeditqt_BINARY_DIR}/core)
add_subdirectory(${anyeditqt_SOURCE_DIR}/widget ${anyeditqt_BINARY_DIR}/widget)
set(PYBENCHIDE_GRAMMARS "${anyeditqt_SOURCE_DIR}/grammars/grammars.json")

# --- anytermqt --------------------------------------------------------------
#
# The terminal tabs in the bottom panel: qtpyte::TerminalWidget over a
# qtpyte::PtySession. Only pyte/ (the emulator core) and qtpyte/ (the widget
# and the pty sessions) are wanted, so as with anyeditqt the source is fetched
# and qtpyte/ is added by hand; qtpyte/ adds pyte/ itself.
#
# PINNED, and used unmodified: other projects depend on anytermqt, so nothing
# here asks it to change. dd4b9e9 is v0.2.5 plus two fixes anytermqt needed
# on its own: PR #7, a child that closed the pty before exiting had its exit
# code reported as 0 (the Setup tab's failures read as success), and PR #8,
# a heap overflow on CSI @ and CSI P after a full line. No API changed from v0.2.3, the pin before it. If a change ever
# becomes unavoidable, vendor pyte/ and qtpyte/ into third_party/ instead.
FetchContent_Declare(anytermqt
    GIT_REPOSITORY https://github.com/scottpeterman/anytermqt.git
    GIT_TAG dd4b9e9f50d53e556844bff2f90f4e288ec67cc6
)
FetchContent_GetProperties(anytermqt)
if(NOT anytermqt_POPULATED)
    FetchContent_Populate(anytermqt)
endif()
set(QTPYTE_VT_BACKEND "pyte" CACHE STRING "" FORCE)
set(QTPYTE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(QTPYTE_BUILD_APP OFF CACHE BOOL "" FORCE)
set(QTPYTE_PYTE_DIR "${anytermqt_SOURCE_DIR}/pyte" CACHE PATH "" FORCE)
add_subdirectory(${anytermqt_SOURCE_DIR}/qtpyte ${anytermqt_BINARY_DIR}/qtpyte)
# qtpyte turns CMAKE_AUTOMOC on before it adds pyte, so pyte's utf8proc (a C
# library) gets a generated C++ mocs_compilation.cpp. utf8proc sets
# "-std=c99" as raw COMPILE_FLAGS, which then reach that C++ file too: GCC
# warns, Apple clang refuses ("-std=c99 not allowed with C++"). It has no Qt
# in it, so moc is switched off for it here rather than in anytermqt.
if(TARGET utf8proc)
    set_target_properties(utf8proc PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
endif()

# --- the app ----------------------------------------------------------------

add_library(pybenchide_lib STATIC
    src/dapclient.cpp
    src/dapclient.h
    src/debugsession.cpp
    src/debugsession.h
    src/breakpointdialog.cpp
    src/interpreterfinder.cpp
    src/instances.cpp
    src/instances.h
    src/interpreterfinder.h
    src/interpreterpicker.cpp
    src/interpreterpicker.h
    src/newprojectdialog.cpp
    src/newprojectdialog.h
    src/projectsetup.cpp
    src/projectsetup.h
    src/toolssetup.cpp
    src/toolssetup.h
    src/toolssetupdialog.cpp
    src/toolssetupdialog.h
    src/breakpointdialog.h
    src/breakpointswindow.cpp
    src/breakpointswindow.h
    src/mainwindow.cpp
    src/mainwindow.h
    src/mainwindow_actions.cpp
    src/mainwindow_breakpoints.cpp
    src/mainwindow_newproject.cpp
    src/mainwindow_debug.cpp
    src/mainwindow_editors.cpp
    src/mainwindow_find.cpp
    src/mainwindow_language.cpp
    src/mainwindow_refactor.cpp
    src/rename.cpp
    src/filereplace.cpp
    src/filereplace.h
    src/rename.h
    src/mainwindow_panel.cpp
    src/mainwindow_project.cpp
    src/mainwindow_runs.cpp
    src/mainwindow_settings.cpp
    src/mainwindow_toolssetup.cpp
    src/mainwindow_p.h
    src/grammarpath.cpp
    src/grammarpath.h
    src/launchenv.cpp
    src/launchenv.h
    src/project.cpp
    src/project.h
    src/runconfigdialog.cpp
    src/runconfigdialog.h
    src/runinstance.cpp
    src/runinstance.h
    src/runprocess.cpp
    src/runprocess.h
    src/splash.cpp
    src/splash.h
    resources/resources.qrc
    src/toolicons.cpp
    src/toolicons.h
    src/projecttree.cpp
    src/projecttree.h
    src/recents.cpp
    src/recents.h
    src/fsutil.cpp
    src/fsutil.h
    src/envvars.cpp
    src/envvars.h
    src/fileops.cpp
    src/fileops.h
    src/conflictdialog.cpp
    src/conflictdialog.h
    src/packages.cpp
    src/packages.h
    src/packagesview.cpp
    src/packagesview.h
    src/pastedialog.cpp
    src/pastedialog.h
    src/editcommands.cpp
    src/editcommands.h
    src/editorfolds.cpp
    src/editorfolds.h
    src/findbar.cpp
    src/findbar.h
    src/findinfiles.cpp
    src/findinfiles.h
    src/interpreterprobe.cpp
    src/interpreterprobe.h
    src/settingsdialog.cpp
    src/settingsdialog.h
    src/filewatch.cpp
    src/filewatch.h
    src/appearance.cpp
    src/appearance.h
    src/appstate.h
    src/appsettings.cpp
    src/appsettings.h
    src/evaluatedialog.cpp
    src/runargs.cpp
    src/runargs.h
    src/filetypes.cpp
    src/filetypes.h
    src/filetypespage.cpp
    src/filetypespage.h
    src/gotofile.cpp
    src/gotofile.h
    src/languagedialog.cpp
    src/languagedialog.h
    src/messagecolors.h
    src/mainwindow_status.cpp
    src/ansistrip.h
    src/outputlinks.cpp
    src/outputlinks.h
    src/structureview.cpp
    src/structureview.h
    src/evaluatedialog.h
    src/valueviewer.cpp
    src/jsonrpcprocess.cpp
    src/jsonrpcprocess.h
    src/pluginclient.cpp
    src/pluginclient.h
    src/pluginmanifest.cpp
    src/pluginmanifest.h
    src/pluginmanager.cpp
    src/pluginmanager.h
    src/pluginsetupdialog.cpp
    src/pluginsetupdialog.h
    src/plugindocument.cpp
    src/plugindocument.h
    src/pluginimage.cpp
    src/pluginimage.h
    src/pluginstore.cpp
    src/pluginstore.h
    src/plugintab.cpp
    src/plugintab.h
    src/plugintable.cpp
    src/plugintable.h
    src/pluginterminal.h
    src/terminalkeys.cpp
    src/terminalkeys.h
    src/mainwindow_plugins.cpp
    src/lspclient.cpp
    src/lspclient.h
    src/languageservice.cpp
    src/languageservice.h
    src/codeassist.cpp
    src/codeassist.h
    src/valueviewer.h
    src/terminaltab.cpp
    src/terminaltab.h
)
target_include_directories(pybenchide_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(pybenchide_lib PUBLIC acedqt::core qtpyte::core Qt6::Widgets Qt6::Network)
target_compile_definitions(pybenchide_lib PRIVATE
    PYBENCHIDE_VERSION="${PROJECT_VERSION}"
    PYBENCHIDE_SOURCE_GRAMMARS="${PYBENCHIDE_GRAMMARS}")
if(MSVC)
    target_compile_options(pybenchide_lib PRIVATE /W4)
else()
    target_compile_options(pybenchide_lib PRIVATE -Wall -Wextra)
endif()

add_executable(pybenchide src/main.cpp)
# resources/icon is made by scripts/make-icons.py. Windows takes the .exe's
# icon from a resource script, the Mac the bundle's from Resources; the window
# icon main.cpp sets comes from resources.qrc.
if(WIN32)
    target_sources(pybenchide PRIVATE resources/pybenchide.rc)
elseif(APPLE)
    target_sources(pybenchide PRIVATE resources/icon/pybenchide.icns)
    set_source_files_properties(resources/icon/pybenchide.icns PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
endif()
target_link_libraries(pybenchide PRIVATE pybenchide_lib)
target_compile_definitions(pybenchide PRIVATE PYBENCHIDE_VERSION="${PROJECT_VERSION}")
# Read by src/Info.plist.in. scripts/bundle-mac.sh passes the oldest macOS that
# the Qt it uses runs on. Without that the compiler builds for this Mac's own
# macOS and newer, so that is what the bundle has to say: to 0.13.1 it said 11,
# and an older Mac got a crash report rather than "needs a newer macOS".
if(CMAKE_OSX_DEPLOYMENT_TARGET)
    set(PYBENCHIDE_MIN_MACOS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
else()
    set(PYBENCHIDE_MIN_MACOS "11.0")
    if(APPLE)
        execute_process(COMMAND sw_vers -productVersion OUTPUT_VARIABLE PYBENCHIDE_THIS_MACOS
                        OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(PYBENCHIDE_THIS_MACOS MATCHES "^[0-9]+")
            set(PYBENCHIDE_MIN_MACOS "${CMAKE_MATCH_0}.0")
        endif()
    endif()
endif()

# MACOSX_BUNDLE as a TARGET property, not CMAKE_MACOSX_BUNDLE: the global
# switch would make the test binary a .app too. scripts/bundle-mac.sh finds
# pybenchide.app by this target's name.
set_target_properties(pybenchide PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "PyBenchIDE"
    MACOSX_BUNDLE_ICON_FILE "pybenchide.icns"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.anyeditqt.pybenchide"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_COPYRIGHT "Copyright (C) 2026 Scott Peterman. GPLv3."
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/Info.plist.in"
)

# Static PCRE2 must not leak into the dynamic symbol table, or Qt's own
# libpcre2 (via glib) resolves against our copy. Same rule as anyedit.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(pybenchide PRIVATE "LINKER:--exclude-libs,ALL")
endif()

# The grammar corpus beside the binary, where grammarpath.cpp looks first.
if(APPLE)
    set(_res_dir "$<TARGET_BUNDLE_CONTENT_DIR:pybenchide>/Resources")
else()
    set(_res_dir "$<TARGET_FILE_DIR:pybenchide>/Resources")
endif()
add_custom_command(TARGET pybenchide POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_res_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PYBENCHIDE_GRAMMARS}" "${_res_dir}/grammars.json"
    VERBATIM)

# --- benchmarks -------------------------------------------------------------

if(PYBENCHIDE_BUILD_BENCH)
    add_executable(pybenchide_membench scripts/membench/membench.cpp)
    target_link_libraries(pybenchide_membench PRIVATE pybenchide_lib)
    target_compile_definitions(pybenchide_membench PRIVATE PYBENCHIDE_VERSION="${PROJECT_VERSION}")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(pybenchide_membench PRIVATE "LINKER:--exclude-libs,ALL")
    endif()
    # It uses the grammars that are copied beside the app.
    add_dependencies(pybenchide_membench pybenchide)
endif()

# --- tests ------------------------------------------------------------------

if(PYBENCHIDE_BUILD_TESTS)
    add_executable(pybenchide_tests
        tests/main.cpp
        tests/harness.h
        tests/crashtrace.h
        tests/testutil.h
        tests/test_dapclient.cpp
        tests/test_session.cpp
        tests/test_stopgen.cpp
        tests/test_mainwindow.cpp
        tests/test_project.cpp
        tests/test_fileops.cpp
        tests/test_envvars.cpp
        tests/test_panel.cpp
        tests/test_settings.cpp
        tests/test_evaluate.cpp
        tests/test_variablemenu.cpp
        tests/test_language.cpp
        tests/test_assist.cpp
        tests/test_attach.cpp
        tests/test_imported.cpp
        tests/test_instances.cpp
        tests/test_runconfigs.cpp
        tests/test_readme.cpp
        tests/test_tools.cpp
        tests/test_library.cpp
        tests/test_diskwatch.cpp
        tests/test_editmenu.cpp
        tests/test_find.cpp
        tests/test_findinfiles.cpp
        tests/test_settingsdialog.cpp
        tests/test_runs.cpp
        tests/test_editormenu.cpp
        tests/test_splash.cpp
        tests/test_launchenv.cpp
        tests/test_modules.cpp
        tests/test_subprocess.cpp
        tests/test_breakpoints.cpp
        tests/test_newproject.cpp
        tests/test_toolssetup.cpp
        tests/test_gotofile.cpp
        tests/test_tabs.cpp
        tests/test_runtocursor.cpp
        tests/test_status.cpp
        tests/test_outputlinks.cpp
        tests/test_packages.cpp
        tests/test_structure.cpp
        tests/test_lint.cpp
        tests/test_refactor.cpp
        tests/test_jsonrpc.cpp
        tests/test_pluginclient.cpp
        tests/test_plugintab.cpp
        tests/test_pluginterminal.cpp
        tests/test_pluginstore.cpp
    )
    target_link_libraries(pybenchide_tests PRIVATE pybenchide_lib)
    target_compile_definitions(pybenchide_tests PRIVATE
        PYBENCHIDE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
        PYBENCHIDE_VERSION="${PROJECT_VERSION}"
        PYBENCHIDE_PLUGINS="${CMAKE_CURRENT_SOURCE_DIR}/plugins"
        PYBENCHIDE_PYTHON_TESTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/python"
        PYBENCHIDE_SOURCE_GRAMMARS="${PYBENCHIDE_GRAMMARS}")
    # tests/crashtrace.h prints a stack when the tests crash. MSVC's Release has
    # no symbols, so the app's code and the tests get them here; optimisation
    # stays as it was. /OPT puts back what /DEBUG turns off.
    if(WIN32)
        target_link_libraries(pybenchide_tests PRIVATE dbghelp)
    endif()
    if(MSVC)
        target_compile_options(pybenchide_lib PRIVATE /Z7)
        target_compile_options(pybenchide_tests PRIVATE /Z7)
        target_link_options(pybenchide_tests PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    endif()
    add_test(NAME pybenchide COMMAND pybenchide_tests)
    # Offscreen, and a real python with debugpy on PATH. PYBENCHIDE_PYTHON
    # overrides which interpreter the session tests use.
    # One ctest test for the whole suite, so this is the suite's limit. A
    # Windows runner starts Python processes several times slower. Elsewhere
    # 300s was the limit until a macOS runner took 262s of it.
    if(WIN32)
        set(_pybenchide_test_timeout 1200)
    else()
        set(_pybenchide_test_timeout 600)
    endif()
    set_tests_properties(pybenchide PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT ${_pybenchide_test_timeout})
endif()
