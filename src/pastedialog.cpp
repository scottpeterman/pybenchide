// src/pastedialog.cpp
#include "pastedialog.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include "fileops.h"
#include "fsutil.h"

PasteDialog::PasteDialog(const QStringList &sources, const QString &destDir, bool move,
                         QWidget *parent)
    : QDialog(parent), m_sources(sources), m_move(move) {
    setObjectName("pasteDialog");
    setWindowTitle(move ? tr("Move") : tr("Copy"));

    auto *lay = new QVBoxLayout(this);
    const QString what =
        sources.size() == 1
            ? QDir::toNativeSeparators(sources.first())
            : tr("%1 items").arg(sources.size());
    auto *head = new QLabel((move ? tr("Move %1") : tr("Copy %1")).arg(what), this);
    head->setTextFormat(Qt::PlainText);
    head->setWordWrap(true);
    lay->addWidget(head);

    auto *form = new QFormLayout;
    if (sources.size() == 1) {
        m_name = new QLineEdit(QFileInfo(sources.first()).fileName(), this);
        m_name->setObjectName("pasteName");
        form->addRow(tr("New name:"), m_name);
    }
    m_dir = new QLineEdit(QDir::toNativeSeparators(destDir), this);
    m_dir->setObjectName("pasteDir");
    auto *browse = new QToolButton(this);
    browse->setText(QStringLiteral("..."));
    browse->setToolTip(tr("Choose a folder"));
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("To Directory"), this->destDir());
        if (!d.isEmpty()) m_dir->setText(QDir::toNativeSeparators(d));
    });
    auto *dirRow = new QHBoxLayout;
    dirRow->addWidget(m_dir, 1);
    dirRow->addWidget(browse);
    form->addRow(tr("To directory:"), dirRow);
    lay->addLayout(form);

    m_problem = new QLabel(this);
    m_problem->setObjectName("pasteProblem");
    QPalette pal = m_problem->palette();
    pal.setColor(QPalette::WindowText, QColor(0xc0, 0x39, 0x2b));
    m_problem->setPalette(pal);
    m_problem->setWordWrap(true);
    lay->addWidget(m_problem);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(move ? tr("Move") : tr("Copy"));
    connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
        if (problem().isEmpty()) accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(m_buttons);

    if (m_name) connect(m_name, &QLineEdit::textChanged, this, &PasteDialog::validate);
    connect(m_dir, &QLineEdit::textChanged, this, &PasteDialog::validate);
    validate();

    resize(qMax(sizeHint().width(), 520), sizeHint().height());
    if (m_name) {
        // The stem selected, as PyCharm does, so typing replaces the name and
        // keeps the extension.
        const QString n = m_name->text();
        const fileops::NameParts parts = fileops::splitName(n, QFileInfo(sources.first()).isDir());
        m_name->setFocus();
        m_name->setSelection(0, int(parts.base.size()));
    } else {
        m_dir->setFocus();
        m_dir->selectAll();
    }
}

QString PasteDialog::newName() const { return m_name ? m_name->text().trimmed() : QString(); }

QString PasteDialog::destDir() const {
    const QString d = m_dir->text().trimmed();
    return d.isEmpty() ? d : QDir::cleanPath(QDir::fromNativeSeparators(d));
}

QString PasteDialog::problem() const {
    if (m_name) {
        const QString n = newName();
        if (n.isEmpty() || n == QLatin1String(".") || n == QLatin1String("..") ||
            n.contains(QLatin1Char('/')) || n.contains(QLatin1Char('\\')))
            return tr("Not a valid name.");
    }
    const QString d = destDir();
    if (d.isEmpty() || !QFileInfo(d).isDir()) return tr("The folder does not exist.");
    if (m_name) {
        const QString target = d + QLatin1Char('/') + newName();
        if (QDir::cleanPath(target).compare(QDir::cleanPath(m_sources.first()), fsutil::kPathCase) == 0)
            return m_move ? tr("It is already there: give it another name or choose another folder.")
                          : tr("Give the copy another name, or choose another folder.");
    }
    return {};
}

void PasteDialog::validate() {
    const QString p = problem();
    m_problem->setText(p);
    m_problem->setVisible(!p.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(p.isEmpty());
}
