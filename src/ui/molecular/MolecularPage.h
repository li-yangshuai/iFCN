#pragma once

#include <QMainWindow>

class MolecularPage : public QMainWindow
{
    Q_OBJECT
public:
    explicit MolecularPage(QWidget *parent);
    QWidget *tabSlot() const { return tabs; }
    virtual QString documentName() const = 0;
    virtual bool load(const QString &path) = 0;
    virtual bool maybeSave() = 0;

signals:
    void titleChanged();

protected:
    void closeEvent(QCloseEvent *event) override;
    static QString savePath(QWidget *parent, const QString &title, const QString &suggested,
                            const QString &filter, const QString &suffix);
    static void persist(const QString &path, const QByteArray &contents);
    QWidget *tabs = nullptr;
};
