// src/plugintable.h
//
// A plugin's `table` part. The plugin holds the rows; this holds the pages
// around what is on screen and asks for others as they are scrolled to, so a
// result of a million rows costs pybenchide no more than one of ten thousand.
//
// HOW MANY ROWS THERE ARE is often not known: counting can cost as much as
// the query. The table is then as long as what the plugin has read, and
// reaching its end asks for a page further on, twice as far each time.
#pragma once

#include <QAbstractTableModel>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QTableView>
#include <QTimer>
#include <QVector>
#include <functional>

class PluginTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    static constexpr int kPage = 200;       // rows in one request
    static constexpr int kKeptPages = 60;   // around the visible rows
    static constexpr int kMostAhead = 50000;

    // Asks the plugin, and calls `done` with its answer (empty on an error or
    // a cancel). Returns what cancel() takes.
    using Done = std::function<void(const QJsonObject &answer)>;
    using Ask = std::function<int(const QString &method, const QJsonObject &params, Done done)>;

    PluginTableModel(Ask ask, std::function<void(int)> cancel, QObject *parent = nullptr);

    // A new result: `version`, `columns` and `total` of its ui/update.
    void setResult(const QJsonObject &update);
    int version() const { return version_; }
    // The rows on screen: their pages are fetched if they aren't here, and
    // requests for pages that have been scrolled past are left unasked.
    void setVisibleRows(int first, int last);

    // Every row in `rows` (sorted), as text, fetching what isn't here. `done`
    // gets nothing if the result changed or a page could not be had.
    void collect(const QVector<int> &rows, std::function<void(const QVector<QJsonArray> &)> done);

    // One value whole: a cell comes with its row cut at 1,000 characters.
    // `done` gets an invalid (undefined) value on an error.
    void whole(int row, int column, std::function<void(const QJsonValue &)> done);
    static bool isCut(const QJsonValue &value);

    bool hasRow(int row) const { return pages_.contains(row / kPage); }
    int keptPages() const { return static_cast<int>(pages_.size()); }
    bool isNumber(int column) const { return numbers_.value(column); }
    static QString text(const QJsonValue &value);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

private:
    void askPage(int page);
    void take(int page, const QJsonObject &answer);
    void setCount(int count);

    Ask ask_;
    std::function<void(int)> cancel_;
    int version_ = 0;
    QStringList names_;
    QVector<bool> numbers_;
    int count_ = 0;
    bool more_ = false;
    bool growing_ = false;
    int visibleFirst_ = 0, visibleLast_ = 0;
    QHash<int, QVector<QJsonArray>> pages_;
    QHash<int, int> asked_;  // page -> request
};

class PluginTable : public QTableView {
    Q_OBJECT

public:
    PluginTable(PluginTableModel::Ask ask, std::function<void(int)> cancel,
                QWidget *parent = nullptr);

    PluginTableModel *tableModel() const { return model_; }
    void setResult(const QJsonObject &update);
    void copySelection();
    static constexpr int kMostCopied = 100000;  // rows

Q_SIGNALS:
    // A cell opened with a double click or Enter.
    void cellOpened(int row, int column);
    void rowSelected(int row, int column);
    void statusMessage(const QString &text);

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void selectionChanged(const QItemSelection &on, const QItemSelection &off) override;

private:
    void lookAtVisible();

    PluginTableModel *model_;
    QTimer visibleTimer_;
    bool sized_ = false;
};
