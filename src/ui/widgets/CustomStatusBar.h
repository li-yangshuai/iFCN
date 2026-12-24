#ifndef CUSTOMSTATUSBAR_H
#define CUSTOMSTATUSBAR_H

#include <QWidget>
#include <QScrollArea>
#include <QLabel>
#include <QVBoxLayout>
#include <QTimer>  
#include <QScrollBar>  
#include <QApplication>  // 用于强制处理事件队列
#include<QTextEdit>
#include <QElapsedTimer>
#include <QProgressBar>
#include <QList>

class QToolButton;
class CustomStatusBar : public QWidget
{
    Q_OBJECT

public:
    explicit CustomStatusBar(QWidget *parent = nullptr);
    void addMessage(const QString &message);
    void addPlacementMessage(const QString &message);
    void startOperation(const QString &title, const QString &detail);
    void updateOperation(const QString &detail, int value = -1, int maximum = 0);
    void finishOperation(const QString &message);
    void failOperation(const QString &message);
    void setMessagesMuted(bool muted);
    bool messagesMuted() const;
    void setCanvasScale(qreal scale, qreal minimum = 0.05);
    void showCanvasControls(bool show);

signals:
    void canvasScaleRequested(qreal scale);
    void fitRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void appendMessage(const QString &message, Qt::TextFormat format);
    void flushLog();
    void ensureOperationWidget();
    void showOperationWidget();
    void refreshOperationElapsed();
    void setSummaryState(const QString &label, const QString &state);
    void endOperation(const QString &message, bool success);

    QVBoxLayout *mainLayout = nullptr;
    QWidget *summaryWidget = nullptr;
    QLabel *summaryBadgeLabel = nullptr;
    class SummaryLabel;
    SummaryLabel *latestMessageLabel = nullptr;
    QToolButton *detailsButton = nullptr;
    QWidget *canvasDivider = nullptr;
    QToolButton *canvasZoom = nullptr;
    QToolButton *fitCanvas = nullptr;
    QWidget *statusContent = nullptr;
    QScrollArea *scrollArea = nullptr;
    QVBoxLayout *statusLayout = nullptr;
    struct LogEntry {
        QString text;
        QString toolTip;
        Qt::TextFormat format;
    };
    QList<LogEntry> pendingLog;
    QWidget *operationWidget = nullptr;
    QLabel *operationTitleLabel = nullptr;
    QLabel *operationDetailLabel = nullptr;
    QProgressBar *operationProgressBar = nullptr;
    QTimer *operationTimer = nullptr;
    QElapsedTimer operationElapsed;
    bool statusMessagesMuted = false;
    QLabel *operationCountLabel = nullptr;
};

#endif // CUSTOMSTATUSBAR_H
