#pragma once

#include <QPlainTextEdit>

class VerilogSourceEditor final : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit VerilogSourceEditor(QWidget *parent = nullptr);
    void setWorkspaceScale(int scale);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void updateGutter();
    void paintLineNumbers();
    void highlightCurrentLine();

    QWidget *lineNumbers;
    qreal extraPoints = 0;
    int workspaceScale = 100;
};
