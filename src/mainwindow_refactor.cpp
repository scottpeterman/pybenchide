// src/mainwindow_refactor.cpp
//
// MainWindow: Rename and Reformat File.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include <QProcess>

#include "fsutil.h"
#include "mainwindow_p.h"
#include "rename.h"

using rename_::Place;

void MainWindow::renameSymbol(EditorWidget *ed, aced::Position at) {
    if (!ed) return;
    if (libraryEditors_.contains(ed)) {
        statusBar()->showMessage(tr("This file belongs to a library"), 5000);
        return;
    }
    if (!LanguageService::isPythonPath(pathOf(ed))) {
        statusBar()->showMessage(tr("Rename works in Python files"), 5000);
        return;
    }
    QHash<QString, QString> texts;
    for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
        if (LanguageService::isPythonPath(it.key()))
            texts.insert(it.key(), QString::fromStdString(it.value()->document()->text()));
    RenameSearch search(&lang_);
    search.start(ed, at, project_ ? project_->root() : QString(),
                 project_ ? project_->exclude : QStringList(), texts);
    // Nothing to ask about: no name there, or no server yet.
    if (search.isDone()) {
        statusBar()->showMessage(search.error(), 5000);
        return;
    }
    RenameDialog dlg(&search, terminalFont(), this);
    if (renameHandler_ ? !renameHandler_(&dlg) : dlg.exec() != QDialog::Accepted) return;
    applyRename(dlg.places(), search.name(), dlg.newName());
}

bool MainWindow::applyRename(const QVector<Place> &places, const QString &from,
                             const QString &to) {
    const QByteArray was = from.toUtf8(), now = to.toUtf8();
    QMap<QString, QVector<aced::Position>> byFile;
    for (const Place &p : places) byFile[p.path].append({p.row, p.column});

    // Everything is worked out before anything is changed: a rename that stops
    // half way is worse than one that does not start.
    const auto refuse = [&](const QString &why) {
        const QString text = tr("Nothing was renamed: %1").arg(why);
        appendConsole(QStringLiteral("[pybenchide] %1\n").arg(text), true);
        statusBar()->showMessage(text, 8000);
        return false;
    };
    QMap<QString, QByteArray> onDisk;
    for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
        const QString name = QFileInfo(it.key()).fileName();
        EditorWidget *ed = editorForPath(it.key());
        QByteArray text;
        if (ed) {
            if (ed->isReadOnly()) return refuse(tr("%1 is read-only").arg(name));
            text = QByteArray::fromStdString(ed->document()->text());
        } else {
            QFile f(it.key());
            if (!f.open(QIODevice::ReadOnly)) return refuse(tr("%1: %2").arg(name, f.errorString()));
            text = f.readAll();
        }
        if ((!ed || !ed->isModified()) && !QFileInfo(it.key()).isWritable())
            return refuse(tr("%1 can't be written").arg(name));
        if (!rename_::replaceAll(&text, it.value(), was, now))
            return refuse(tr("%1 has changed since it was searched. Try again").arg(name));
        if (!ed) onDisk.insert(it.key(), text);
    }

    QStringList failed, unsaved;
    for (auto it = onDisk.cbegin(); it != onDisk.cend(); ++it) {
        QString err;
        if (!fsutil::saveFileAtomically(it.key(), it.value(), &err))
            failed << tr("%1: %2").arg(QDir::toNativeSeparators(it.key()), err);
    }
    // A tab that was saved is saved again, so the files on disk agree with one
    // another. One with changes of its own is left for the person to save.
    for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
        EditorWidget *ed = editorForPath(it.key());
        if (!ed) continue;
        const bool wasSaved = !ed->isModified();
        QByteArray text = QByteArray::fromStdString(ed->document()->text());
        rename_::replaceAll(&text, it.value(), was, now);
        editcmd::applyText(ed, QString::fromUtf8(text));
        if (!wasSaved || !saveEditor(ed)) unsaved << QFileInfo(it.key()).fileName();
    }

    QString done = tr("Renamed %1 to %2: %3 in %4")
                       .arg(from, to,
                            places.size() == 1 ? tr("1 place") : tr("%1 places").arg(places.size()),
                            byFile.size() == 1 ? tr("1 file") : tr("%1 files").arg(byFile.size()));
    if (!unsaved.isEmpty()) done += tr(". Not saved yet: %1").arg(unsaved.join(", "));
    statusBar()->showMessage(done, 8000);
    for (const QString &f : std::as_const(failed))
        appendConsole(tr("[pybenchide] not renamed in %1\n").arg(f), true);
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Rename"),
                             tr("These files could not be written, and still say %1:\n\n%2")
                                 .arg(from, failed.join('\n')));
    return failed.isEmpty();
}

