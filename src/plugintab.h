// src/plugintab.h
//
// One open plugin, as a tab in the main area: the parts its plugin describes
// (docs/PLUGINS.md) as Qt widgets, and what the user does sent back. The
// process is PluginClient's.
//
// Everything a plugin sends is somebody else's text -- a database value, an
// SSH banner -- so all of it is shown as plain text, and a dialog it asks for
// carries the plugin's name as its title.
//
// WHAT IS UNDER WAY is known without being told: every event, page and tree
// node is a request, and Stop cancels the ones that have no answer yet.
#pragma once

#include <QFont>
#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>
#include <functional>

#include "acedqt/palette.h"
#include "pluginclient.h"
#include "pluginmanifest.h"

class PluginDocument;
class PluginImage;
class PluginTable;
class QBoxLayout;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace aced {
class Grammar;
}
namespace acedqt {
class EditorWidget;
}

class PluginTab : public QWidget {
    Q_OBJECT

public:
    // What starting it takes; kept for Restart.
    struct Launch {
        PluginManifest plugin;
        QString python;
        QString dataDir;
        QString projectDir;
        // The Python for the plugin as it is now, asked at every start: its
        // plugin.json may have been edited. Empty, with *why, when what it
        // requires isn't installed. Not set: always `python`.
        std::function<QString(const PluginManifest &plugin, QString *why)> findPython = {};
    };
    struct Look {
        const aced::Grammar *grammar = nullptr;
        acedqt::Palette palette;
        QFont editorFont;
        QFont terminalFont;
        bool dark = false;
    };

    PluginTab(const Launch &launch, const Look &look, QWidget *parent = nullptr);
    ~PluginTab() override;

    const PluginManifest &plugin() const { return launch_.plugin; }
    PluginClient *client() const { return client_; }
    // Starts it, or starts it again. A linked plugin's plugin.json is read
    // again, so an edit counts; SQL typed in its editors stays.
    void start();
    // Hands it a file, as soon as it is ready for one, and again after a
    // Restart. What it does with it is up to the plugin.
    void openFile(const QString &path);
    // The document a find is for: the one with the focus, or the only one.
    PluginDocument *document() const;
    // And the picture that View > Zoom is for.
    PluginImage *image() const;
    // Something would be lost by closing now: it says so, or it is working.
    bool isBusy() const { return busy_ || !active_.isEmpty(); }
    // Whether the tab should look busy: not for work too short to stop.
    bool showsBusy() const;
    // Cancels everything that has no answer yet.
    void stopWork();
    // Ends the plugin politely and deletes this tab when it has gone.
    void shutDown();

    void setLook(const Look &look);
    void setEditorFont(const QFont &font);
    void setTerminalFont(const QFont &font);
    void setTrafficLogged(bool on);

    QString title() const { return title_; }
    QString status() const;
    // A part's widget by its id; null when there is none.
    QWidget *part(const QString &id) const { return parts_.value(id).widget; }
    QPlainTextEdit *logView() const { return log_; }
    QWidget *endedBar() const;
    // For tests: answers a host/ request in place of its dialog. Return true
    // with *result set, or false to let the dialog come.
    void setHostHandler(
        std::function<bool(const QString &method, const QJsonObject &params, QJsonValue *result)> f) {
        hostHandler_ = std::move(f);
    }

Q_SIGNALS:
    void titleChanged(const QString &title);
    void busyChanged();
    // It can't start before its packages are installed (findPython).
    void packagesNeeded();
    void openFileRequested(const QString &path, int line, bool *opened);
    void trafficText(const QString &line);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Part {
        QString type;
        QPointer<QWidget> widget;
        QJsonObject props;  // as last described
    };

    int track(const QString &method, const QJsonObject &params,
              std::function<void(const QJsonValue &result, const QJsonObject &error)> done,
              const QString &what = QString());
    // `once`: ignored while the last one from this part is still under way.
    void sendEvent(const QString &id, const QString &event, const QJsonObject &data,
                   bool once = false);
    void refreshWork();
    void setStatus(const QString &text, bool error);

    void onState(JsonRpcProcess::State s);
    void onNotification(const QString &method, const QJsonObject &params);
    void onHostRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);

    void setScreen(const QJsonObject &root);
    QWidget *build(const QJsonObject &part, int depth);
    QWidget *buildForm(const QString &id, const QJsonObject &part);
    QWidget *buildEditor(const QString &id, const QJsonObject &part);
    QWidget *buildTree(const QString &id);
    QWidget *buildTable(const QString &id);
    QWidget *buildTerminal(const QString &id);
    QWidget *buildDocument(const QString &id);
    QWidget *buildImage(const QString &id);
    void sendFile();
    void terminalOutput(const QJsonObject &params);
    void updatePart(const QString &id, const QJsonObject &props);
    QJsonObject formValues(const QString &id) const;

    void loadChildren(const QString &id, QTreeWidgetItem *item);
    void runEditor(const QString &id);
    void showCell(const QString &id, PluginTable *table, int row, int column, bool edit);
    void note(const QString &text);

    Launch launch_;
    Look look_;
    PluginClient *client_;
    QString title_;
    bool busy_ = false;
    bool closing_ = false;
    bool logTraffic_ = false;
    bool statusIsError_ = false;
    QString file_;            // the last one handed over
    bool restarted_ = false;  // the next screen is the first after a Restart

    QFrame *ended_ = nullptr;
    QLabel *endedText_ = nullptr;
    QBoxLayout *screenHolder_ = nullptr;
    QPointer<QWidget> screen_;
    QPlainTextEdit *log_ = nullptr;
    QLabel *status_ = nullptr;
    QPushButton *stop_ = nullptr;
    QToolButton *logBtn_ = nullptr;
    QTimer workTimer_;   // Stop appears for work that takes a while, not for a click
    QTimer stuckTimer_;  // and after Stop, for one that does not listen

    QHash<QString, Part> parts_;
    QSet<int> active_;                // requests without an answer
    QSet<QString> once_;              // "part event" under way
    QHash<QString, QString> typed_;   // editors' text, carried over a Restart
    std::function<bool(const QString &, const QJsonObject &, QJsonValue *)> hostHandler_;
};
