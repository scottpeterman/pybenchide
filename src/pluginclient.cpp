// src/pluginclient.cpp
#include "pluginclient.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaMethod>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <memory>

namespace {

const char *kModule = "pybenchide_plugin";

QString appearanceName(bool dark) {
    return dark ? QStringLiteral("dark") : QStringLiteral("light");
}

bool isPasswordField(const QJsonObject &o) {
    return o.value("kind").toString() == QLatin1String("password") && o.contains("name");
}

// The names of the password fields anywhere in `v`.
void collectSecrets(const QJsonValue &v, QSet<QString> *names) {
    if (v.isArray()) {
        for (const QJsonValue &e : v.toArray()) collectSecrets(e, names);
    } else if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (isPasswordField(o)) names->insert(o.value("name").toString());
        for (const QJsonValue &e : o) collectSecrets(e, names);
    }
}

// `v` with every password blanked: a password field's own value, and whatever
// goes by the name of one.
QJsonValue withoutSecrets(const QJsonValue &v, const QSet<QString> &names) {
    if (v.isArray()) {
        QJsonArray out;
        for (const QJsonValue &e : v.toArray()) out.append(withoutSecrets(e, names));
        return out;
    }
    if (!v.isObject()) return v;
    const QJsonObject o = v.toObject();
    const bool field = isPasswordField(o);
    // A `change` event names the field and gives its value beside it.
    const bool change = names.contains(o.value("name").toString());
    QJsonObject out;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const bool secret = names.contains(it.key()) ||
                            ((field || change) && it.key() == QLatin1String("value"));
        out.insert(it.key(), secret ? QJsonValue(QStringLiteral("***"))
                                    : withoutSecrets(it.value(), names));
    }
    return out;
}

}  // namespace

PluginClient::PluginClient(QObject *parent) : JsonRpcProcess(parent) {
    startTimer_.setSingleShot(true);
    startTimer_.setInterval(15000);
    connect(&startTimer_, &QTimer::timeout, this, [this] {
        if (state() == State::Starting)
            fail(tr("%1 did not answer within %2 seconds")
                     .arg(peerName(), QString::number(startTimer_.interval() / 1000.0)));
    });
    connect(this, &JsonRpcProcess::stateChanged, this, [this](State s) {
        if (s != State::Starting) startTimer_.stop();
    });
}

QString PluginClient::moduleDir(QString *error) {
    // One for the app's life, removed at its end.
    static std::unique_ptr<QTemporaryDir> dir;
    if (error) error->clear();
    const auto written = [] {
        const QDir from(QStringLiteral(":/python/%1").arg(QLatin1String(kModule)));
        const QDir to(dir->filePath(QLatin1String(kModule)));
        for (const QString &name : from.entryList(QDir::Files))
            if (!to.exists(name)) return false;
        return true;
    };
    // Looked at each time: a clean-up of /tmp may have been by.
    if (dir && dir->isValid() && written()) return dir->path();
    dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/pybenchide-plugins-XXXXXX");
    const QDir from(QStringLiteral(":/python/%1").arg(QLatin1String(kModule)));
    bool ok = dir->isValid() && QDir(dir->path()).mkdir(QLatin1String(kModule));
    for (const QString &name : from.entryList(QDir::Files))
        ok = ok && QFile::copy(from.filePath(name),
                               dir->filePath(QLatin1String(kModule) + QStringLiteral("/") + name));
    if (ok) return dir->path();
    if (error) *error = tr("could not write to %1").arg(QDir::tempPath());
    dir.reset();
    return QString();
}

