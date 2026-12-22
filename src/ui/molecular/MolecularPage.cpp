#include "MolecularPage.h"
#include <QCloseEvent>
#include <QFileDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QSaveFile>
#include <stdexcept>

MolecularPage::MolecularPage(QWidget *parent) : QMainWindow(parent, Qt::Widget)
{
    setWindowFlags(Qt::Widget);
    menuBar()->hide();
}

QString MolecularPage::savePath(QWidget *parent, const QString &title, const QString &suggested,
                                const QString &filter, const QString &suffix)
{
    QFileDialog dialog(parent, title, suggested, filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setDefaultSuffix(suffix);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    const auto path = dialog.selectedFiles().value(0);
    if (path.isEmpty() || path.endsWith("." + suffix, Qt::CaseInsensitive))
        return path;

    // A typed dotted name can suppress defaultSuffix. In this case the
    // native dialog has not confirmed replacement of the actual destination.
    const auto destination = path + "." + suffix;
    if (QFileInfo::exists(destination) &&
        QMessageBox::question(parent, title, tr("Replace the existing file %1?").arg(destination),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return {};
    return destination;
}

void MolecularPage::persist(const QString &path, const QByteArray &contents)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit())
        throw std::runtime_error(QString("%1 — %2").arg(path, file.errorString()).toStdString());
}

void MolecularPage::closeEvent(QCloseEvent *e)
{
    if (maybeSave())
        e->accept();
    else
        e->ignore();
}
