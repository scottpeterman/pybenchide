// src/mainwindow.h
//
// The debugger window: editor tabs from anyeditqt, a toolbar, the project
// tree on the left, three docks on the right (variables, watch, call stack)
// and a tabbed panel along the bottom: Messages (the app's own), Problems,
// the Debugger log while traffic logging is on, one tab per run
// configuration that has been run or debugged, and terminal tabs (anytermqt).
//
// RUNS. Each run configuration (each script, without a project) gets a
// RunInstance: its output tab, and a RunProcess (Run) or DebugSession
// (Debug) behind it. Any number run at once. One of them is SELECTED: the
// one whose tab was last brought forward, or that last started or paused.
// The call stack, variables, watches, Evaluate, hover values, the step
// buttons and the execution arrow all follow the selected one. Breakpoints
// belong to the editors and go to every debug session alike.
//
// All protocol work goes through DebugSession; this class only turns its
// signals into widget state and user actions into its calls.
//
// Without a project, the interpreter, arguments and watches are app-wide, in
// QSettings. With one, they belong to the project: interpreter and arguments
// in .pybenchide/project.json, watches with the open tabs in workspace.json.
#pragma once

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVector>
#include <functional>
#include <memory>

#include "acedqt/editorwidget.h"
#include "acedqt/palette.h"
#include "appearance.h"
#include "appsettings.h"
#include "breakpointdialog.h"
#include "codeassist.h"
#include "evaluatedialog.h"
#include "filewatch.h"
#include "languageservice.h"
#include "valueviewer.h"
#include "debugsession.h"
#include "instances.h"
#include "project.h"
#include "runinstance.h"
#include "settingsdialog.h"
#include "toolssetupdialog.h"
#include "terminaltab.h"

class QAction;
class QComboBox;
class QActionGroup;
class QDockWidget;
class QMenu;
class ProjectTree;
class PluginManager;
class PackagesView;
class PluginSetupDialog;
class PluginStore;
class PluginTab;
struct PluginManifest;
class BreakpointsWindow;
class InterpreterPicker;
class NewProjectDialog;
class RenameDialog;
namespace rename_ {
struct Place;
}
namespace findfiles {
struct FileHits;
}
class QBoxLayout;
class QFrame;
namespace projectsetup { struct Options; }
class QLabel;
class QPushButton;
class FindBar;
class GoToFile;
class FindInFilesPanel;
class LanguageDialog;
class QToolButton;
class StructureView;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QTabWidget;

class QTreeWidget;
class QTreeWidgetItem;

