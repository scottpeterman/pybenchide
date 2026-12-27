// src/findinfiles.h
//
// Edit → Find in Files: a search across the project, listed in a Find tab in
// the bottom panel, grouped by file the way References is.
//
// THE SEARCH runs on a worker thread with aced::Search, the same engine as the
// find bar, so case, whole word and regex mean the same thing in both, and
// columns come back as UTF-8 byte offsets, which is what the editor and
// jumpTo() count in. Matches do not span lines, as in the find bar.
//
// WHAT IS SKIPPED: anything the project tree excludes (project.json's
// `exclude`), any folder with a pyvenv.cfg in it whatever its name (a venv
// called `env39` is still a venv), symlinked folders (a loop is one link
// away), binary files (a NUL in the first 8 KB, fsutil::looksBinary) and
// files over a size limit. The skipped counts are in the status line.
//
// OPEN TABS are searched as they are in the editor, unsaved edits included,
// not as they are on disk: the line a result names is then the line the tab
// shows.
#pragma once

#include <QHash>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace findfiles {

struct Query {
    QString text;
    bool caseSensitive = false;
    bool wholeWord = false;
    bool regex = false;
    // Globs matched against the file name, separated by commas or spaces:
    // "*.py", "*.py, *.txt". Empty searches every file.
    QString mask;
};

struct Hit {
    int row = 0;     // 0-based
    int column = 0;  // UTF-8 bytes
    int length = 0;  // UTF-8 bytes
    QString line;    // the line's text, for the list
    QByteArray text; // what matched, for Replace to find it again
    int shownAt = -1;     // the match in `line`, in characters; -1 if cut off
    int shownLength = 0;
    bool operator==(const Hit &o) const {
        return row == o.row && column == o.column && length == o.length && text == o.text;
    }
};

struct FileHits {
    QString path;  // absolute
    QVector<Hit> hits;
};

struct Limits {
    qint64 maxFileBytes = 10 * 1024 * 1024;
    int maxMatches = 10000;
};

struct Result {
    QVector<FileHits> files;  // in path order
    int matches = 0;
    int searched = 0;      // files read and searched
    int skippedBinary = 0;
    int skippedLarge = 0;
    bool truncated = false;  // stopped at Limits::maxMatches
    bool cancelled = false;
    QString error;           // an invalid regex; nothing searched
};

// Empty when the query can be run; otherwise why not (an empty field, a
// regex that does not compile).
QString check(const Query &q);

// The whole search, on the calling thread. `openTexts` maps an absolute path
// to the text of its open tab, which is searched in place of the file.
// Returns early, with `cancelled` set, once `cancel` is set.
Result search(const QString &root, const QStringList &exclude, const Query &q,
              const QHash<QString, QString> &openTexts, const std::atomic<bool> &cancel,
              const Limits &limits = {});

// "12 matches in 4 files", with what was skipped.
QString summary(const Result &r);

}  // namespace findfiles

// The Find tab: a search row (the text, Aa / Word / .*, a file mask, Find)
// over the results. Activating a result asks for it to be opened.
//
// REPLACE adds a second row, a tick beside each result and a column with the
// line as it will be. It replaces the ticked results of the last search and
// nothing else: once the search row says something different, Replace waits for
// Find. The text goes in as it is typed, as in the find bar: "$1" is a dollar
// and a one, with .* on too.
class FindInFilesPanel : public QWidget {
    Q_OBJECT

public:
    explicit FindInFilesPanel(QWidget *parent = nullptr);
    ~FindInFilesPanel() override;

    // Where to search, and what not to. Set before each search.
    void setScope(const QString &root, const QStringList &exclude);
    QString root() const { return root_; }
    // Called on the UI thread as each search starts: the open tabs' texts.
    void setOpenTextsProvider(std::function<QHash<QString, QString>()> f) {
        openTexts_ = std::move(f);
    }
    void setLimits(const findfiles::Limits &l) { limits_ = l; }
    void setResultFont(const QFont &f);

    void setSearchText(const QString &text);
    QString searchText() const;
    findfiles::Query query() const;
    void setQuery(const findfiles::Query &q);
    // The search field, focused with its text selected.
    void focusSearch();

    // Starts a search, cancelling one still running. False (with the reason
    // in the status line) if there is nothing to search for or nowhere to
    // search.
    bool start();
    bool isSearching() const { return searching_; }

    void setReplaceVisible(bool on);
    bool isReplaceVisible() const { return replacing_; }
    QLineEdit *replaceField() const { return replace_; }
    QPushButton *replaceButton() const { return replaceGo_; }
    // The results whose tick is on, by file.
    QVector<findfiles::FileHits> ticked() const;
    QString status() const;
    QTreeWidget *results() const { return tree_; }
    const findfiles::Result &lastResult() const { return last_; }

signals:
    void openRequested(const QString &path, int row, int column, int length);
    void finished();
    void replaceRequested(const QVector<findfiles::FileHits> &files, const QString &to);

private:
    void showResult(const findfiles::Result &r, int generation);
    void setStatus(const QString &s);
    void showReplacements();   // the ticks, and the third column
    void updateReplaceButton();

    QLineEdit *find_ = nullptr;
    QCheckBox *case_ = nullptr;
    QCheckBox *word_ = nullptr;
    QCheckBox *regex_ = nullptr;
    QLineEdit *mask_ = nullptr;
    QPushButton *go_ = nullptr;
    QLabel *status_ = nullptr;
    QWidget *replaceRow_ = nullptr;
    QLineEdit *replace_ = nullptr;
    QPushButton *replaceGo_ = nullptr;
    QLabel *replaceNote_ = nullptr;
    QTimer replaceTimer_;
    QTimer tickTimer_;
    bool replacing_ = false;
    findfiles::Query searched_;  // what the results are the results of
    QTreeWidget *tree_ = nullptr;

    QString root_;
    QStringList exclude_;
    std::function<QHash<QString, QString>()> openTexts_;
    findfiles::Limits limits_;
    QFont resultFont_;
    bool searching_ = false;
    int generation_ = 0;
    std::shared_ptr<std::atomic<bool>> cancel_;
    findfiles::Result last_;
};
