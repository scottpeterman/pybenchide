// src/pluginmanager.h
//
// View > Plugins > Manage Plugins: what is added and linked, with versions and
// the state of its packages, and the buttons to add, link, rebuild and remove.
// It lists and asks; the window does the work.
#pragma once

#include <QDialog>
#include <QVector>
#include <functional>

#include "pluginstore.h"

class QLabel;
class QPushButton;
class QTreeWidget;

class PluginManager : public QDialog {
    Q_OBJECT

public:
    struct Row {
        PluginManifest plugin;
        QString dir;     // where it is
        bool linked = false;
        bool shadowed = false;  // added, but a linked one has its id
        QString error;   // a linked one whose plugin.json can't be used
        PluginStore::Env env;
    };

    explicit PluginManager(QWidget *parent = nullptr);

    void setRows(const QVector<Row> &rows);
    // The one selected; null when none is.
    const Row *current() const;
    void select(const QString &dir);

    QTreeWidget *list() const { return list_; }
    QPushButton *button(const char *name) const;

Q_SIGNALS:
    void addZip();
    void addFolder();
    void linkFolder();
    void openPlugin(const QString &id);
    void rebuild(const QString &dir);
    void remove(const QString &dir);

private:
    void updateButtons();

    QVector<Row> rows_;
    QTreeWidget *list_ = nullptr;
    QLabel *about_ = nullptr;
    QPushButton *open_ = nullptr;
    QPushButton *rebuild_ = nullptr;
    QPushButton *remove_ = nullptr;
};