namespace aced {
class Grammar;
}

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Opens `path` in a tab, or brings its tab forward. Null if it cannot be
    // read.
    acedqt::EditorWidget *openPath(const QString &path);
    // Opens it as settings.json's fileAssociations say, for the places a
    // person picks a file: the tree and Go to File. openPath() is for the
    // rest, which need the file in the editor. Null when something else has it.
    acedqt::EditorWidget *openAssociated(const QString &path);
    acedqt::EditorWidget *editorForPath(const QString &path) const;
    acedqt::EditorWidget *currentEditor() const;
    QString pathOf(acedqt::EditorWidget *ed) const;

    // Library code, as the debugger sees it: a file in a site-packages or
    // dist-packages folder (a venv inside the project included), or outside
    // the project root -- the standard library, a system install. Without a
    // project the root is the folder of the script being run.
    bool isLibraryPath(const QString &path) const;
    // Opened read-only by the debugger because it is library code, and not
    // yet unlocked with Edit Anyway.
    bool isLibraryEditor(acedqt::EditorWidget *ed) const { return libraryEditors_.contains(ed); }
    // The bar above the editor that says so, with its Edit Anyway button.
    QWidget *libraryBar() const { return libraryBar_; }

    // Open files changed or deleted on disk. A tab with no unsaved changes is
    // reloaded in place, caret and breakpoints kept by line. One with unsaved
    // changes is left alone and the disk bar above the editor offers Reload
    // or Keep Mine; a deleted file's tab is marked and offers Close or Keep.
    FileWatch *fileWatch() { return &fileWatch_; }
    bool hasDiskConflict(acedqt::EditorWidget *ed) const { return diskConflict_.contains(ed); }
    bool isDeletedOnDisk(acedqt::EditorWidget *ed) const { return diskDeleted_.contains(ed); }
    QWidget *diskBar() const { return diskBar_; }
    // Throws away the tab's text for what is on disk, keeping caret, scroll
    // and breakpoints by line.
    bool reloadFromDisk(acedqt::EditorWidget *ed);

    // File → Save As without its dialog: the tab is `path` from here on, and
    // the file it was stays as it was last saved. False when it cannot be
    // written, or another tab has it open.
    bool saveEditorAs(acedqt::EditorWidget *ed, const QString &path);
    // File → Save All: every tab with unsaved changes. One changed on disk is
    // still asked about. False if any was not saved.
    bool saveAll();

    // The language `ed` is coloured as, chosen by hand: kept until the tab
    // closes. With `forAll`, for every file of its kind, in settings.json.
    void setLanguage(acedqt::EditorWidget *ed, const QString &mode, bool forAll);
    void languageDialog();
    // For tests: stands in for the dialog's exec().
    void setLanguageDialogHandler(std::function<bool(LanguageDialog *)> f) {
        languageHandler_ = std::move(f);
    }

    // View → Structure.
    StructureView *structureView() const { return structure_; }
    QDockWidget *structureDock() const { return structureDock_; }

    // A traceback's line in a run's output: opens it, library code read-only
    // as the debugger does. Back returns.
    void openOutputLink(const QString &path, int row);

    // Edit → Go to Line, without its dialog: "42" or "42:7", 1-based. False
    // for text that is not a line number.
    bool goToLine(acedqt::EditorWidget *ed, const QString &spec);
    // The find / replace strip under the editor tabs (Edit → Find, Replace).
    FindBar *findBar() const { return findBar_; }
    // Edit → Find (false) or Replace (true): opens the bar on the tab in front,
    // seeded from a one-line selection.
    void showFind(bool withReplace);
    // Reload / Keep Mine on the bar, for a conflicted tab; Close / Keep for a
    // deleted one.
    void resolveDiskBar(acedqt::EditorWidget *ed, bool takeDisk);

    // Edit → Find in Files: the Find tab in the bottom panel, opened (made on
    // first use) with the editor's one-line selection in its field, which is
    // then searched at once. Without a selection the field keeps its text
    // and takes the focus. Searches the project; without one, the folder of
    // the file in front.
    void showFindInFiles(bool replace = false);
    FindInFilesPanel *findInFilesPanel() const { return findFiles_; }
    // Where Find in Files searches now; empty with neither a project nor a
    // saved file in front.
    QString searchRoot() const;

    // The editor's right-click menu at a viewport point, built but not shown.
    // In the text: Run / Debug the file, the clipboard, Toggle Comment, Go to
    // Definition and Find References, then the debugger's Toggle Breakpoint,
    // Evaluate Expression and Add to Watches. A click outside the selection
    // first moves the caret there, as PyCharm and VS Code do, so every entry
    // acts on what was clicked. In the marker lane: that row's breakpoint.
    // The caller owns the menu.
    QMenu *buildEditorMenu(acedqt::EditorWidget *ed, const QPoint &viewportPos);
    void addBreakpointEntries(QMenu *menu, acedqt::EditorWidget *ed, int row);
    // What Evaluate and Add to Watches act on: a one-line selection, or the
    // dotted name at the caret. Empty when there is neither.
    QString expressionAtCaret(acedqt::EditorWidget *ed) const;

    // Breakpoint rows (0-based) of one editor that are sent to the adapter:
    // enabled and unverified, not disabled.
    static QVector<int> breakpointLines(const acedqt::EditorWidget *ed);
    void toggleBreakpoint(acedqt::EditorWidget *ed, int row);

    // --- breakpoint properties (src/mainwindow_breakpoints.cpp) -------------
    // Every breakpoint row, enabled or disabled, sorted.
    static QVector<int> allBreakpointRows(const acedqt::EditorWidget *ed);
    // Condition, hit count and log message of the breakpoint on `row`; empty
    // for a plain one or none.
    BreakpointProps breakpointProps(acedqt::EditorWidget *ed, int row) const;
    void setBreakpointProps(acedqt::EditorWidget *ed, int row, const BreakpointProps &props);
    static bool isBreakpointEnabled(const acedqt::EditorWidget *ed, int row);
    void setBreakpointEnabled(acedqt::EditorWidget *ed, int row, bool on);
    void removeBreakpoint(acedqt::EditorWidget *ed, int row);
    void removeAllBreakpoints();
    // What a debug run is sent for this editor: its enabled breakpoints with
    // their properties, or nothing while breakpoints are muted.
    QVector<DebugSession::SourceBreakpoint> sourceBreakpoints(acedqt::EditorWidget *ed) const;
    // Edit Breakpoint: the dialog for the breakpoint on `row`, or for a new
    // one if the row has none (added only on OK).
    void editBreakpoint(acedqt::EditorWidget *ed, int row);
    // Tests answer the dialog through this instead of exec(): set the
    // fields, return true for OK. Null: the dialog is modal as normal.
    void setBreakpointDialogHandler(std::function<bool(BreakpointDialog *)> fn) {
        bpDialogHandler_ = std::move(fn);
    }
    void showBreakpointsWindow();
    BreakpointsWindow *breakpointsWindow() const;
    // Paths of the open files that have breakpoints, sorted.
    QStringList breakpointFiles() const;
    bool breakpointsMuted() const;
    // The filters every debug run gets: from raised, uncaught and
    // user-uncaught.
    QStringList exceptionFilters() const;
    QAction *muteBreakpointsAction() const { return muteAct_; }
    QAction *raisedExceptionsAction() const { return raisedAct_; }
    QAction *uncaughtExceptionsAction() const { return uncaughtAct_; }
    QAction *userUncaughtExceptionsAction() const { return userUncaughtAct_; }
    // The marker lane's tooltip for `row`: the breakpoint and its properties.
    QString breakpointTip(acedqt::EditorWidget *ed, int row) const;

    // --- new projects and venvs (src/mainwindow_newproject.cpp) -------------
    // File > New Project: the dialog, then the folder, main.py, .gitignore,
    // git init and project.json, the project opened, and the venv and
    // installs started in the Setup tab.
    void newProject();
    // File > Create Virtual Environment, and the venv bar's button.
    void createVenv();
    // Runs the setup steps for `o` in the Setup tab. False if there are none,
    // one is already running, or the interpreter cannot be started.
    bool startProjectSetup(const projectsetup::Options &o);
    TerminalTab *setupTerminal() const { return setupTerm_; }
    // View > Packages: the bottom panel's tab, made on first use.
    PackagesView *showPackages();
    PackagesView *packagesView() const { return packages_; }
    // The open project has requirements.txt or pyproject.toml, no venv and no
    // interpreter set: what the venv bar offers to fix.
    bool projectNeedsVenv() const;
    QWidget *venvBar() const;
    // Tests answer New Project and Create venv through this instead of
    // exec(): set the fields, return true for Create.
    void setRenameDialogHandler(std::function<bool(RenameDialog *)> fn) {
        renameHandler_ = std::move(fn);
    }
    void setNewProjectDialogHandler(std::function<bool(NewProjectDialog *)> fn) {
        npHandler_ = std::move(fn);
    }
    // The ▾ beside an interpreter field, with this project's venvs.
    InterpreterPicker *addInterpreterPicker(QLineEdit *field, QWidget *parent);

    void addWatch(const QString &expression);
    QStringList watchExpressions() const;

    // A folder as the project: its tree on the left, its root the working
    // directory for runs, its tabs and watches restored. Saves and closes the
    // project open now first; false if that was cancelled (unsaved changes)
    // or the folder cannot be used.
    // One that another window has is brought forward there instead; false.
    bool openProject(const QString &dir);
    // What the menus do: with a project open here it asks which window, and
    // with programs running here it can only be another one.
    void openProjectAsking(const QString &dir);
    enum class Where { Here, NewWindow, Nowhere };
    // Both replaced by tests, which have nobody to answer and start nothing.
    void setWhereToOpen(std::function<Where(const QString &root, bool here)> f) {
        whereToOpen_ = std::move(f);
    }
    void setWindowLauncher(std::function<bool(const QString &folder, QString *error)> f) {
        launchWindow_ = std::move(f);
    }
    // Another pybenchide, with this folder as its project, or none.
    void newWindow(const QString &folder = QString());
    // False if cancelled over unsaved changes.
    bool closeProject();
    // At launch: the project open when the app last closed, if the setting
    // allows and the folder still exists.
    bool reopenLastProject();
    Project *project() const { return project_.get(); }
    ProjectTree *projectTree() const { return tree_; }
    // Opens path and starts debugging it. Right-click > Debug in the tree.
    // In a project, the file's run configuration (added if it has none) is
    // selected first, so the next Start runs it again.
    void debugFile(const QString &path);
    // The same, for Run: right-click > Run in the tree.
    void runFile(const QString &path);

    // The toolbar's run configuration box: the project's configurations,
    // then Current File, then Edit Configurations. Start runs what it shows.
    QComboBox *runConfigBox() const { return runCombo_; }
    // Selects a configuration by name; empty is Current File.
    void selectRunConfig(const QString &name);
    // Run > Edit Configurations. Modal; true if OK changed anything.
    bool editRunConfigs();

    // View > Appearance. Saved app-wide. The editor follows: the dark palette
    // (Tomorrow Night) on a dark result, the light one (Dayfold) on a light.
    void setAppearance(appearance::Mode m);
    appearance::Mode appearanceMode() const { return appearance_; }
    bool isDark() const { return dark_; }
    const acedqt::Palette &editorPalette() const { return palette_; }

    // F5: continue the selected run if it is paused and is the configuration
    // the toolbar's box shows; otherwise debug that configuration (Current
    // File: the current tab's script, which then becomes a configuration).
    void startOrContinue();
    // What F5 does now: true for Continue, false for Debug.
    bool startContinues() const;
    // What Run and Debug would start, for their labels: the selected
    // configuration's name, or the file in front. Empty with nothing to run.
    QString targetTitle() const;
    // Debug or Run the selected run configuration. If it is already running,
    // asks whether to stop and rerun it (see setRerunConfirmation()).
    // `ask`: whether a run of it that is going needs a yes to be stopped.
    void launch(RunInstance::Mode mode, bool ask = true);
    void removeIfOnce(const QString &path, int row);
    // Stops the selected run; with that one idle and exactly one other
    // running, that one.
    void stopDebugging();
    void stopAll();

    // The selected run's debug session; null when nothing is selected or the
    // selected run is a plain Run. With child processes, the one the panes
    // follow (RunInstance::activeSession()).
    DebugSession *session() const { return current_ ? current_->activeSession() : nullptr; }
    // The selected run's debug session if it is paused; null otherwise.
    DebugSession *pausedSession() const {
        DebugSession *d = session();
        return d && d->state() == DebugSession::State::Stopped ? d : nullptr;
    }
    // The selected run, debug or not.
    RunInstance *currentRun() const { return current_; }
    QList<RunInstance *> runs() const { return runs_; }
    // A run configuration's instance, by key: its name in a project, the
    // script's path without one. Null if it has never been started.
    RunInstance *runFor(const QString &key) const;
    // Any run, debug or not, still going.
    bool isRunning() const;
    int activeRunCount() const;
    // Makes `inst` the one the debug panes and buttons follow, and brings its
    // tab forward.
    void selectRun(RunInstance *inst);
    // What to do with a file that is not text, or is very large. Cancel is
    // also a closed dialog.
    enum class OpenChoice { Cancel, AsText, System, Reveal };
    // Defaults to a message box; tests replace it.
    void setSystemOpener(std::function<bool(const QString &path)> f) {
        systemOpener_ = std::move(f);
    }
    void setOpenQuestion(std::function<OpenChoice(const QString &path, bool binary)> f) {
        openQuestion_ = std::move(f);
    }
    // Asked once for every tab about to close with unsaved changes: true to
    // discard them. Defaults to a message box; tests replace it.
    void setDiscardConfirmation(std::function<bool(const QStringList &names)> f) {
        confirmDiscard_ = std::move(f);
    }
    // The tab bar's right-click menu for tab `index`, not executed.
    QMenu *buildTabMenu(int index);
    // The tabs closed by hand, last first: file and caret. False when none
    // is left to reopen.
    bool reopenClosedTab();
    // Points added to settings.json's editor font size, by View > Zoom.
    int editorZoom() const { return editorZoom_; }
    void setEditorZoom(int points);
    // View > Zoom: 1 in, -1 out, 0 back. A plugin's picture has its own.
    void zoomCurrent(int by);
    void showGoToFile();

    // --- plugins (src/mainwindow_plugins.cpp, docs/PLUGINS.md) --------------
    // Added ones are copies under plugins/ beside settings.json, linked ones
    // are used where they are; both have their packages in a venv there.
    PluginStore pluginStore() const;
    // Asks, then adds the plugin in a folder or a zip, in place of the one
    // there with its id. Null with *error when it can't be used.
    PluginSetupDialog *addPlugin(const QString &from, QString *error);
    // Uses the plugin in `dir` where it is. Nothing of it runs until its tab
    // is opened. False with *error when plugin.json can't be used, or another
    // linked folder's plugin has its id. An added one with it is passed over.
    bool linkPlugin(const QString &dir, QString *error);
    void unlinkPlugin(const QString &dir);
    QStringList linkedPlugins() const;
    // Deletes an added one, its packages, and what it saved if `withData`.
    // False with *error while a tab of it is open.
    bool removePlugin(const QString &id, bool withData, QString *error);
    // Opens a tab for the plugin `id`; each has a process of its own. Null if
    // there is no such plugin, or its packages have to be installed first:
    // pluginSetupDialog() then asks, and opens it when they are.
    PluginTab *openPlugin(const QString &id);
    // Opens `path` in that plugin: in its tab, if it has one that is not busy.
    PluginTab *openInPlugin(const QString &id, const QString &path);
    // The plugins there are, linked ones first; with a path, those whose
    // plugin.json says they open such files.
    QVector<PluginManifest> plugins(const QString &openingPath = QString()) const;
    PluginSetupDialog *pluginSetupDialog() const;
    PluginManager *showPluginManager();
    QList<PluginTab *> pluginTabs() const;
    PluginTab *currentPluginTab() const;
    // Asked before closing tabs whose plugins are working or say they would
    // lose something. Defaults to a message box; tests replace it.
    void setPluginCloseConfirmation(std::function<bool(const QStringList &names)> f) {
        confirmPluginClose_ = std::move(f);
    }
    GoToFile *goToFile() const { return goToFile_; }
    // Continues the paused process to `row` (0-based) of `ed`.
    void runToRow(acedqt::EditorWidget *ed, int row);
    // Starts the selected run again as it was, Run or Debug, stopping it
    // first if it is going. Pressing Rerun is the yes: it does not ask.
    void rerun();
    // Asked before stopping a running configuration to start it again: true
    // to go ahead. Defaults to a message box; tests replace it.
    void setRerunConfirmation(std::function<bool(const QString &title)> f) {
        confirmRerun_ = std::move(f);
    }
    QTreeWidget *variablesTree() const { return vars_; }
    QTreeWidget *watchTree() const { return watch_; }
    QListWidget *stackView() const { return stack_; }
    // Above the call stack: the selected run's processes, shown only when it
    // has more than one.
    QComboBox *processBox() const { return processBox_; }
    // Debug > Attach to Subprocesses.
    QAction *subprocessAction() const { return subProcAct_; }
    // The Messages tab: the app's own messages, never a program's output.
    QPlainTextEdit *consoleView() const { return console_; }
    // The selected run's output; null with no run selected.
    QPlainTextEdit *runConsole() const { return current_ ? current_->console : nullptr; }
    QLineEdit *pythonField() const { return pythonEdit_; }
    QLineEdit *argsField() const { return argsEdit_; }
    // The selected debug run's REPL line; null without one.
    QLineEdit *replField() const { return current_ ? current_->repl : nullptr; }

    // The bottom panel. Tab 0 is Messages and tab 1 Problems, always there;
    // the Debugger log follows while Log Debugger Traffic is on; run tabs and
    // terminal tabs after that.
    QTabWidget *bottomPanel() const { return panel_; }
    QPlainTextEdit *debugLogView() const { return debugLog_; }
    // A new local shell tab, in the project root (the home folder without a
    // project), with the project's venv activated. Null if it cannot start;
    // the Console says why.
    TerminalTab *newTerminal();
    QList<TerminalTab *> terminals() const;
    // The terminal tab the selected run's last Run in Terminal used, if it is
    // still open.
    TerminalTab *runTerminal() const { return current_ ? current_->terminal.data() : nullptr; }
    QAction *runInTerminalAction() const { return runInTermAct_; }

    // ~/.pybenchide/settings.json. Its fonts are applied when the window is
    // built and again whenever the file changes.
    AppSettings *appSettings() { return &settings_; }
    // File > Settings: Global and Project tabs, opened (or brought forward)
    // on `tab`. Not modal to the app, so the window keeps painting behind it;
    // Apply and OK go through applySettings().
    SettingsDialog *openSettingsDialog(int tab = 0);
    SettingsDialog *settingsDialog() const { return settingsDialog_; }
    // Help > Set Up Python Tools, and the first run: makes the tools venv
    // and sets tools.python to it. Opened, or brought forward.
    ToolsSetupDialog *openToolsSetup();
    ToolsSetupDialog *toolsSetupDialog() const { return toolsSetup_; }
    // Writes and applies what the dialog holds: settings.json (fonts, tools
    // interpreter, splash) through AppSettings::write(), the appearance, the
    // interpreter without a project, and the project's interpreter and
    // exclusions to project.json. False, with the reason, if settings.json
    // could not be written; nothing else is changed then.
    bool applySettings(SettingsDialog *d, QString *error);
    QFont editorFont() const;
    // The terminals, and the Console, Debugger log and REPL line with them.
    QFont terminalFont() const;
    void applyFonts();

    // Debug > Evaluate Expression. Opens the dialog (or brings it forward)
    // with the editor's selection, or the dotted name under the caret, in the
    // field. Null when not paused.
    // With `expression`, the dialog opens on it and evaluates it at once:
    // Evaluate Expression from a variable's context menu, or from an item of
    // the dialog's own result, which re-centres the dialog there.
    EvaluateDialog *openEvaluate(const QString &expression = QString());
    EvaluateDialog *evaluateDialog() const { return evalDialog_; }
    void evaluateInDialog(const QString &expression);
    // The expression at `column` (a UTF-8 byte offset, as aced counts) of
    // `line`: the dotted name the caret is in or just after, such as
    // "self.conn.host". Empty when there is none.
    static QString expressionAt(const std::string &line, int column);

    // --- language server (Phase 4) ------------------------------------------
    LanguageService *languageService() { return &lang_; }
    // (Re)starts jedi-language-server for the project (or the current file's
    // folder) under the project's interpreter.
    void restartLanguageServer();
    // F12 / Cmd+B / Cmd+click. One target opens it; several are listed in the
    // References tab.
    void goToDefinition(acedqt::EditorWidget *ed, aced::Position at);
    // Shift+F12 / Alt+F7: every use, in the References tab.
    void findReferences(acedqt::EditorWidget *ed, aced::Position at);
    // Asks for a new name for what is at `at`, showing every place it is used.
    void renameSymbol(acedqt::EditorWidget *ed, aced::Position at);
    // All of them, in tabs and in files that are not open, or none: false if
    // one has changed since it was searched, or can't be written.
    bool applyRename(const QVector<rename_::Place> &places, const QString &from,
                     const QString &to);
    // Replaces these matches with `to`, asking first if some of the files are
    // not open.
    void replaceInFiles(const QVector<findfiles::FileHits> &files, const QString &to);
    void setReplaceQuestionHandler(std::function<bool(const QString &)> fn) {
        replaceHandler_ = std::move(fn);
    }
    // ruff format, on the tab's text. Changes only the lines that differ.
    void reformatFile(acedqt::EditorWidget *ed);
    // Opens `path` with the caret at `at`, remembering where it was so Back
    // returns there.
    acedqt::EditorWidget *jumpTo(const QString &path, aced::Position at);
    bool navigateBack();
    QTreeWidget *problemsView() const { return problems_; }
    QTreeWidget *referencesView() const { return refs_; }
    // Where `ed`'s problems are underlined, as the edits since have moved them.
    QVector<aced::Range> squiggles(acedqt::EditorWidget *ed) const;
    // How long diagnostics wait for typing to pause, in ms. For tests.
    void setDiagnosticsDelay(int ms) { diagTimer_.setInterval(ms); }
    CodeAssist *codeAssist() const { return assist_; }

    // View Value: the item's whole value in its own window, fetched with the
    // "clipboard" context so it is not cut short. Null if the item has no
    // value to show.
    ValueViewer *viewValue(QTreeWidgetItem *item);
    // What evaluates to the item: its evaluateName from the adapter, or a
    // watch's or the dialog result's own expression. Empty for groups such as
    // "special variables".
    QString expressionOf(QTreeWidgetItem *item) const;
    int currentFrameId() const { return currentFrameId_; }