void PluginClient::start(const PluginManifest &plugin, const QString &python,
                         const QString &dataDir, const QString &projectDir, bool dark) {
    reset();
    plugin_ = plugin;
    pythonVersion_.clear();
    python_ = python;
    secrets_.clear();
    QString error;
    const QString module = moduleDir(&error);
    if (module.isEmpty()) {
        fail(error);
        return;
    }
    if (!QDir().mkpath(dataDir)) {
        fail(tr("could not make the folder %1").arg(dataDir));
        return;
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Only ours: packages from the user's own PYTHONPATH are what the
    // plugin's venv is there to be free of.
    env.insert(QStringLiteral("PYTHONPATH"), module);
    env.remove(QStringLiteral("PYTHONHOME"));
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    setEnvironment(env);
    startTimer_.start();
    launch(python,
           {QStringLiteral("-m"), QLatin1String(kModule), QFileInfo(plugin.mainPath()).absoluteFilePath()},
           dataDir,
           QJsonObject{{"protocol", PluginManifest::kProtocol},
                       {"app", QJsonObject{{"name", "pybenchide"},
                                           {"version", QStringLiteral(PYBENCHIDE_VERSION)}}},
                       {"dataDir", QDir(dataDir).absolutePath()},
                       {"projectDir", projectDir.isEmpty() ? QJsonValue() : QJsonValue(projectDir)},
                       {"appearance", appearanceName(dark)}});
}

void PluginClient::setDark(bool dark) {
    notify(QStringLiteral("appearance"), QJsonObject{{"appearance", appearanceName(dark)}});
}

int PluginClient::sendEvent(const QString &id, const QString &event, const QJsonObject &data,
                            Callback done) {
    return request(QStringLiteral("ui/event"),
                   QJsonObject{{"id", id}, {"event", event}, {"data", data}}, std::move(done));
}

void PluginClient::refuse(const QJsonValue &id, const QString &why) {
    replyError(id, -32000, why);
}

void PluginClient::onInitialized(const QJsonObject &result) {
    pythonVersion_ = result.value("python").toString();
    if (!plugin_.allowsPython(pythonVersion_))
        fail(tr("%1 needs Python %2, and was started with %3")
                 .arg(peerName(), plugin_.python, pythonVersion_));
}

void PluginClient::onRequest(const QJsonValue &id, const QString &method,
                             const QJsonObject &params) {
    static const QMetaMethod signal = QMetaMethod::fromSignal(&PluginClient::hostRequest);
    static const QStringList known{QStringLiteral("host/message"), QStringLiteral("host/confirm"),
                                   QStringLiteral("host/pickFile"),
                                   QStringLiteral("host/openFile")};
    // With nobody to answer it the plugin would wait for ever.
    if (known.contains(method) && isSignalConnected(signal))
        Q_EMIT hostRequest(id, method, params);
    else
        JsonRpcProcess::onRequest(id, method, params);
}

void PluginClient::onNotification(const QString &method, const QJsonObject &params) {
    // Whether or not the log is on now: it may be by the time one is typed.
    if (method == QLatin1String("ui/set") || method == QLatin1String("ui/update"))
        collectSecrets(params, &secrets_);
}

void PluginClient::onBadFrame(const QString &error) {
    // Where the next message starts can't be known any more.
    fail(tr("%1 sent something that is not the plugin protocol (%2)").arg(peerName(), error));
}

QByteArray PluginClient::trafficText(bool, const QJsonObject &message,
                                     const QByteArray &raw) const {
    const QString method = message.value("method").toString();
    if (method == QLatin1String("terminal/input") || method == QLatin1String("terminal/output")) {
        // Passwords are typed there too, and a device's configuration shown.
        QJsonObject params = message.value("params").toObject();
        params.insert("data", method == QLatin1String("terminal/input")
                                  ? QStringLiteral("***")
                                  : tr("(%1 characters of base64)")
                                        .arg(params.value("data").toString().size()));
        QJsonObject out = message;
        out.insert("params", params);
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
    }
    if (!method.startsWith(QLatin1String("ui/"))) return raw;
    QSet<QString> names = secrets_;
    collectSecrets(message, &names);  // a ui/set is logged before it is handled
    if (names.isEmpty()) return raw;
    QJsonObject out = message;
    out.insert("params", withoutSecrets(message.value("params"), names));
    return QJsonDocument(out).toJson(QJsonDocument::Compact);
}

QString PluginClient::exitHint(const QString &stderrTail) const {
    // A traceback's last line says it: "ModuleNotFoundError: No module named
    // 'psycopg'". So does a sys.exit("...")'s only one.
    const QStringList lines = stderrTail.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
    if (last.startsWith(QLatin1String("ModuleNotFoundError")) && !plugin_.requires_.isEmpty()) {
        // Set Up Python Tools is no help to one that has a venv of its own.
        const bool own = QDir::fromNativeSeparators(python_).startsWith(plugin_.dir + "/");
        return tr("%1 needs packages that are not all in the Python it was started with "
                  "(%2): %3.\n%4 (%5)")
            .arg(peerName(), python_, plugin_.requires_.join(QStringLiteral(", ")),
                 own ? tr("Install them there with pip.")
                     : tr("Help > Set Up Python Tools installs them. Or make a venv in its "
                          "folder, %1, and install them there with pip: pybenchide then uses "
                          "that one.")
                           .arg(QDir::toNativeSeparators(plugin_.dir + "/.venv")),
                 last.left(200));
    }
    return last.isEmpty() ? QString() : tr("%1 ended: %2").arg(peerName(), last.left(300));
}

QString PluginClient::peerName() const {
    return plugin_.isValid() ? plugin_.name : tr("the plugin");
}
