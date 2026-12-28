// src/plugintab.cpp
#include "plugintab.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDoubleValidator>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

#include "aced/document.h"
#include "aced/grammar.h"
#include "acedqt/editorwidget.h"
#include "messagecolors.h"
#include "plugindocument.h"
#include "pluginimage.h"
#include "plugintable.h"
#include "pluginterminal.h"
#include "qtpyte/terminalwidget.h"
#include "terminalkeys.h"
#include "terminaltab.h"
#include "valueviewer.h"

using acedqt::EditorWidget;

namespace {

constexpr int kKeyRole = Qt::UserRole + 1;     // a tree node's key, as a QJsonValue
constexpr int kMenuRole = Qt::UserRole + 2;    // its menu's entries
constexpr int kLoadedRole = Qt::UserRole + 3;  // its children are here, or asked for
constexpr int kDepthLimit = 40;                // of parts inside parts
constexpr int kCancelled = -32800;

QLabel *plainLabel(const QString &text, QWidget *parent) {
    auto *l = new QLabel(parent);
    l->setTextFormat(Qt::PlainText);
    l->setText(text);
    return l;
}

// A button or menu entry says what it was given: a "&" in a table's name is
// not a shortcut.
QString literal(QString s) { return s.replace(QLatin1Char('&'), QStringLiteral("&&")); }

QString keyText(const QJsonValue &key) {
    return QString::fromUtf8(QJsonDocument(QJsonArray{key}).toJson(QJsonDocument::Compact));
}

QStringList strings(const QJsonValue &v) {
    QStringList out;
    for (const QJsonValue &e : v.toArray()) out << e.toString();
    return out;
}

}  // namespace

PluginTab::PluginTab(const Launch &launch, const Look &look, QWidget *parent)
    : QWidget(parent), launch_(launch), look_(look), client_(new PluginClient(this)),
      title_(launch.plugin.name) {
    setObjectName("pluginTab");
    setFocusPolicy(Qt::ClickFocus);
    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);

    ended_ = new QFrame(this);
    ended_->setObjectName("pluginEnded");
    ended_->setFrameShape(QFrame::StyledPanel);
    auto *endedRow = new QHBoxLayout(ended_);
    endedText_ = plainLabel(QString(), ended_);
    endedText_->setObjectName("pluginEndedText");
    endedText_->setWordWrap(true);
    endedText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    endedRow->addWidget(endedText_, 1);
    auto *restart = new QPushButton(tr("Restart"), ended_);
    restart->setObjectName("pluginRestart");
    connect(restart, &QPushButton::clicked, this, &PluginTab::start);
    endedRow->addWidget(restart);
    ended_->hide();
    col->addWidget(ended_);

    screenHolder_ = new QVBoxLayout;
    screenHolder_->setContentsMargins(0, 0, 0, 0);
    col->addLayout(screenHolder_, 1);

    log_ = new QPlainTextEdit(this);
    log_->setObjectName("pluginLog");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(5000);
    log_->setMaximumHeight(200);
    log_->setFont(look_.editorFont);
    log_->hide();
    col->addWidget(log_);

    auto *foot = new QHBoxLayout;
    foot->setContentsMargins(8, 3, 8, 3);
    status_ = plainLabel(QString(), this);
    status_->setObjectName("pluginStatus");
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // A long error must not make the window wider.
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    foot->addWidget(status_, 1);
    stop_ = new QPushButton(tr("Stop"), this);
    stop_->setObjectName("pluginStop");
    stop_->hide();
    connect(stop_, &QPushButton::clicked, this, &PluginTab::stopWork);
    foot->addWidget(stop_);
    logBtn_ = new QToolButton(this);
    logBtn_->setObjectName("pluginLogButton");
    logBtn_->setText(tr("Log"));
    logBtn_->setToolTip(tr("What the plugin prints, and its errors in full"));
    logBtn_->setCheckable(true);
    logBtn_->setAutoRaise(true);
    connect(logBtn_, &QToolButton::toggled, log_, &QWidget::setVisible);
    foot->addWidget(logBtn_);
    col->addLayout(foot);

    workTimer_.setSingleShot(true);
    workTimer_.setInterval(300);
    connect(&workTimer_, &QTimer::timeout, this, &PluginTab::refreshWork);
    stuckTimer_.setSingleShot(true);
    stuckTimer_.setInterval(5000);
    connect(&stuckTimer_, &QTimer::timeout, this, [this] {
        if (active_.isEmpty() || closing_) return;
        endedText_->setText(tr("%1 has not stopped. Restarting it ends what it is doing.")
                                .arg(plugin().name));
        ended_->show();
    });

    connect(client_, &JsonRpcProcess::stateChanged, this, &PluginTab::onState);
    connect(client_, &JsonRpcProcess::notificationReceived, this, &PluginTab::onNotification);
    connect(client_, &PluginClient::hostRequest, this, &PluginTab::onHostRequest);
    connect(client_, &JsonRpcProcess::logMessage, this, &PluginTab::note);
}

PluginTab::~PluginTab() {
    // Its last signals must not reach widgets that are being torn down.
    client_->disconnect(this);
}

void PluginTab::note(const QString &text) {
    log_->moveCursor(QTextCursor::End);
    log_->insertPlainText(text);
}

QString PluginTab::status() const { return status_->text(); }
bool PluginTab::showsBusy() const { return busy_ || stop_->isVisibleTo(this); }
QWidget *PluginTab::endedBar() const { return ended_; }

// --- the process ------------------------------------------------------------