Q_SIGNALS:
    // A breakpoint was added, removed, enabled, disabled or edited, or a tab
    // with breakpoints closed. The Breakpoints window listens.
    void breakpointsChanged();
    // The Setup tab's steps ended: 0 when every one succeeded.
    void projectSetupFinished(int exitCode);

protected:
    void closeEvent(QCloseEvent *e) override;
    // Follows the desktop while the appearance is System. Not
    // QStyleHints::colorSchemeChanged, which is Qt 6.5+: ApplicationPalette-
    // Change and ThemeChange are delivered on every Qt 6.
    bool event(QEvent *e) override;

private:
    void buildActions();
    void buildDocks();
    void loadSettings();
    void saveSettings();
    void loadAppRunSettings();
    // settings.json was (re)loaded: fonts, and the language server when the
    // tools interpreter changed.
    void applyAppSettings();
    void captureWorkspace();
    void restoreWorkspace();
    void setWatches(const QStringList &expressions);
    void updatePythonPlaceholder();
    // The interpreter that the project's code runs under, or the Python box's.
    QString projectPython() const;
    // Runs the steps in the Setup tab with `python` running the runner, in
    // `folder`. What it was is what the status line calls it.
    bool runInSetupTab(const QVector<QStringList> &steps, const QString &python,
                       const QString &folder, const QString &what);
    void applyEditorColors(bool dark);
    void rebuildRecentMenu();
    void openFolderDialog();
    // Asks once about every modified tab; then closes them all.
    bool closeAllTabs();
    // The same for some of them; by hand, so Reopen Closed Tab has them.
    bool closeTabs(const QList<acedqt::EditorWidget *> &eds);
    bool mayDiscard(const QList<acedqt::EditorWidget *> &eds);
    // Editors and plugin tabs together: the tab menu's.
    bool closeAnyTabs(const QList<QWidget *> &tabs);
    bool mayClosePlugins(const QList<PluginTab *> &tabs);
    void forceClosePlugin(PluginTab *tab);
    void buildPluginMenu(QMenu *view);
    void rebuildPluginMenu();
    // The linked or added plugin `id` that is used; not valid if there is none.
    PluginManifest findPlugin(const QString &id) const;
    QWidget *pluginDialogParent();
    PluginSetupDialog *newPluginSetup(PluginSetupDialog *dialog);
    // Null, raising the one that is open, while there is one. `then` runs
    // when they are in.
    PluginSetupDialog *installPluginPackages(const PluginManifest &plugin,
                                             std::function<void()> then);
    void addPluginFrom(const QString &path);
    void linkPluginDialog();
    void removePluginDialog(const QString &dir);
    void refreshPluginManager();
    // The Python that makes the venvs and runs plugins that require nothing.
    QString pluginPython() const;
    bool pluginRunning(const QString &id) const;
    void updatePluginTab(PluginTab *tab);
    void noteClosed(acedqt::EditorWidget *ed);
    OpenChoice askHowToOpen(const QString &path, bool binary);
    void forceCloseEditor(acedqt::EditorWidget *ed);
    void onPathRenamed(const QString &from, const QString &to);
    void onPathRemoved(const QString &path);
    void updateActions();
    void updateTitle();
    void rebuildRunCombo();
    // The toolbar's icons, for the current appearance, and its tooltips
    // with each action's shortcut.
    void applyToolIcons();
    // The Args field edits the selected configuration's arguments, or
    // Current File's. storeArgs() writes the field to whichever it was
    // loaded from; loadArgs() fills it from the selection.
    void storeArgs();
    void loadArgs();

    // What Run and Debug would start now: from the selected configuration,
    // or the tab in front. False (with a message) if there is nothing to run
    // or a modified tab could not be saved.
    struct Target {
        QString key;
        QString title;
        QString script;
        QString module;  // set: python -m module, and script is empty
        QString attach;  // set: the address to attach to; cwd is the local folder
        QString remoteRoot;
        QString args;
        QString cwd;
        QString python;
        // The configuration's environment (src/envvars.h), resolved: values,
        // and for the Output line each name and where it came from.
        QList<QPair<QString, QString>> env;
        QStringList envSources;
        QStringList envWarnings;
    };
    bool resolveTarget(Target *t);
    // The key Run and Debug would use now, without saving anything.
    QString selectedKey() const;
    RunInstance *createRun(const QString &key, const QString &title);
    void wireEngines(RunInstance *inst);
    void startRun(RunInstance *inst, RunInstance::Mode mode, const Target &t);
    void removeRun(RunInstance *inst);
    void updateRunTab(RunInstance *inst);
    RunInstance *runForWidget(QWidget *w) const;
    // Every debug session that is running, whichever run it belongs to.
    QList<DebugSession *> liveDebugSessions() const;
    void showPaused(RunInstance *inst);
    void updateStateLabel();
    void rebuildStopMenu();

    void onRunState(RunInstance *inst, DebugSession::State s);
    // Each process of a debug run, the root and every child, once.
    void wireProcess(RunInstance *inst, DebugSession *d);
    void onStopped(RunInstance *inst, DebugSession *d, const QString &reason,
                   const QString &description, const QVector<DebugSession::StackFrame> &frames);
    void onResumed(RunInstance *inst, DebugSession *d);
    void onProcessRemoved(RunInstance *inst, bool wasFocus);
    // Puts `d`'s pause (or nothing, if it is running) in the panes.
    void focusProcess(RunInstance *inst, DebugSession *d);
    void refreshProcessBox();
    void onTerminated(RunInstance *inst, int exitCode, bool killed);
    void setTrafficLogging(bool on);
    void onBreakpointsUpdated(const QString &path, const QVector<int> &requested,
                              const QVector<DebugSession::BreakpointResult> &results);
    void onMarkersChanged(acedqt::EditorWidget *ed);
    void flushBreakpoints();

    void selectFrame(int index);
    // openPath() for a stack frame: a library file not already open comes up
    // read-only, behind the library bar.
    acedqt::EditorWidget *openFramePath(const QString &path);
    void unlockLibraryEditor(acedqt::EditorWidget *ed);
    void updateLibraryBar();
    void onDiskChanged(const QString &path);
    void onDiskRemoved(const QString &path);
    void updateDiskBar();
    void updateTabLabel(acedqt::EditorWidget *ed);
    void buildEditMenu();
    void syncEditActions();
    void goToLineDialog();
    void clearExecution();
    void clearPausedViews();
    void refreshWatches();
    void evaluateWatch(QTreeWidgetItem *item);
    // A tree item whose children come from a variablesReference.
    void setLazyChildren(QTreeWidgetItem *item, int ref);
    void fillChildren(QTreeWidgetItem *item);
    void addVariableItems(QTreeWidgetItem *parent, const QVector<DebugSession::Variable> &vars);
    // Right-click in Variables, Watch or the Evaluate dialog's result.
    void showVariableMenu(QTreeWidget *tree, const QPoint &pos);

    void appendConsole(const QString &text, bool isError);
    void appendRun(RunInstance *inst, const QString &text, bool isError);
    void appendTo(QPlainTextEdit *view, const QString &text, bool isError);
    void appendLog(const QString &text);
    void updateLanguageStatus();
    void refreshProblems();
    void showSquiggles(acedqt::EditorWidget *ed);
    void showReferences(const QString &title, const QVector<LanguageService::Location> &locs);
    void showPosition(acedqt::EditorWidget *ed, aced::Position at);
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closePanelTab(int index);
    void applyTerminalColors(TerminalTab *t);
    // A run's script in its own terminal tab, named after the script and
    // reused by that run's next start: debugpy's runInTerminal for Debug,
    // the interpreter itself for Run.
    TerminalTab *launchInTerminal(RunInstance *inst, const QStringList &args, const QString &cwd,
                                  const QStringList &env, QString *error);
    void runRepl(RunInstance *inst);
    bool saveEditor(acedqt::EditorWidget *ed);
    // Changes files, in tabs and on disk, all of them or none. Each function
    // gets a file's text and changes it, or returns false if the text is not
    // what it was. False, with the reason shown after `nothing`, if any does,
    // or can't be written. `note` gets what is left to say when it worked.
    using FileChange = std::function<bool(QByteArray *)>;
    bool changeFiles(const QMap<QString, FileChange> &changes, const QString &nothing,
                     QString *note);
    void openDialog();
    void closeTab(int index);
    void resetBreakpointKinds();

    QList<RunInstance *> runs_;
    QPointer<RunInstance> current_;
    std::function<bool(const QString &)> confirmRerun_;
    AppSettings settings_;
    LanguageService lang_;
    CodeAssist *assist_ = nullptr;  // completion, signature help, hover
    QLabel *lspLabel_ = nullptr;
    QTreeWidget *problems_ = nullptr;
    QTreeWidget *refs_ = nullptr;
    QHash<acedqt::EditorWidget *, QVector<int>> squiggles_;  // underline ids
    // Diagnostics are shown once typing has paused, not as each keystroke
    // makes the line a syntax error ("conn." mid-word). Restarted by edits
    // while it runs.
    QTimer diagTimer_;
    struct NavPoint {
        QString path;
        aced::Position at;
    };
    QVector<NavPoint> back_;
    QFont baseUiFont_;  // the platform's, before settings.json changed it
    std::unique_ptr<Project> project_;
    QSet<QString> linterErrors_;  // already said in Messages
    QStringList lspLintRules_;    // and the rules ruff was
    QString lspToolsPython_;  // tools.python the language server was started with
    QString defaultPython_;  // a session's own default, before any setPython()
    bool restoring_ = false; // a project's state is being put back: don't save
    appearance::Mode appearance_ = appearance::Mode::System;
    bool dark_ = false;      // what the appearance resolved to
    QActionGroup *appearanceGroup_ = nullptr;
    std::unique_ptr<aced::Grammar> grammar_;
    acedqt::Palette palette_;

    QTabWidget *tabs_ = nullptr;
    QListWidget *stack_ = nullptr;
    QComboBox *processBox_ = nullptr;
    QTreeWidget *vars_ = nullptr;
    QTreeWidget *watch_ = nullptr;
    QLineEdit *watchInput_ = nullptr;
    QPlainTextEdit *console_ = nullptr;  // Messages
    QTabWidget *panel_ = nullptr;
    QPlainTextEdit *debugLog_ = nullptr;
    // mainwindow_status.cpp: the caret's place, the language and Structure.
    void buildStatus();
    void buildStructure();
    void updateStatus();        // the caret, coalesced
    void refreshStructure();    // asks the language server
    QString modeForPath(const QString &path) const;
    QStringList languages() const;  // the grammar's, for a file
    void applyFileTypes();      // to the open tabs, after settings.json changed
    // The tab under `oldKey` is `newKey`'s now: everything kept by path.
    void rekeyEditor(const QString &oldKey, const QString &newKey, acedqt::EditorWidget *ed);
    void saveAsDialog();
    QToolButton *positionBtn_ = nullptr;
    QToolButton *languageBtn_ = nullptr;
    QTimer statusTimer_;
    StructureView *structure_ = nullptr;
    QDockWidget *structureDock_ = nullptr;
    QTimer structureTimer_;
    int structureGen_ = 0;
    QSet<acedqt::EditorWidget *> handMode_;  // language chosen for the tab
    std::function<bool(LanguageDialog *)> languageHandler_;
    QAction *saveAsAct_ = nullptr;
    QAction *saveAllAct_ = nullptr;
    QAction *languageAct_ = nullptr;
    QSet<acedqt::EditorWidget *> libraryEditors_;
    QWidget *libraryBar_ = nullptr;
    QLabel *libraryBarText_ = nullptr;
    bool openingLibrary_ = false;  // openPath() from a frame: not a recent file
    FileWatch fileWatch_;
    QSet<acedqt::EditorWidget *> diskConflict_;  // changed on disk under unsaved edits
    QSet<acedqt::EditorWidget *> diskDeleted_;   // the file is gone
    QSet<acedqt::EditorWidget *> diskDeletedKept_;  // ...and Keep was chosen: no bar
    QWidget *diskBar_ = nullptr;
    QLabel *diskBarText_ = nullptr;
    QPushButton *diskTake_ = nullptr;  // Reload, or Close for a deleted file
    QPushButton *diskKeep_ = nullptr;  // Keep Mine, or Keep
    QLineEdit *pythonEdit_ = nullptr;
    QLineEdit *argsEdit_ = nullptr;
    QComboBox *runCombo_ = nullptr;
    QAction *editRunAct_ = nullptr;
    QString argsOwner_;  // the configuration the Args field shows; empty: Current File
    QLabel *stateLabel_ = nullptr;
    ProjectTree *tree_ = nullptr;
    QDockWidget *treeDock_ = nullptr;
    QMenu *recentMenu_ = nullptr;

    QAction *openAct_ = nullptr;
    QAction *openFolderAct_ = nullptr;
    QAction *closeProjectAct_ = nullptr;
    instances::Claim claim_;  // on project_, so that no other window opens it
    std::function<Where(const QString &, bool)> whereToOpen_;
    std::function<bool(const QString &, QString *)> launchWindow_ = instances::launch;
    QAction *saveAct_ = nullptr;
    QAction *startAct_ = nullptr;  // F5: Resume if paused, else Debug; no menu item
    QAction *runAct_ = nullptr;
    QAction *debugAct_ = nullptr;
    QAction *resumeAct_ = nullptr;
    QAction *stopAct_ = nullptr;
    QAction *rerunAct_ = nullptr;
    QAction *runToAct_ = nullptr;
    QAction *stopAllAct_ = nullptr;
    QMenu *stopMenu_ = nullptr;
    QAction *raisedAct_ = nullptr;
    QAction *uncaughtAct_ = nullptr;
    QAction *userUncaughtAct_ = nullptr;
    QAction *muteAct_ = nullptr;
    QAction *newProjectAct_ = nullptr;
    QAction *createVenvAct_ = nullptr;
    QFrame *venvBar_ = nullptr;
    QLabel *venvBarText_ = nullptr;
    QPointer<TerminalTab> setupTerm_;
    QString setupRunner_;  // the runner script, written once per session
    QSet<QString> venvBarDismissed_;  // project roots, for this session
    std::function<bool(NewProjectDialog *)> npHandler_;
    std::function<bool(RenameDialog *)> renameHandler_;
    std::function<bool(const QString &)> replaceHandler_;
    bool runNewProjectDialog(NewProjectDialog *dlg);
    void updateVenvBar();
    void buildVenvBar(QWidget *central, QBoxLayout *layout);
    QAction *editBpAct_ = nullptr;
    QAction *viewBpAct_ = nullptr;
    QLabel *muteLabel_ = nullptr;
    QPointer<BreakpointsWindow> bpWindow_;
    std::function<bool(BreakpointDialog *)> bpDialogHandler_;
    // Properties by marker id: the editor's markers carry no data, and an id
    // follows its marker through edits. Carried to the new id where a
    // marker is re-added (adapter moves, reload from disk).
    QHash<acedqt::EditorWidget *, QHash<int, BreakpointProps>> bpProps_;
    // Breakpoint marker ids on a row, without the execution arrow.
    QVector<int> breakpointIdsOnRow(acedqt::EditorWidget *ed, int row) const;
    // A new run's exception filters and every live run's, after a change.
    void applyExceptionFilters();
    QAction *pauseAct_ = nullptr;
    QAction *overAct_ = nullptr;
    QAction *intoAct_ = nullptr;
    QAction *outAct_ = nullptr;
    QAction *bpAct_ = nullptr;
    QAction *evalAct_ = nullptr;
    QAction *gotoDefAct_ = nullptr;
    QAction *refsAct_ = nullptr;
    QAction *renameAct_ = nullptr;
    QAction *reformatAct_ = nullptr;
    QAction *backAct_ = nullptr;
    // Edit menu. Undo to Select All, Indent and Unindent show their keys but
    // never take them (see buildEditMenu()); the rest are bound to the editor
    // area only.
    QAction *undoAct_ = nullptr;
    QAction *redoAct_ = nullptr;
    QAction *cutAct_ = nullptr;
    QAction *copyAct_ = nullptr;
    QAction *pasteAct_ = nullptr;
    QAction *selectAllAct_ = nullptr;
    QAction *indentAct_ = nullptr;
    QAction *unindentAct_ = nullptr;
    QAction *commentAct_ = nullptr;
    QAction *duplicateAct_ = nullptr;
    QAction *goToLineAct_ = nullptr;
    QAction *findAct_ = nullptr;
    QAction *replaceAct_ = nullptr;
    QAction *findNextAct_ = nullptr;
    QAction *findPrevAct_ = nullptr;
    FindBar *findBar_ = nullptr;
    FindInFilesPanel *findFiles_ = nullptr;  // made on first use
    PackagesView *packages_ = nullptr;       // the same
    QPointer<SettingsDialog> settingsDialog_;
    QPointer<ToolsSetupDialog> toolsSetup_;
    QPointer<PluginSetupDialog> pluginSetup_;
    QPointer<PluginManager> pluginManager_;
    bool useToolsPython(const QString &python, QString *error);
    QAction *findInFilesAct_ = nullptr;
    QAction *replaceInFilesAct_ = nullptr;
    QAction *newTermAct_ = nullptr;
    QAction *runInTermAct_ = nullptr;
    QAction *stepIntoLibAct_ = nullptr;
    QAction *subProcAct_ = nullptr;

    // Normalized path -> editor. The path is what DAP speaks.
    QHash<QString, acedqt::EditorWidget *> editors_;

    QVector<DebugSession::StackFrame> frames_;
    int currentFrameId_ = 0;
    // One counter per tree, bumped before anything deletes items from it. A
    // variables or evaluate response that comes back under an older number is
    // for items that may be gone, and is dropped. Two counters, not one, so
    // adding a watch does not cancel the Locals that are still loading.
    int varsGen_ = 0;
    int watchGen_ = 0;
    int evalGen_ = 0;  // the Evaluate dialog's result tree
    QPointer<EvaluateDialog> evalDialog_;

    // Execution decorations currently placed, so they can be taken down.
    struct Decoration {
        QPointer<acedqt::EditorWidget> editor;
        int markerId = 0;
        int highlightId = 0;
    };
    QVector<Decoration> decorations_;

    // Marker changes coalesce into one setBreakpoints per file.
    QTimer bpTimer_;
    QSet<acedqt::EditorWidget *> bpDirty_;
    // Set while this window itself rewrites markers in answer to the
    // adapter, so those edits are not sent straight back.
    bool syncingMarkers_ = false;

    std::function<OpenChoice(const QString &, bool)> openQuestion_;
    std::function<bool(const QString &)> systemOpener_;  // tests
    std::function<bool(const QStringList &)> confirmDiscard_;
    std::function<bool(const QStringList &)> confirmPluginClose_;
    QMenu *pluginMenu_ = nullptr;
    QVector<NavPoint> closedTabs_;  // for Reopen Closed Tab, last at the end
    QAction *reopenTabAct_ = nullptr;
    QAction *wrapAct_ = nullptr;
    int editorZoom_ = 0;
    GoToFile *goToFile_ = nullptr;

    QMetaObject::Connection lspTrafficConn_;
    QAction *trafficAct_ = nullptr;
    QAction *debugpyLogAct_ = nullptr;  // Write debugpy Log Files
};
