# How pybenchide is put together

[README](../README.md) · [Building](BUILDING.md) · [Roadmap](../ROADMAP.md)

```
src/dapclient.*      DAP wire: Content-Length framing, seq -> callback map
src/debugsession.*   one debug run: the debugpy process, the handshake, stops, stepping
src/runprocess.*     one plain run: the interpreter on the script, no debugger
src/runinstance.*    a run configuration's tab and whichever of the two runs it
src/mainwindow.*     editor tabs and the docks; turns the runs' signals into UI. One class,
                     its implementation split by area: mainwindow_{actions,breakpoints,debug,
                     editors,find,language,newproject,panel,project,runs,
                     settings,status}.cpp, with mainwindow_p.h shared
src/project.*        a folder as the project: .pybenchide/project.json and workspace.json
src/projecttree.*    the Project tree, adapted from anyfileqt's navigation pane
src/recents.*        File > Open Recent, in QSettings
src/fsutil.*         natural sort and Reveal in Finder (from anyfileqt), the exclusion matcher, the binary check
src/fileops.*        copy and move jobs, the queue and the file clipboard formats (from anyfileqt)
src/conflictdialog.* Replace / Skip / Keep both (from anyfileqt)
src/pastedialog.*    the tree's Paste dialog: new name and destination
src/findinfiles.*    Edit > Find in Files: the search on a worker thread, and the Find tab
src/appearance.*     View > Appearance: System, Light, Dark, taken from anyeditqt
src/terminaltab.*    a terminal tab: anytermqt's widget and pty session, unmodified
src/appsettings.*    ~/.pybenchide/settings.json: fonts and the tools interpreter, reloaded on save
src/settingsdialog.* File > Settings: the Global and Project tabs
src/interpreterprobe.* what an interpreter is: its version, and whether debugpy, jedi-language-server and ruff import
src/runconfigdialog.* Debug > Edit Run Configurations
src/projectsetup.*   New Project's files and git init, project.json, the venv and install steps
src/toolssetup.*     Set Up Python Tools: which Pythons will do, and the steps
src/toolssetupdialog.* its dialog, shown on the first run and from Help
src/newprojectdialog.* File > New Project and Create Virtual Environment
src/interpreterfinder.* the interpreters on this machine, and their versions
src/interpreterpicker.* the ▾ beside an interpreter field
src/breakpointdialog.* Edit Breakpoint: condition, hit count, log message
src/breakpointswindow.* Debug > View Breakpoints, with the exception breakpoints and Mute
src/toolicons.*      the toolbar's icons, drawn with QPainter in light and dark sets
src/splash.*         the launch splash; its image is resources/splash.png, compiled in
src/launchenv.*      gives the packaged launcher's LD_LIBRARY_PATH and Qt variables back, for child processes
src/evaluatedialog.* Debug > Evaluate Expression
src/valueviewer.*    View Value, and the Quick Documentation window
src/jsonrpcprocess.* a child process spoken to in JSON-RPC over stdio: handshake, requests, cancelling, shutdown
src/pluginmanifest.* a plugin's plugin.json, read and checked
src/pluginstore.*    added plugins on disk, zips, and every plugin's venv
src/pluginsetupdialog.* asked before adding, linking or installing packages; runs pip
src/pluginmanager.*  View > Plugins > Manage Plugins
src/pluginclient.*   one running plugin: its process and docs/PLUGINS.md's protocol
src/plugintab.*      a plugin's tab: the parts it describes as widgets, events back, Stop and Restart
src/plugintable.*    its table: the pages around what is on screen
src/pluginterminal.h a plugin as the far end of anytermqt's terminal
src/terminalkeys.*   the keys a terminal gets before Qt and the shortcuts do
plugins/sqlbench/    SQL Bench, the first reference plugin (Python)
plugins/ssh/         the SSH plugin, the second (Python, paramiko)
plugins/sftp/        the SFTP plugin; five of its files are copies of plugins/ssh's, and a test compares them
resources/python/pybenchide_plugin/  the plugin's side of it, compiled in as a resource
src/lspclient.*      LSP on top of it: starting jedi-language-server or ruff, and what initialize offers
src/languageservice.* the editors' side of LSP: document sync, definition, references, diagnostics
src/codeassist.*     completion, signature help and hover
```

The session runs `python -m debugpy.adapter` (under the tools interpreter when one is set) and speaks DAP over its stdin and stdout, the way VS Code runs debugpy. The adapter then starts the script in answer to a `launch` request, under the interpreter named in it (the project's), with debugpy loaded by path from the adapter's own install. The app makes no TCP connection of its own. An earlier version connected to `debugpy --listen` over localhost TCP, and on a managed Mac that connection was accepted and closed by something that wasn't debugpy, while the same handshake from a terminal Python worked. The script's output comes back as DAP `output` events, and its exit code as an `exited` event. With Run in Terminal, debugpy instead sends a `runInTerminal` reverse request and the app starts debugpy's launcher in a terminal tab.

debugpy differs from a plain reading of the DAP spec in one way, written up in `src/debugsession.h`: it answers `launch` (or `attach`) only after `configurationDone`, so the breakpoints have to be sent without waiting for that answer.

Stop runs in a fixed order: answers to requests already sent (for up to half a second; a request debugpy still holds when the disconnect arrives is answered with a `NoMoreMessages` traceback), then one `disconnect` with `terminateDebuggee`, then nothing else to the adapter; its answer (or the adapter exiting) before stdin is closed; and only after three seconds without a clean exit, a kill of what is still running: the script first, by the pid from debugpy's `process` event, then the adapter. Killing the adapter alone would orphan the script, which runs under debugpy's launcher. A request sent after the disconnect reaches an adapter whose server is gone, and debugpy prints a `NoMoreMessages` traceback for it, so requests made while the run is ending are answered empty without being sent.

The language server is jedi-language-server, started with the tools interpreter, or the project's when none is set (`python -c "...cli()"`, since it has no `__main__`). Under the tools interpreter, `initialize` passes the project's interpreter as `workspace.environmentPath`, and Jedi reads that environment through a subprocess of it. It speaks LSP over stdin and stdout with the same Content-Length framing as DAP. Positions are negotiated in characters (UTF-32), which is what Jedi counts in, and converted from the editor's byte columns. Every edit reaches it as an incremental change made straight from the editor's own change records.

ruff is a second server, `ruff server`, for undefined names and unused imports. `LanguageService` owns a second instance of itself for it, feeds it the same documents, and merges its diagnostics into its own, so the window sees one list per file. It fails on its own: without ruff, everything else works.

The editor needed two additions to anyeditqt, both in its `EditorWidget`: the breakpoint, execution-arrow and line-band API (`addLineMarker`, `markerLaneClicked`, `lineMarkersChanged`, `addRowHighlight`), and `setReadOnly()` for library files. The language features use what it already offers: a `Document` listener, `positionForPoint()`, the caret rectangle, and its undo manager.