void PluginTab::start() {
    QString error;
    const PluginManifest fresh = PluginManifest::load(plugin().dir, &error);
    if (!fresh.isValid() || fresh.id != plugin().id) {
        endedText_->setText(error.isEmpty() ? tr("The \"id\" in plugin.json has changed.") : error);
        ended_->show();
        return;
    }
    launch_.plugin = fresh;
    if (launch_.findPython) {
        const QString python = launch_.findPython(fresh, &error);
        if (python.isEmpty()) {
            client_->stop();
            endedText_->setText(error);
            ended_->show();
            Q_EMIT packagesNeeded();
            return;
        }
        launch_.python = python;
    }
    for (auto it = parts_.cbegin(); it != parts_.cend(); ++it)
        if (auto *ed = qobject_cast<EditorWidget *>(it->widget)) typed_.insert(it.key(), ed->text());
    restarted_ = !typed_.isEmpty();
    stuckTimer_.stop();
    setStatus(tr("Starting %1...").arg(plugin().name), false);
    client_->start(plugin(), launch_.python, launch_.dataDir, launch_.projectDir, look_.dark);
}

void PluginTab::onState(JsonRpcProcess::State s) {
    if (closing_) return;
    const bool running = s == JsonRpcProcess::State::Ready || s == JsonRpcProcess::State::Starting;
    ended_->setVisible(!running);
    // Not a terminal: what it last said can still be read and copied.
    for (const Part &p : std::as_const(parts_))
        if (p.widget && (p.type == QLatin1String("button") || p.type == QLatin1String("form") ||
                         p.type == QLatin1String("tree") || p.type == QLatin1String("table")) &&
            !running)
            p.widget->setEnabled(false);
    if (s == JsonRpcProcess::State::Ready) {
        setStatus(QString(), false);
        sendFile();
    }
    if (!running) {
        endedText_->setText(client_->lastError().isEmpty() ? tr("%1 has ended.").arg(plugin().name)
                                                           : client_->lastError());
        setStatus(QString(), false);
        if (busy_) {
            busy_ = false;
            Q_EMIT busyChanged();
        }
    }
    refreshWork();
}

void PluginTab::shutDown() {
    if (closing_) return;
    closing_ = true;
    hide();
    for (QDialog *d : findChildren<QDialog *>()) d->close();
    // Its window may be gone before the process is.
    client_->disconnect(this);
    connect(client_, &JsonRpcProcess::stateChanged, this, [this](JsonRpcProcess::State s) {
        if (s == JsonRpcProcess::State::Stopped || s == JsonRpcProcess::State::Failed) deleteLater();
    });
    if (client_->state() == JsonRpcProcess::State::Ready ||
        client_->state() == JsonRpcProcess::State::Starting)
        client_->stop();
    else
        deleteLater();
}

void PluginTab::setTrafficLogged(bool on) {
    if (on == logTraffic_) return;
    logTraffic_ = on;
    // Connected only while wanted: the text of every message costs something.
    if (on)
        connect(client_, &JsonRpcProcess::traffic, this, [this](bool out, const QByteArray &json) {
            Q_EMIT trafficText(QStringLiteral("%1 %2 %3\n").arg(plugin().id, QLatin1String(out ? ">>>" : "<<<"),
                                                                QString::fromUtf8(json)));
        });
    else
        disconnect(client_, &JsonRpcProcess::traffic, this, nullptr);
}

// --- requests under way ----------------------------------------------------

int PluginTab::track(const QString &method, const QJsonObject &params,
                     std::function<void(const QJsonValue &, const QJsonObject &)> done,
                     const QString &what) {
    if (client_->state() != JsonRpcProcess::State::Ready) return 0;
    if (!what.isEmpty()) once_.insert(what);
    auto id = std::make_shared<int>(0);
    *id = client_->request(method, params,
                           [this, id, done, what](const QJsonValue &result, const QJsonObject &error) {
                               active_.remove(*id);
                               if (!what.isEmpty()) once_.remove(what);
                               if (closing_) return;
                               if (error.value("code").toInt() == kCancelled)
                                   setStatus(tr("Stopped"), false);
                               else if (!error.isEmpty() &&
                                        client_->state() == JsonRpcProcess::State::Ready)
                                   setStatus(error.value("message").toString(), true);
                               if (done) done(result, error);
                               refreshWork();
                           });
    if (*id) active_.insert(*id);
    refreshWork();
    return *id;
}

void PluginTab::sendEvent(const QString &id, const QString &event, const QJsonObject &data,
                          bool once) {
    const QString what = once ? id + QLatin1Char('\n') + event : QString();
    if (once && once_.contains(what)) {
        setStatus(tr("Still working on the last one. Stop ends it."), false);
        return;
    }
    if (once && statusIsError_) setStatus(QString(), false);  // the last one's
    track(QStringLiteral("ui/event"), QJsonObject{{"id", id}, {"event", event}, {"data", data}}, {},
          what);
}

void PluginTab::refreshWork() {
    if (active_.isEmpty()) {
        workTimer_.stop();
        stuckTimer_.stop();
        if (stop_->isVisibleTo(this)) {
            stop_->hide();
            Q_EMIT busyChanged();
        }
        if (client_->state() == JsonRpcProcess::State::Ready) ended_->hide();
    } else if (sender() == &workTimer_) {
        stop_->setEnabled(true);
        stop_->show();
        Q_EMIT busyChanged();
    } else if (!workTimer_.isActive() && !stop_->isVisibleTo(this)) {
        workTimer_.start();
    }
}

void PluginTab::stopWork() {
    const QSet<int> ids = active_;
    for (const int id : ids) client_->cancel(id);
    stop_->setEnabled(false);
    if (!ids.isEmpty()) stuckTimer_.start();
}

void PluginTab::setStatus(const QString &text, bool error) {
    statusIsError_ = error;
    // One line: the Log has the rest.
    const QString line = text.section(QLatin1Char('\n'), 0, 0);
    status_->setText(line);
    status_->setToolTip(QString());
    status_->setStyleSheet(error ? messagecolors::errorStyle(palette()) : QString());
}

// --- what the plugin says --------------------------------------------------