void MainWindow::reformatFile(EditorWidget *ed) {
    if (!ed) return;
    const QString path = pathOf(ed);
    if (!LanguageService::isPythonPath(path)) {
        statusBar()->showMessage(tr("Reformat works on Python files"), 5000);
        return;
    }
    if (ed->isReadOnly()) {
        statusBar()->showMessage(tr("%1 is read-only").arg(QFileInfo(path).fileName()), 5000);
        return;
    }
    const QString tools = settings_.toolsPython();
    const QString python = tools.isEmpty() ? projectPython() : DebugSession::interpreterPath(tools);
    const QString ruff = LspClient::ruffBeside(python);
    // The name lets ruff find the project's own settings, in pyproject.toml or
    // ruff.toml; the text is the tab's.
    QStringList args{"format", "--stdin-filename", path, "-"};
    if (ruff.isEmpty()) args = QStringList{"-m", "ruff"} + args;

    auto *p = new QProcess(this);
    p->setWorkingDirectory(QFileInfo(path).absolutePath());
    const QString text = QString::fromStdString(ed->document()->text());
    const QPointer<EditorWidget> guard(ed);
    const auto finished = std::make_shared<bool>(false);
    const auto fail = [this, p, finished](const QString &why) {
        if (*finished) return;
        *finished = true;
        appendConsole(tr("[pybenchide] not reformatted: %1\n").arg(why), true);
        statusBar()->showMessage(tr("Not reformatted: %1").arg(why), 8000);
        p->deleteLater();
    };
    connect(p, &QProcess::errorOccurred, this, [fail, p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) fail(p->errorString());
    });
    connect(p, &QProcess::finished, this,
            [this, p, guard, text, fail, finished, python, path](int code, QProcess::ExitStatus) {
        if (*finished) return;
        if (code != 0) {
            QString why = QString::fromUtf8(p->readAllStandardError()).trimmed();
            if (why.contains(QLatin1String("No module named")))
                why = tr("ruff is not installed for %1 (use Help > Set Up Python Tools)").arg(python);
            // "error: Failed to parse /long/path/x.py:3:7: Expected ')'..."
            why = why.section(QLatin1Char('\n'), 0, 0);
            why.remove(QRegularExpression(QStringLiteral("^error: ")));
            why.replace(path, QFileInfo(path).fileName());
            fail(why.isEmpty() ? tr("ruff ended with code %1").arg(code) : why);
            return;
        }
        if (!guard) {
            p->deleteLater();
            return;
        }
        if (QString::fromStdString(guard->document()->text()) != text) {
            fail(tr("the file was edited meanwhile. Try again"));
            return;
        }
        *finished = true;
        const int n = editcmd::applyText(guard, QString::fromUtf8(p->readAllStandardOutput()));
        statusBar()->showMessage(n == 0   ? tr("Already formatted")
                                 : n == 1 ? tr("Reformatted 1 line")
                                          : tr("Reformatted %1 lines").arg(n),
                                 5000);
        p->deleteLater();
    });
    if (ruff.isEmpty()) p->start(python, args);
    else p->start(ruff, args);
    p->write(text.toUtf8());
    p->closeWriteChannel();
}
