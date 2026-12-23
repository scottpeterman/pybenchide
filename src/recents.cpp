// src/recents.cpp
#include "recents.h"

#include <QFileInfo>

#include "debugsession.h"
#include "appstate.h"

namespace recents {

namespace {

QStringList read(const char *key, bool dirs) {
    QSettings s = appState();
    const QStringList stored = s.value(key).toStringList();
    QStringList out;
    for (const QString &p : stored) {
        const QFileInfo fi(p);
        if (dirs ? fi.isDir() : fi.isFile()) out << p;
    }
    if (out != stored) s.setValue(key, out);
    return out;
}

void push(const char *key, const QString &path) {
    const QString p = DebugSession::normalizePath(path);
    if (p.isEmpty()) return;
    QSettings s = appState();
    QStringList l = s.value(key).toStringList();
    l.removeAll(p);
    l.prepend(p);
    while (l.size() > kMax) l.removeLast();
    s.setValue(key, l);
}

}  // namespace

QStringList files() { return read("recentFiles", false); }
QStringList projects() { return read("recentProjects", true); }
void addFile(const QString &path) { push("recentFiles", path); }
void addProject(const QString &path) { push("recentProjects", path); }

void clear() {
    QSettings s = appState();
    s.remove("recentFiles");
    s.remove("recentProjects");
}

QString lastProject() {
    QSettings s = appState();
    return s.value("lastProject").toString();
}

void setLastProject(const QString &path) {
    QSettings s = appState();
    if (path.isEmpty())
        s.remove("lastProject");
    else
        s.setValue("lastProject", DebugSession::normalizePath(path));
}

bool reopenLastProject() {
    QSettings s = appState();
    return s.value("reopenLastProject", true).toBool();
}

void setReopenLastProject(bool on) {
    QSettings s = appState();
    s.setValue("reopenLastProject", on);
}

}  // namespace recents
