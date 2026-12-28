// src/main.cpp
//
//   pybenchide [folder | script.py ...]
//                                  a folder opens as the project; files open
//                                  in tabs, the first one current. With
//                                  neither, the last project comes back.
//   pybenchide --new-window [folder]
//                                  what File > New Window starts: no splash,
//                                  and the last project does not come back
//   pybenchide --check             print what it found and exit (smoke test)
//   pybenchide --no-splash         start without the splash ("splash": false
//                                  in settings.json does the same)
#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QLibraryInfo>
#include <QScreen>
#include <QTimer>
#include <memory>
#include <cstdio>

#include "aced/grammar.h"
#include "appsettings.h"
#include "debugsession.h"
#include "grammarpath.h"
#include "instances.h"
#include "mainwindow.h"
#include "launchenv.h"
#include "splash.h"

#include <QStatusBar>

#ifndef PYBENCHIDE_VERSION
#define PYBENCHIDE_VERSION "dev"
#endif

namespace {

// macOS delivers "Open With", a drop on the Dock icon and a double-click on a
// .py the app is registered for as QFileOpenEvent, not as argv -- and can do
// it before the window exists. Held until there is a window to open them in.
class FileOpenFilter : public QObject {
public:
    MainWindow *window = nullptr;
    QStringList pending;
    bool eventFilter(QObject *obj, QEvent *e) override {
        if (e->type() != QEvent::FileOpen) return QObject::eventFilter(obj, e);
        const QString f = static_cast<QFileOpenEvent *>(e)->file();
        if (!window)
            pending << f;
        else if (QFileInfo(f).isDir())
            // After the event: it may ask which window.
            QMetaObject::invokeMethod(window, [w = window, f] { w->openProjectAsking(f); },
                                      Qt::QueuedConnection);
        else
            window->openPath(f);
        return true;
    }
};

}  // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("pybenchide");
    // No organization name: Qt puts per-app data under <org>/<app>, and with
    // both "pybenchide" the debugpy logs landed in pybenchide/pybenchide/.
    // Settings are unaffected -- MainWindow names them explicitly.
    QApplication::setApplicationVersion(QStringLiteral(PYBENCHIDE_VERSION));
#ifndef Q_OS_MACOS
    // The Mac's is the bundle's, and setting one here would replace it in the
    // Dock with a tile that has no margin.
    QIcon icon;
    for (const int n : {16, 24, 32, 48, 64, 128, 256})
        icon.addFile(QStringLiteral(":/icon/pybenchide-%1.png").arg(n), QSize(n, n));
    QApplication::setWindowIcon(icon);
    // Wayland takes the window's icon from the desktop entry of this name.
    QGuiApplication::setDesktopFileName(QStringLiteral("pybenchide"));
