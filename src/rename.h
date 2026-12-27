// src/rename.h
//
// Rename: every place a Python name is used, and the dialog that shows them
// before anything is changed.
//
// WHY NOT textDocument/rename. jedi looks for a name in the project's files
// and stops after 30 that use it, without a word. A rename built on that
// breaks every file after the thirtieth. So RenameSearch takes jedi's
// references and then does its own search of the project for the word, and asks
// jedi about each place that was not in the first answer: a definition request
// is about 3 ms, and works for a file that is not open.
//
// Each place ends up as one of three things. Sure: jedi ties it to the same
// definition. Unsure: jedi has no answer, which is a comment, a string, or an
// object whose type it cannot tell; these are listed for the person to tick.
// Elsewhere: it is another thing with the same name, and is only counted.
#pragma once

#include <QDialog>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <memory>

#include "aced/delta.h"
#include "findinfiles.h"
#include "languageservice.h"

class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace rename_ {

struct Place {
    QString path;
    int row = 0;
    int column = 0;  // UTF-8 bytes
    QString line;
    bool operator==(const Place &o) const {
        return path == o.path && row == o.row && column == o.column;
    }
};

// The Python name at `column` (bytes) of `line`, and where it starts. Empty
// for a keyword, a number, or no name at all.
QString nameAt(const std::string &line, int column, int *start = nullptr);
// Why `name` cannot be a Python name; empty if it can.
QString whyNotAName(const QString &name);
// The name defined at `at` cannot be seen outside its function: a parameter
// or a variable of a def.
bool isLocal(const QStringList &lines, aced::Position at);
// `text` with the name at each position replaced. False, with `text` as it
// was, if one of them is not `from` any more.
bool replaceAll(QByteArray *text, const QVector<aced::Position> &at, const QByteArray &from,
                const QByteArray &to);

}  // namespace rename_

class RenameSearch : public QObject {
    Q_OBJECT

public:
    explicit RenameSearch(LanguageService *lang, QObject *parent = nullptr);
    ~RenameSearch() override;

    // Finds the places of the name at `at` in `ed`. `root` is the project's,
    // or empty for a file on its own, which is not searched beyond what jedi
    // finds. `openTexts` are the tabs as they stand, by path.
    void start(acedqt::EditorWidget *ed, aced::Position at, const QString &root,
               const QStringList &exclude, const QHash<QString, QString> &openTexts);

    QString name() const { return name_; }
    bool isDone() const { return done_; }
    QString error() const { return error_; }  // nothing can be renamed, and why
    const QVector<rename_::Place> &sure() const { return sure_; }
    const QVector<rename_::Place> &unsure() const { return unsure_; }
    int elsewhere() const { return elsewhere_; }
    // More places than are worth asking about; these were not.
    int unchecked() const { return unchecked_; }
    // The lines of a file as the search saw it.
    QStringList linesOf(const QString &path) const;

    static constexpr int kMaxChecks = 2000;

Q_SIGNALS:
    void progress(int done, int total);
    void finished();

private:
    void onReferences(const QVector<LanguageService::Location> &refs);
    void onSearched(const findfiles::Result &r);
    void check();
    void finish(const QString &error = QString());
    bool isOurs(const QString &path) const;
    static QString key(const QString &path, int row, int column);

    QPointer<LanguageService> lang_;
    QString name_, root_, serverRoot_, error_;
    QStringList exclude_;
    QHash<QString, QString> openTexts_;
    mutable QHash<QString, QStringList> lines_;
    QVector<LanguageService::Location> definitions_;
    QSet<QString> known_;  // places, and definitions, of this name
    QVector<rename_::Place> sure_, unsure_, queue_;
    int next_ = 0, answered_ = 0, elsewhere_ = 0, unchecked_ = 0;
    bool done_ = false;
    std::shared_ptr<std::atomic<bool>> cancel_;
};

class RenameDialog : public QDialog {
    Q_OBJECT

public:
    // Shows `search` as it goes. OK waits for it to finish.
    RenameDialog(RenameSearch *search, const QFont &codeFont, QWidget *parent = nullptr);

    QString newName() const;
    // The ticked ones.
    QVector<rename_::Place> places() const;

    QLineEdit *nameField() const { return name_; }
    QTreeWidget *list() const { return tree_; }
    QLabel *summary() const { return summary_; }
    QLabel *note() const { return note_; }
    QDialogButtonBox *buttons() const { return box_; }

private:
    void fill();
    void validate();

    QPointer<RenameSearch> search_;
    QFont codeFont_;
    QLineEdit *name_ = nullptr;
    QLabel *summary_ = nullptr;
    QLabel *note_ = nullptr;
    QTreeWidget *tree_ = nullptr;
    QDialogButtonBox *box_ = nullptr;
};