void PluginTab::onNotification(const QString &method, const QJsonObject &params) {
    if (method == QLatin1String("ui/set")) {
        setScreen(params.value("root").toObject());
    } else if (method == QLatin1String("ui/update")) {
        updatePart(params.value("id").toString(), params);
    } else if (method == QLatin1String("terminal/output")) {
        terminalOutput(params);
    } else if (method == QLatin1String("tab/update")) {
        if (params.contains("title")) {
            title_ = params.value("title").toString().simplified().left(80);
            if (title_.isEmpty()) title_ = plugin().name;
            Q_EMIT titleChanged(title_);
        }
        if (params.contains("status"))
            setStatus(params.value("status").toString(), params.value("error").toBool());
        if (params.contains("busy") && params.value("busy").toBool() != busy_) {
            busy_ = !busy_;
            Q_EMIT busyChanged();
        }
    } else {
        note(tr("[pybenchide] not understood: %1\n").arg(method));
    }
}

void PluginTab::onHostRequest(const QJsonValue &id, const QString &method,
                              const QJsonObject &params) {
    QJsonValue result;
    if (hostHandler_ && hostHandler_(method, params, &result)) {
        client_->answer(id, result);
        return;
    }
    // None of these blocks: the plugin waits, the rest of pybenchide doesn't.
    if (method == QLatin1String("host/message") || method == QLatin1String("host/confirm")) {
        const bool ask = method == QLatin1String("host/confirm");
        auto *box = new QMessageBox(this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowTitle(plugin().name);
        box->setIcon(ask ? QMessageBox::Question
                         : params.value("error").toBool() ? QMessageBox::Critical
                                                          : QMessageBox::Information);
        box->setTextFormat(Qt::PlainText);
        box->setText(tr("%1:").arg(plugin().name));
        box->setInformativeText(params.value("text").toString().left(4000));
        QPushButton *ok = box->addButton(
            ask ? literal(params.value("ok").toString(tr("OK")).simplified().left(40)) : tr("OK"),
            QMessageBox::AcceptRole);
        if (ask) box->setDefaultButton(box->addButton(QMessageBox::Cancel));
        connect(box, &QDialog::finished, this, [this, box, ok, id, ask] {
            client_->answer(id, ask ? QJsonValue(box->clickedButton() == ok) : QJsonValue());
        });
        box->open();
    } else if (method == QLatin1String("host/pickFile")) {
        auto *dlg = new QFileDialog(this, params.value("title").toString());
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        const bool save = params.value("save").toBool();
        dlg->setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
        dlg->setFileMode(params.value("folder").toBool() ? QFileDialog::Directory
                         : save                          ? QFileDialog::AnyFile
                                                         : QFileDialog::ExistingFile);
        connect(dlg, &QDialog::finished, this, [this, dlg, id](int r) {
            const QStringList files = dlg->selectedFiles();
            client_->answer(id, r == QDialog::Accepted && !files.isEmpty()
                                    ? QJsonValue(files.first())
                                    : QJsonValue());
        });
        dlg->open();
    } else if (method == QLatin1String("host/openFile")) {
        bool opened = false;
        Q_EMIT openFileRequested(params.value("path").toString(), params.value("line").toInt(1),
                                 &opened);
        if (opened) client_->answer(id, QJsonValue());
        else client_->refuse(id, tr("the file was not opened"));
    }
}

// --- the screen ------------------------------------------------------------

void PluginTab::setScreen(const QJsonObject &root) {
    // What is typed in an editor outlives the screen it was typed in.
    for (auto it = parts_.cbegin(); it != parts_.cend(); ++it)
        if (auto *ed = qobject_cast<EditorWidget *>(it->widget)) typed_.insert(it.key(), ed->text());
    parts_.clear();
    if (screen_) {
        screenHolder_->removeWidget(screen_);
        screen_->hide();
        screen_->deleteLater();
    }
    screen_ = build(root, 0);
    restarted_ = false;
    screenHolder_->addWidget(screen_, 1);
    for (auto it = parts_.begin(); it != parts_.end(); ++it)
        if (it->type == QLatin1String("tree")) loadChildren(it.key(), nullptr);
}

QWidget *PluginTab::build(const QJsonObject &part, int depth) {
    const QString type = part.value("type").toString();
    const QString id = part.value("id").toString();
    QWidget *w = nullptr;
    if (depth > kDepthLimit) return plainLabel(tr("(too deep)"), this);
    const QJsonArray children = part.value("children").toArray();
    if (type == QLatin1String("row") || type == QLatin1String("column")) {
        w = new QWidget(this);
        const bool across = type == QLatin1String("row");
        auto *box = new QBoxLayout(across ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, w);
        const int edge = across ? 0 : 4;
        box->setContentsMargins(edge, edge, edge, edge);
        bool stretched = false;
        for (const QJsonValue &c : children) {
            QWidget *child = build(c.toObject(), depth + 1);
            // What can use the room gets it; a button stays a button's size.
            static const QStringList grow{QStringLiteral("tree"), QStringLiteral("table"),
                                          QStringLiteral("editor"), QStringLiteral("split"),
                                          QStringLiteral("terminal"), QStringLiteral("document"),
                                          QStringLiteral("image"),
                                          QStringLiteral("column")};
            const QString kind = c.toObject().value("type").toString();
            const bool grows = grow.contains(kind) || (across && kind == QLatin1String("form"));
            stretched = stretched || grows;
            box->addWidget(child, grows ? 1 : 0);
        }
        if (!stretched) box->addStretch(1);
    } else if (type == QLatin1String("split")) {
        auto *s = new QSplitter(part.value("direction").toString() == QLatin1String("vertical")
                                    ? Qt::Vertical
                                    : Qt::Horizontal,
                                this);
        s->setChildrenCollapsible(false);
        const QJsonArray sizes = part.value("sizes").toArray();
        QList<int> px;
        for (int i = 0; i < children.size(); ++i) {
            s->addWidget(build(children.at(i).toObject(), depth + 1));
            const double share = i < sizes.size() ? sizes.at(i).toDouble(1) : 1;
            // Both: the sizes are shared out now, the stretch as it is resized.
            s->setStretchFactor(i, std::max(1, int(share * 100)));
            px << std::max(1, int(share * 1000));
        }
        s->setSizes(px);
        w = s;
    } else if (type == QLatin1String("label")) {
        w = plainLabel(QString(), this);
    } else if (type == QLatin1String("button")) {
        auto *b = new QPushButton(this);
        const QString runs = part.value("runs").toString();
        connect(b, &QPushButton::clicked, this, [this, id, runs] {
            if (runs.isEmpty()) sendEvent(id, QStringLiteral("click"), {}, true);
            else runEditor(runs);
        });
        w = b;
    } else if (type == QLatin1String("form")) {
        w = buildForm(id, part);
    } else if (type == QLatin1String("tree")) {
        w = buildTree(id);
    } else if (type == QLatin1String("table")) {
        w = buildTable(id);
    } else if (type == QLatin1String("terminal")) {
        w = buildTerminal(id);
    } else if (type == QLatin1String("editor")) {
        w = buildEditor(id, part);
    } else if (type == QLatin1String("document")) {
        w = buildDocument(id);
    } else if (type == QLatin1String("image")) {
        w = buildImage(id);
    } else {
        note(tr("[pybenchide] a part this pybenchide does not have: %1\n").arg(type));
        w = plainLabel(tr("(This plugin uses \"%1\", which this pybenchide does not have.)")
                           .arg(type.left(40)), this);
    }
    if (!id.isEmpty()) {
        w->setObjectName(QStringLiteral("part:") + id);
        parts_.insert(id, Part{type, w, part});
        QJsonObject props = part;
        for (const char *k : {"type", "id", "children", "fields"}) props.remove(QLatin1String(k));
        // After a Restart the user's text wins over what the plugin starts with.
        if (type == QLatin1String("editor") && typed_.contains(id) &&
            (restarted_ || !props.contains("text")))
            props.insert("text", typed_.value(id));
        updatePart(id, props);
    } else if (type == QLatin1String("label")) {
        qobject_cast<QLabel *>(w)->setText(part.value("text").toString());
    }
    return w;
}

QWidget *PluginTab::buildForm(const QString &id, const QJsonObject &part) {
    auto *w = new QWidget(this);
    auto *form = new QFormLayout(w);
    form->setContentsMargins(4, 4, 4, 4);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto submit = [this, id] {
        sendEvent(id, QStringLiteral("submit"), QJsonObject{{"values", formValues(id)}}, true);
    };
    const QJsonArray fields = part.value("fields").toArray();
    QHBoxLayout *line = nullptr;  // of the only field, which the button goes beside
    for (const QJsonValue &v : fields) {
        const QJsonObject f = v.toObject();
        const QString name = f.value("name").toString();
        const QString kind = f.value("kind").toString();
        QWidget *field = nullptr;
        const auto changed = [this, id, name] {
            sendEvent(id, QStringLiteral("change"),
                      QJsonObject{{"name", name}, {"value", formValues(id).value(name)}});
        };
        if (kind == QLatin1String("check")) {
            auto *c = new QCheckBox(w);
            connect(c, &QCheckBox::clicked, this, changed);
            field = c;
        } else if (kind == QLatin1String("choice")) {
            auto *c = new QComboBox(w);
            c->addItems(strings(f.value("choices")));
            connect(c, &QComboBox::activated, this, changed);
            field = c;
        } else {
            auto *e = new QLineEdit(w);
            if (kind == QLatin1String("password")) e->setEchoMode(QLineEdit::Password);
            if (kind == QLatin1String("number")) {
                auto *number = new QDoubleValidator(e);
                number->setLocale(QLocale::c());
                e->setValidator(number);
            }
            connect(e, &QLineEdit::returnPressed, this, submit);
            // Not editingFinished: that comes on leaving a field nobody typed in.
            connect(e, &QLineEdit::editingFinished, this, [e, changed] {
                if (!e->isModified()) return;
                e->setModified(false);
                changed();
            });
            field = e;
        }
        field->setObjectName(QStringLiteral("field:") + name);
        field->setProperty("fieldKind", kind);
        field->setProperty("fieldName", name);
        QWidget *shown = field;
        if (kind == QLatin1String("file")) {
            shown = new QWidget(w);
            auto *row = new QHBoxLayout(shown);
            row->setContentsMargins(0, 0, 0, 0);
            row->addWidget(field, 1);
            auto *browse = new QPushButton(tr("Browse..."), shown);
            auto *edit = static_cast<QLineEdit *>(field);
            connect(browse, &QPushButton::clicked, this, [this, edit, changed] {
                auto *dlg = new QFileDialog(this);
                dlg->setAttribute(Qt::WA_DeleteOnClose);
                dlg->setFileMode(QFileDialog::ExistingFile);
                connect(dlg, &QFileDialog::fileSelected, edit, [edit, changed](const QString &p) {
                    edit->setText(p);
                    changed();
                });
                dlg->open();
            });
            row->addWidget(browse);
        }
        const QString label = f.value("label").toString(name);
        if (fields.size() == 1) {
            line = new QHBoxLayout;
            line->addWidget(shown, 1);
            if (label.isEmpty()) form->addRow(line);
            else form->addRow(plainLabel(label, w), line);
        } else {
            form->addRow(plainLabel(label, w), shown);
        }
        // After the widget: a choice has to have its list first.
        const QJsonValue value = f.value("value");
        if (auto *c = qobject_cast<QCheckBox *>(field)) c->setChecked(value.toBool());
        else if (auto *b = qobject_cast<QComboBox *>(field)) {
            if (b->findText(value.toString()) >= 0) b->setCurrentText(value.toString());
        } else static_cast<QLineEdit *>(field)->setText(PluginTableModel::text(value));
    }
    auto *ok = new QPushButton(literal(part.value("submit").toString(tr("OK"))), w);
    ok->setObjectName("formSubmit");
    connect(ok, &QPushButton::clicked, this, submit);
    if (line) line->addWidget(ok);
    else form->addRow(QString(), ok);
    return w;
}

QJsonObject PluginTab::formValues(const QString &id) const {
    QJsonObject out;
    QWidget *form = part(id);
    if (!form) return out;
    for (QWidget *f : form->findChildren<QWidget *>()) {
        const QString name = f->property("fieldName").toString();
        if (!f->property("fieldName").isValid()) continue;
        if (auto *c = qobject_cast<QCheckBox *>(f)) out.insert(name, c->isChecked());
        else if (auto *b = qobject_cast<QComboBox *>(f)) out.insert(name, b->currentText());
        else if (auto *e = qobject_cast<QLineEdit *>(f)) {
            if (f->property("fieldKind").toString() == QLatin1String("number")) {
                bool ok = false;
                const double d = QLocale::c().toDouble(e->text(), &ok);
                out.insert(name, ok ? QJsonValue(d) : QJsonValue());
            } else {
                out.insert(name, e->text());
            }
        }
    }
    return out;
}

QWidget *PluginTab::buildEditor(const QString &id, const QJsonObject &) {
    auto *ed = new EditorWidget(this);
    ed->setEditorPalette(look_.palette);
    ed->setEditorFont(look_.editorFont);
    if (look_.grammar) ed->setGrammar(look_.grammar);
    ed->installEventFilter(this);
    connect(ed, &EditorWidget::contextMenuRequested, this,
            [this, ed, id](const QPoint &, const QPoint &at) {
                QMenu menu;
                menu.addAction(tr("Run"), this, [this, id] { runEditor(id); });
                menu.addSeparator();
                menu.addAction(tr("Cut"), ed, &EditorWidget::cut)->setEnabled(ed->hasSelection());
                menu.addAction(tr("Copy"), ed, &EditorWidget::copy)->setEnabled(ed->hasSelection());
                menu.addAction(tr("Paste"), ed, &EditorWidget::paste);
                menu.addAction(tr("Select All"), ed, &EditorWidget::selectAll);
                menu.exec(at);
            });
    return ed;
}

bool PluginTab::eventFilter(QObject *watched, QEvent *event) {
    auto *ed = qobject_cast<EditorWidget *>(watched);
    if (ed && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
        auto *k = static_cast<QKeyEvent *>(event);
        // Qt::CTRL is Cmd on a Mac.
        if ((k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) &&
            (k->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier) {
            event->accept();
            if (event->type() == QEvent::KeyPress && !k->isAutoRepeat())
                for (auto it = parts_.cbegin(); it != parts_.cend(); ++it)
                    if (it->widget == ed) {
                        runEditor(it.key());
                        break;
                    }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PluginTab::runEditor(const QString &id) {
    auto *ed = qobject_cast<EditorWidget *>(part(id));
    if (!ed) return;
    const QString before =
        QString::fromStdString(ed->document()->textInRange({{0, 0}, ed->cursor()}));
    sendEvent(id, QStringLiteral("run"),
              QJsonObject{{"text", ed->text()},
                          {"selection", ed->hasSelection()
                                            ? QString::fromStdString(
                                                  ed->document()->textInRange(ed->selection()))
                                            : QString()},
                          // In characters, as Python counts, not UTF-16 units.
                          {"cursor", static_cast<int>(before.toUcs4().size())}},
              true);
}

QWidget *PluginTab::buildTable(const QString &id) {
    auto ask = [this, id](const QString &method, const QJsonObject &params,
                          PluginTableModel::Done done) {
        QJsonObject p = params;
        p.insert("id", id);
        return track(method, p, [done](const QJsonValue &result, const QJsonObject &) {
            done(result.toObject());
        });
    };
    auto *t = new PluginTable(ask, [this](int request) { client_->cancel(request); }, this);
    connect(t, &PluginTable::cellOpened, this, [this, t, id](int r, int c) {
        showCell(id, t, r, c, t->tableModel()->canEdit(r, c));
    });
    connect(t, &PluginTable::cellEdited, this, [this, t, id](int r, int c, const QString &text) {
        sendEvent(id, QStringLiteral("edit"),
                  QJsonObject{{"row", r}, {"column", c}, {"value", text},
                              {"version", t->tableModel()->version()}}, true);
    });
    connect(t, &PluginTable::statusMessage, this, [this](const QString &s) { setStatus(s, false); });
    connect(t, &PluginTable::rowSelected, this, [this, id](int r, int c) {
        sendEvent(id, QStringLiteral("select"), QJsonObject{{"row", r}, {"column", c}});
    });
    t->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(t, &QWidget::customContextMenuRequested, this, [this, t, id](const QPoint &p) {
        const QModelIndex at = t->indexAt(p);
        QMenu menu;
        QAction *copy = menu.addAction(tr("Copy"), t, &PluginTable::copySelection);
        copy->setEnabled(t->selectionModel()->hasSelection());
        QAction *open = menu.addAction(tr("View Value"), this,
                                       [this, t, id, at] { showCell(id, t, at.row(), at.column(), false); });
        open->setEnabled(at.isValid());
        if (at.isValid() && t->tableModel()->canEdit(at.row(), at.column()))
            menu.addAction(tr("Edit Value"), this, [t, at] { t->openCell(at.row(), at.column()); });
        const QStringList own = strings(parts_.value(id).props.value("menu"));
        if (!own.isEmpty()) menu.addSeparator();
        for (const QString &item : own)
            // The version as it is now: the result can change under an open menu.
            menu.addAction(literal(item), this,
                           [this, id, item, row = at.row(), column = at.column(),
                            version = t->tableModel()->version()] {
                sendEvent(id, QStringLiteral("menu"),
                          QJsonObject{{"item", item}, {"row", row}, {"column", column},
                                      {"version", version}},
                          true);
            })->setEnabled(at.isValid());
        menu.exec(t->viewport()->mapToGlobal(p));
    });
    return t;
}

void PluginTab::showCell(const QString &id, PluginTable *table, int row, int column, bool edit) {
    const QString name =
        table->tableModel()->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
    QPointer<PluginTab> self(this);
    const QJsonObject at{{"row", row}, {"column", column}, {"version", table->tableModel()->version()}};
    table->tableModel()->whole(row, column, [self, name, id, at, edit](const QJsonValue &v) {
        if (!self || v.isUndefined()) return;
        if (v.isNull() && !edit) {
            self->setStatus(tr("%1 is NULL").arg(name), false);
            return;
        }
        auto *viewer = new ValueViewer(name, self);
        viewer->setAttribute(Qt::WA_DeleteOnClose);
        viewer->setFont(self->look_.editorFont);
        viewer->setValue(v.toString());
        if (edit) {
            if (!viewer->allowSaving(name))
                self->setStatus(tr("%1 has characters an editor would change, so it can only be read here").arg(name), false);
            QPointer<ValueViewer> window(viewer);
            connect(viewer, &ValueViewer::saveRequested, self, [self, id, at, window](const QString &text) {
                QJsonObject data = at;
                data.insert("value", text);
                self->track(QStringLiteral("ui/event"),
                            QJsonObject{{"id", id}, {"event", "edit"}, {"data", data}},
                            [window](const QJsonValue &, const QJsonObject &error) {
                                if (!window) return;
                                if (error.isEmpty()) window->accept();
                                else window->saveFailed(error.value("message").toString());
                            });
            });
        }
        viewer->show();
    });
}

// --- terminals ------------------------------------------------------------

QWidget *PluginTab::buildTerminal(const QString &id) {
    auto *t = new qtpyte::TerminalWidget(this);
    t->setScrollbackSize(5000);
    TerminalTab::applyColors(t, look_.palette, look_.dark);
    t->setTerminalFont(look_.terminalFont);
    new TerminalKeys(t);
    auto *link = new PluginTerminal(t);
    link->setObjectName("link");
    qtpyte::attach(t, link);
    connect(link, &PluginTerminal::typed, this, [this, id](const QByteArray &data) {
        client_->notify(QStringLiteral("terminal/input"),
                        QJsonObject{{"id", id}, {"data", QString::fromLatin1(data.toBase64())}});
    });
    const auto size = [this, id](int cols, int rows) {
        client_->notify(QStringLiteral("terminal/resize"),
                        QJsonObject{{"id", id}, {"cols", cols}, {"rows", rows}});
    };
    connect(link, &PluginTerminal::resizedTo, this, size);
    // Once, whatever it is: the widget only says when it changes.
    QTimer::singleShot(0, t, [t, size] { size(t->columns(), t->terminalRows()); });
    t->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(t, &QWidget::customContextMenuRequested, this, [t](const QPoint &p) {
        QMenu menu;
        menu.addAction(tr("Copy"), t, &qtpyte::TerminalWidget::copySelection)
            ->setEnabled(t->hasSelection());
        const QString text = QApplication::clipboard()->text();
        menu.addAction(tr("Paste"), t, [t, text] { t->paste(text); })->setEnabled(!text.isEmpty());
        menu.addAction(tr("Select All"), t, &qtpyte::TerminalWidget::selectAll);
        menu.exec(t->mapToGlobal(p));
    });
    return t;
}

void PluginTab::terminalOutput(const QJsonObject &params) {
    const QString id = params.value("id").toString();
    const QByteArray data = QByteArray::fromBase64(params.value("data").toString().toLatin1());
    if (auto *t = qobject_cast<qtpyte::TerminalWidget *>(part(id)))
        if (auto *link = t->findChild<PluginTerminal *>("link")) link->receive(data);
    // Shown or not, or the plugin would wait for ever to send more.
    client_->notify(QStringLiteral("terminal/ack"), QJsonObject{{"id", id}, {"bytes", data.size()}});
}

// --- documents, and files handed over -----------------------------------------

QWidget *PluginTab::buildDocument(const QString &id) {
    auto *d = new PluginDocument(this);
    d->setLook(look_.editorFont, look_.dark);
    connect(d, &PluginDocument::linkActivated, this, [this, id](const QString &href) {
        sendEvent(id, QStringLiteral("link"), QJsonObject{{"href", href}}, true);
    });
    connect(d, &PluginDocument::itemChecked, this, [this, id](const QJsonValue &item, bool on) {
        sendEvent(id, QStringLiteral("check"), QJsonObject{{"item", item}, {"checked", on}});
    });
    return d;
}

QWidget *PluginTab::buildImage(const QString &id) {
    auto *i = new PluginImage(this);
    i->setDark(look_.dark);
    connect(i, &PluginImage::zoomed, this, [this, id](double zoom, bool fitted, double dots) {
        sendEvent(id, QStringLiteral("zoom"),
                  QJsonObject{{"zoom", zoom}, {"fit", fitted}, {"dots", dots}});
    });
    return i;
}

PluginImage *PluginTab::image() const {
    PluginImage *only = nullptr;
    for (const Part &p : parts_) {
        auto *i = qobject_cast<PluginImage *>(p.widget);
        if (!i) continue;
        if (i->hasFocus()) return i;
        only = i;
    }
    return only;
}

PluginDocument *PluginTab::document() const {
    PluginDocument *only = nullptr;
    for (const Part &p : parts_) {
        auto *d = qobject_cast<PluginDocument *>(p.widget);
        if (!d) continue;
        if (d->isAncestorOf(QApplication::focusWidget())) return d;
        only = d;
    }
    return only;
}

void PluginTab::openFile(const QString &path) {
    file_ = path;
    if (client_->state() == JsonRpcProcess::State::Ready) sendFile();
}

void PluginTab::sendFile() {
    if (file_.isEmpty()) return;
    if (statusIsError_) setStatus(QString(), false);
    track(QStringLiteral("file/open"), QJsonObject{{"path", file_}}, {});
}

// --- trees -----------------------------------------------------------------

QWidget *PluginTab::buildTree(const QString &id) {
    auto *t = new QTreeWidget(this);
    t->setHeaderHidden(true);
    t->setUniformRowHeights(true);
    t->setExpandsOnDoubleClick(false);  // a double click is `activate`; the arrow opens
    connect(t, &QTreeWidget::itemExpanded, this, [this, id](QTreeWidgetItem *item) {
        if (!item->data(0, kLoadedRole).toBool()) loadChildren(id, item);
    });
    const auto node = [](QTreeWidgetItem *i) {
        return QJsonObject{{"node", i->data(0, kKeyRole).toJsonValue()}};
    };
    connect(t, &QTreeWidget::itemActivated, this, [this, id, node](QTreeWidgetItem *i) {
        if (i->data(0, kKeyRole).isValid()) sendEvent(id, QStringLiteral("activate"), node(i), true);
    });
    connect(t, &QTreeWidget::itemSelectionChanged, this, [this, t, id, node] {
        const QList<QTreeWidgetItem *> on = t->selectedItems();
        if (!on.isEmpty() && on.first()->data(0, kKeyRole).isValid())
            sendEvent(id, QStringLiteral("select"), node(on.first()));
    });
    t->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(t, &QWidget::customContextMenuRequested, this, [this, t, id, node](const QPoint &p) {
        QTreeWidgetItem *i = t->itemAt(p);
        const QStringList items = i ? i->data(0, kMenuRole).toStringList() : QStringList();
        if (items.isEmpty()) return;
        // By key: the tree may load again while the menu is open.
        const QJsonObject key = node(i);
        QMenu menu;
        for (const QString &item : items)
            menu.addAction(literal(item), this, [this, id, item, key] {
                QJsonObject data = key;
                data.insert("item", item);
                sendEvent(id, QStringLiteral("menu"), data, true);
            });
        menu.exec(t->viewport()->mapToGlobal(p));
    });
    return t;
}

void PluginTab::loadChildren(const QString &id, QTreeWidgetItem *item) {
    QPointer<QTreeWidget> tree = qobject_cast<QTreeWidget *>(part(id));
    if (!tree) return;
    const QJsonValue key = item ? item->data(0, kKeyRole).toJsonValue() : QJsonValue();
    if (item) item->setData(0, kLoadedRole, true);
    // An answer to an older question about the same node is dropped.
    const QByteArray gen = "gen:" + keyText(key).toUtf8();
    const int mine = tree->property(gen.constData()).toInt() + 1;
    tree->setProperty(gen.constData(), mine);
    track(QStringLiteral("tree/children"), QJsonObject{{"id", id}, {"node", key}},
          [this, tree, id, key, gen, mine, top = item == nullptr](const QJsonValue &result,
                                                                  const QJsonObject &error) {
              if (!tree || tree->property(gen.constData()).toInt() != mine) return;
              // Found again by its key: a reload above it may have replaced it.
              QTreeWidgetItem *parent = tree->invisibleRootItem();
              if (!top) {
                  parent = nullptr;
                  for (QTreeWidgetItemIterator it(tree); *it && !parent; ++it)
                      if ((*it)->data(0, kKeyRole).isValid() &&
                          (*it)->data(0, kKeyRole).toJsonValue() == key)
                          parent = *it;
                  if (!parent) return;
              }
              QSet<QString> open, known;
              for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                  const QString k = keyText((*it)->data(0, kKeyRole).toJsonValue());
                  known.insert(k);
                  if ((*it)->isExpanded()) open.insert(k);
              }
              qDeleteAll(parent->takeChildren());
              if (!error.isEmpty()) {
                  if (!top) {  // opening it again tries again
                      parent->setData(0, kLoadedRole, false);
                      parent->setExpanded(false);
                  }
                  return;
              }
              QList<QTreeWidgetItem *> items;
              // "open" is for a node's first time here: one that the user has
              // closed stays closed.
              for (const QJsonValue &v : result.toObject().value("nodes").toArray())
                  if (const QString k = keyText(v.toObject().value("key"));
                      v.toObject().value("open").toBool() && !known.contains(k))
                      open.insert(k);
              for (const QJsonValue &v : result.toObject().value("nodes").toArray()) {
                  const QJsonObject n = v.toObject();
                  auto *i = new QTreeWidgetItem;
                  i->setText(0, n.value("text").toString().simplified().left(300));
                  i->setData(0, kKeyRole, QVariant::fromValue(n.value("key")));
                  i->setData(0, kMenuRole, strings(n.value("menu")));
                  i->setChildIndicatorPolicy(n.value("leaf").toBool()
                                                 ? QTreeWidgetItem::DontShowIndicator
                                                 : QTreeWidgetItem::ShowIndicator);
                  items << i;
              }
              parent->addChildren(items);
              if (!top && items.isEmpty())
                  parent->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
              for (QTreeWidgetItem *i : std::as_const(items))
                  if (open.contains(keyText(i->data(0, kKeyRole).toJsonValue())))
                      i->setExpanded(true);
          });
}

// --- ui/update -------------------------------------------------------------

void PluginTab::updatePart(const QString &id, const QJsonObject &props) {
    const auto found = parts_.find(id);
    if (found == parts_.end() || !found->widget) {
        note(tr("[pybenchide] an update for \"%1\", which is not on the screen\n").arg(id));
        return;
    }
    QWidget *w = found->widget;
    const QString type = found->type;
    for (auto it = props.begin(); it != props.end(); ++it) {
        const QString key = it.key();
        const QJsonValue v = it.value();
        if (key == QLatin1String("id")) continue;
        found->props.insert(key, v);
        if (key == QLatin1String("enabled")) w->setEnabled(v.toBool(true));
        else if (key == QLatin1String("visible")) w->setVisible(v.toBool(true));
        else if (key == QLatin1String("focus")) {
            // Only from inside this tab: not out of an editor being typed in.
            QWidget *now = QApplication::focusWidget();
            if (v.toBool() && (!now || now == this || isAncestorOf(now))) w->setFocus(Qt::OtherFocusReason);
        }
        else if (type == QLatin1String("label") && key == QLatin1String("text"))
            static_cast<QLabel *>(w)->setText(v.toString());
        else if (type == QLatin1String("button") && key == QLatin1String("text"))
            static_cast<QPushButton *>(w)->setText(literal(v.toString()));
        else if (type == QLatin1String("button") && key == QLatin1String("runs"))
            continue;
        else if (type == QLatin1String("editor") && key == QLatin1String("text")) {
            auto *ed = static_cast<EditorWidget *>(w);
            if (ed->text() != v.toString()) ed->setText(v.toString());
        } else if (type == QLatin1String("editor") && key == QLatin1String("language")) {
            if (look_.grammar) static_cast<EditorWidget *>(w)->setMode(v.toString());
        } else if (type == QLatin1String("table") && key == QLatin1String("version")) {
            static_cast<PluginTable *>(w)->setResult(props);  // with columns, total and editable
        } else if (type == QLatin1String("table") && key == QLatin1String("editable")) {
            if (!props.contains("version"))
                static_cast<PluginTable *>(w)->tableModel()->setEditable(v.toArray());
        } else if (type == QLatin1String("table") && key == QLatin1String("changed")) {
            QSet<int> pages;  // each once
            for (const QJsonValue &row : v.toArray()) {
                const int r = row.toInt(-1);
                if (r < 0 || pages.contains(r / PluginTableModel::kPage)) continue;
                pages.insert(r / PluginTableModel::kPage);
                static_cast<PluginTable *>(w)->tableModel()->readAgain(r);
            }
        } else if (type == QLatin1String("table") &&
                   (key == QLatin1String("columns") || key == QLatin1String("total") ||
                    key == QLatin1String("menu"))) {
            continue;
        } else if (type == QLatin1String("tree") && key == QLatin1String("reload")) {
            QTreeWidgetItem *item = nullptr;
            if (!v.isNull()) {
                for (QTreeWidgetItemIterator i(static_cast<QTreeWidget *>(w)); *i && !item; ++i)
                    if ((*i)->data(0, kKeyRole).toJsonValue() == v) item = *i;
                // Not opened yet: its children will be new when it is.
                if (!item || !item->data(0, kLoadedRole).toBool()) continue;
            }
            loadChildren(id, item);
        } else if (type == QLatin1String("document") && key == QLatin1String("blocks")) {
            static_cast<PluginDocument *>(w)->setBlocks(v.toArray());
        } else if (type == QLatin1String("document") && key == QLatin1String("scroll")) {
            // After the blocks, when both are given: keys come in their order.
            static_cast<PluginDocument *>(w)->scrollTo(v.toString());
        } else if (type == QLatin1String("image") && key == QLatin1String("path")) {
            const QJsonArray size = props.value("size").toArray();
            static_cast<PluginImage *>(w)->setSource(v.toString(),
                                                     QSizeF(size.at(0).toDouble(), size.at(1).toDouble()));
        } else if (type == QLatin1String("image") && key == QLatin1String("size")) {
            continue;  // goes with a path
        } else if (type == QLatin1String("image") && key == QLatin1String("text")) {
            static_cast<PluginImage *>(w)->setText(v.toString());
        } else if (type == QLatin1String("image") && key == QLatin1String("zoom")) {
            // After the path, when both are given: keys come in their order.
            if (v.isDouble()) static_cast<PluginImage *>(w)->setZoom(v.toDouble());
            else static_cast<PluginImage *>(w)->fit();
        } else if (type == QLatin1String("form") && key == QLatin1String("values")) {
            const QJsonObject values = v.toObject();
            for (QWidget *f : w->findChildren<QWidget *>()) {
                const QString name = f->property("fieldName").toString();
                if (!f->property("fieldName").isValid() || !values.contains(name)) continue;
                if (auto *c = qobject_cast<QCheckBox *>(f)) c->setChecked(values.value(name).toBool());
                else if (auto *b = qobject_cast<QComboBox *>(f)) b->setCurrentText(values.value(name).toString());
                else if (auto *e = qobject_cast<QLineEdit *>(f)) e->setText(PluginTableModel::text(values.value(name)));
            }
        } else if (type == QLatin1String("form") && key == QLatin1String("submit")) {
            if (auto *b = w->findChild<QPushButton *>("formSubmit")) b->setText(literal(v.toString()));
        } else if (type != QLatin1String("split")) {
            note(tr("[pybenchide] \"%1\" of %2 is not understood\n").arg(key, type));
        }
    }
}

// --- looks -----------------------------------------------------------------

void PluginTab::setLook(const Look &look) {
    const bool changed = look.dark != look_.dark;
    look_ = look;
    for (const Part &p : std::as_const(parts_))
        if (auto *ed = qobject_cast<EditorWidget *>(p.widget)) ed->setEditorPalette(look_.palette);
    for (const Part &p : std::as_const(parts_))
        if (auto *t = qobject_cast<qtpyte::TerminalWidget *>(p.widget))
            TerminalTab::applyColors(t, look_.palette, look_.dark);
    for (const Part &p : std::as_const(parts_))
        if (auto *i = qobject_cast<PluginImage *>(p.widget)) i->setDark(look_.dark);
    setTerminalFont(look.terminalFont);
    if (statusIsError_) status_->setStyleSheet(QStringLiteral("color: %1").arg(messagecolors::error(look_.dark).name()));
    setEditorFont(look.editorFont);
    if (changed) client_->setDark(look_.dark);
}

void PluginTab::setEditorFont(const QFont &font) {
    look_.editorFont = font;
    log_->setFont(font);
    for (const Part &p : std::as_const(parts_))
        if (auto *ed = qobject_cast<EditorWidget *>(p.widget)) ed->setEditorFont(font);
    for (const Part &p : std::as_const(parts_))
        if (auto *d = qobject_cast<PluginDocument *>(p.widget)) d->setLook(font, look_.dark);
}

void PluginTab::setTerminalFont(const QFont &font) {
    look_.terminalFont = font;
    for (const Part &p : std::as_const(parts_))
        if (auto *t = qobject_cast<qtpyte::TerminalWidget *>(p.widget)) t->setTerminalFont(font);
}