#endif
    // Started by the packaged tree's launcher: give the desktop's
    // LD_LIBRARY_PATH, QT_PLUGIN_PATH and QT_QPA_PLATFORM back, so scripts,
    // terminals and the language server never see the bundled Qt. Qt has
    // loaded and chosen its platform by now; asking for the plugin paths
    // caches them before QT_PLUGIN_PATH goes. See launchenv.h.
    (void)QCoreApplication::libraryPaths();
    const QStringList restored = launchenv::restoreOuterEnvironment();

    QCommandLineParser cli;
    cli.setApplicationDescription("PyBenchIDE, a small Python IDE");
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption check("check", "Print the grammar corpus and Qt version, then exit.");
    cli.addOption(check);
    QCommandLineOption noSplash("no-splash", "Start without the splash screen.");
    cli.addOption(noSplash);
    QCommandLineOption newWindow("new-window", "Start with no project unless a folder is given.");
    cli.addOption(newWindow);
    cli.addPositionalArgument("paths", "A project folder, or Python files to open.",
                              "[folder | files...]");
    cli.process(app);

    if (cli.isSet(check)) {
        // No event loop: this is what a packaging smoke test runs.
        const QString corpus = findGrammarCorpus();
        aced::Grammar g;
        const bool ok = !corpus.isEmpty() && g.loadFile(corpus.toStdString());
        std::printf("grammars: %s\n", corpus.isEmpty() ? "(none)" : qPrintable(corpus));
        std::printf("modes: %d\n", ok ? static_cast<int>(g.modes().size()) : 0);
        std::printf("qt: %s\n", qVersion());
        // What a script started from here would inherit; the packaging smoke
        // test checks the tree's own lib/ is not in it.
        std::printf("launcher env restored: %s\n",
                    restored.isEmpty() ? "no" : qPrintable(restored.join(QLatin1Char(' '))));
        std::printf("child LD_LIBRARY_PATH: %s\n",
                    qEnvironmentVariableIsSet("LD_LIBRARY_PATH")
                        ? qPrintable(qEnvironmentVariable("LD_LIBRARY_PATH"))
                        : "(unset)");
        return ok ? 0 : 1;
    }

    QStringList files;
    QString folder;
    for (const QString &a : cli.positionalArguments()) {
        if (QFileInfo(a).isDir())
            folder = a;  // the last one wins: one project per window
        else
            files << a;
    }
    // Open in another window already: that one comes forward, and this one
    // was only to show it.
    if (!folder.isEmpty() && files.isEmpty() &&
        instances::raise(DebugSession::normalizePath(folder)))
        return 0;

    // Before anything loads the settings, which writes the file.
    const bool firstRun = !QFileInfo::exists(AppSettings().path());

    FileOpenFilter fileOpen;
    app.installEventFilter(&fileOpen);

    // Up before the window is built: loading the grammars and restoring the
    // last project is the slow part of a start, most of all on a Pi.
    std::unique_ptr<Splash> splash;
    if (!cli.isSet(noSplash) && !cli.isSet(newWindow)) {
        AppSettings prefs;
        prefs.load();
        const QPixmap px = Splash::image(QGuiApplication::primaryScreen());
        if (prefs.splash() && !px.isNull()) {
            splash = std::make_unique<Splash>(px, QStringLiteral(PYBENCHIDE_VERSION));
            splash->show();
            splash->setStatus(QObject::tr("Loading the editor and grammars..."));
        }
    }

    MainWindow w;
    fileOpen.window = &w;
    if (splash) splash->setStatus(QObject::tr("Opening the project..."));
    if (!folder.isEmpty())
        w.openProject(folder);
    else if (files.isEmpty() && fileOpen.pending.isEmpty() && !cli.isSet(newWindow))
        w.reopenLastProject();
    for (const QString &f : std::as_const(fileOpen.pending)) {
        if (QFileInfo(f).isDir())
            w.openProject(f);
        else
            w.openPath(f);
    }
    for (const QString &f : files) w.openPath(f);
    if (!files.isEmpty()) w.openPath(files.first());
    // Not exactly over the window it was opened from, whose place it has.
    if (cli.isSet(newWindow) && !w.isMaximized() && !w.isFullScreen()) w.move(w.pos() + QPoint(30, 30));
    w.show();
    if (splash) {
        splash->setStatus(QObject::tr("Ready"));
        // Don't show this at startup: written to settings.json, the one
        // value changed.
        QObject::connect(splash.get(), &Splash::dontShowAgain, &w, [&w] {
            QString err;
            if (!w.appSettings()->setSplash(false, &err))
                w.statusBar()->showMessage(err, 10000);
        });
        if (firstRun)
            QObject::connect(splash.get(), &QDialog::finished, &w, [&w] { w.openToolsSetup(); },
                             Qt::QueuedConnection);
        // From here the window owns it, and it deletes itself on OK.
        splash.release()->attachTo(&w);
    } else if (firstRun) {
        QTimer::singleShot(0, &w, [&w] { w.openToolsSetup(); });
    }
    return app.exec();
}
