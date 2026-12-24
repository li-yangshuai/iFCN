#include "CustomStatusBar.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include <QAction>
#include <QDesktopServices>
#include <QFrame>
#include <QMenu>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QPainter>
#include <QRegularExpression>
#include <QSizePolicy>
#include <QStyle>
#include <QTime>
#include <QToolButton>
#include "ui/UiScale.h"
#include <QUrl>

namespace {

constexpr int maxLogEntries = 100;

class StatusBadge final : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QLabel::paintEvent(event);
        // The dot shares the state's text color and sits inside the left padding.
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().windowText());
        const int side = UiScale::px(7);
        painter.drawEllipse(QRectF(0, (height() - side) / 2.0, side, side));
    }
};

QString escapedStatusText(const QString &text)
{
    QString escaped = text.toHtmlEscaped();
    escaped.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
    return escaped;
}

struct StatusLink {
    int start;
    int end;
    QString href;
};

QList<StatusLink> existingPaths(const QString &message)
{
    static const QRegularExpression pathStart(
        QStringLiteral(R"((?:[A-Za-z]:[\\/]|/|(?<!\S)[^\s;:/\\]+[\\/]))"));

    QList<StatusLink> links;
    int searchFrom = 0;
    while (searchFrom < message.size()) {
        const QRegularExpressionMatch match = pathStart.match(message, searchFrom);
        if (!match.hasMatch()) {
            break;
        }

        const int start = match.capturedStart();
        int end = message.size();
        const int semicolon = message.indexOf(QLatin1Char(';'), start);
        const int newline = message.indexOf(QLatin1Char('\n'), start);
        const int elapsed = message.indexOf(QStringLiteral(" | elapsed "), start);
        for (const int boundary : {semicolon, newline, elapsed}) {
            if (boundary >= 0) {
                end = qMin(end, boundary);
            }
        }

        QString candidate = message.mid(start, end - start).trimmed();
        auto trimTrailingPunctuation = [&candidate]() {
            while (!candidate.isEmpty()
                   && QStringLiteral(".,)]}\"").contains(candidate.back())) {
                candidate.chop(1);
            }
        };
        trimTrailingPunctuation();
        while (!candidate.isEmpty() && !QFileInfo(candidate).exists()) {
            const int lastSpace = candidate.lastIndexOf(QLatin1Char(' '));
            if (lastSpace < 0) {
                break;
            }
            candidate = candidate.left(lastSpace).trimmed();
            trimTrailingPunctuation();
        }

        const QFileInfo pathInfo(candidate);
        if (!candidate.isEmpty() && pathInfo.exists()) {
            const QString href = QUrl::fromLocalFile(pathInfo.absoluteFilePath())
                                     .toString(QUrl::FullyEncoded)
                                     .toHtmlEscaped();
            searchFrom = start + candidate.size();
            links.append({start, searchFrom, href});
        } else {
            searchFrom = start + 1;
        }
    }
    return links;
}

QString statusHtml(const QString &text, const QList<StatusLink> &links)
{
    QString html;
    int copyFrom = 0;
    for (const auto &link : links) {
        if (link.start >= link.end) continue;
        html += escapedStatusText(text.mid(copyFrom, link.start - copyFrom));
        html += QStringLiteral("<a href=\"%1\">%2</a>")
                    .arg(link.href, escapedStatusText(text.mid(link.start, link.end - link.start)));
        copyFrom = link.end;
    }
    html += escapedStatusText(text.mid(copyFrom));
    return html;
}

QString statusToolTip(const QString &message, const QList<StatusLink> &links)
{
    return links.isEmpty() ? message : message + QObject::tr("\nCtrl+click a file path to open its folder.");
}

void enablePathOpening(QLabel *label)
{
    if (label == nullptr) {
        return;
    }
    label->setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByMouse);
    label->setOpenExternalLinks(false);
    QObject::connect(label, &QLabel::linkActivated, label, [](const QString &link) {
        if ((QApplication::keyboardModifiers() & Qt::ControlModifier) == 0) {
            return;
        }
        const QString localPath = QUrl(link).toLocalFile();
        const QFileInfo pathInfo(localPath);
        if (!pathInfo.exists()) {
            return;
        }
        const QString directory = pathInfo.isDir()
            ? pathInfo.absoluteFilePath()
            : pathInfo.absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
    });
}

} // namespace

class CustomStatusBar::SummaryLabel final : public QLabel
{
public:
    explicit SummaryLabel(QWidget *area) : QLabel(area)
    {
        // The summary always elides to the available space. Keep QLabel's
        // changing text size hint out of the main window's layout, otherwise
        // every coordinate update can repaint the entire circuit canvas.
        area->installEventFilter(this);
        setGeometry(area->rect());
    }

    void setMessage(const QString &message, Qt::TextFormat format = Qt::RichText)
    {
        if (message == original && format == textFormat()) return;
        original = message;
        singleLine = message;
        setTextFormat(format);
        if (format == Qt::PlainText) {
            links.clear();
            setToolTip(message);
            updateText();
            return;
        }
        // Resolve paths once. Dragging the window must not query the filesystem.
        links = existingPaths(message);
        // Keep trailing solver statistics in Details and the tooltip. Preserve
        // the waveform filename when the one-line message is elided.
        if (!links.isEmpty() && message.mid(links.last().end, 2) == " [" && message.endsWith(']'))
            singleLine.truncate(links.last().end);
        singleLine.replace('\n', ' ').replace('\r', ' ').replace('\t', ' ');
        setToolTip(statusToolTip(message, links));
        updateText();
    }

    QString logText() const
    {
        return textFormat() == Qt::PlainText ? original : statusHtml(original, links);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == parentWidget() && event->type() == QEvent::Resize)
            setGeometry(parentWidget()->rect());
        return QLabel::eventFilter(object, event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateText();
    }

    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            updateText();
    }

private:
    void updateText()
    {
        const auto shown = fontMetrics().elidedText(singleLine, Qt::ElideMiddle, contentsRect().width());
        if (textFormat() == Qt::PlainText) {
            setText(shown);
            return;
        }
        auto visibleLinks = links;
        if (!links.isEmpty() && shown != singleLine) {
            // Map the surviving prefix and suffix to the original link targets.
            int left = 0, right = shown.size();
            const int removed = singleLine.size() - shown.size();
            while (left < right && left < singleLine.size() && shown[left] == singleLine[left]) ++left;
            while (right > left && right + removed > left && shown[right - 1] == singleLine[right - 1 + removed]) --right;
            for (auto &link : visibleLinks) {
                if (link.start >= left) link.start = qMax(right, link.start - removed);
                if (link.end > left) link.end = link.end > right + removed ? link.end - removed : left;
            }
        }
        setText(statusHtml(shown, visibleLinks));
    }

    QString original;
    QString singleLine;
    QList<StatusLink> links;
};

CustomStatusBar::CustomStatusBar(QWidget *parent) : QWidget(parent)
{
    setObjectName("CustomStatusBar");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(3);

    summaryWidget = new QWidget(this);
    summaryWidget->setObjectName(QStringLiteral("statusSummary"));
    summaryWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    summaryBadgeLabel = new StatusBadge(tr("Ready"), summaryWidget);
    summaryBadgeLabel->setObjectName(QStringLiteral("statusBadge"));
    summaryBadgeLabel->setProperty("state", QStringLiteral("ready"));
    summaryBadgeLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    auto *messageArea = new QWidget(summaryWidget);
    messageArea->setObjectName("statusMessageArea");
    latestMessageLabel = new SummaryLabel(messageArea);
    latestMessageLabel->setTextFormat(Qt::RichText);
    latestMessageLabel->setIndent(0);
    latestMessageLabel->setObjectName(QStringLiteral("latestStatusMessage"));
    enablePathOpening(latestMessageLabel);

    auto *summaryLayout = new QHBoxLayout(summaryWidget);
    summaryLayout->setContentsMargins(9, 1, 5, 1);
    summaryLayout->setSpacing(3);
    const auto divider = [summaryLayout] {
        auto *line = new QFrame;
        line->setObjectName("statusDivider");
        line->setFixedWidth(1);
        summaryLayout->addWidget(line);
        return line;
    };
    const auto command = [this](const QString &name, const QString &text,
                                const QString &tip, const char *path) {
        auto *button = new QToolButton(summaryWidget);
        button->setObjectName(name);
        auto *action = new QAction(text, button);
        action->setToolTip(tip);
        WorkbenchIcons::line(action, path);
        button->setDefaultAction(action);
        return button;
    };
    detailsButton = command("statusDetailsButton", tr("Log"), tr("Show or hide the operation log"),
                            "M3 5h2M9 5h12M3 12h2M9 12h12M3 19h2M9 19h12");
    detailsButton->defaultAction()->setCheckable(true);
    summaryLayout->addWidget(summaryBadgeLabel);
    summaryLayout->addWidget(messageArea, 1);
    summaryLayout->addWidget(detailsButton);

    canvasDivider = divider();
    canvasZoom = new QToolButton(summaryWidget);
    canvasZoom->setObjectName("canvasZoom");
    canvasZoom->setToolTip(tr("Choose a layout zoom level or scroll over the canvas to zoom."));
    auto *scales = new QMenu(canvasZoom);
    for (qreal percent : {0.5, 1., 2., 5., 10., 25., 50., 75., 100., 150., 200., 400.}) {
        auto *scale = scales->addAction(QString::number(percent) + "%");
        scale->setData(percent / 100.0);
        connect(scale, &QAction::triggered, this, [this, percent] {
            emit canvasScaleRequested(percent / 100.0);
        });
    }
    canvasZoom->setMenu(scales);
    canvasZoom->setPopupMode(QToolButton::InstantPopup);
    fitCanvas = command("fitCanvas", tr("Fit"), tr("Center the entire layout and fit it in the canvas."),
                        "M3 9V3h6M15 3h6v6M21 15v6h-6M9 21H3v-6M8 9h8v6H8z");
    connect(fitCanvas, &QToolButton::clicked, this, &CustomStatusBar::fitRequested);
    summaryLayout->addWidget(canvasZoom);
    summaryLayout->addWidget(fitCanvas);
    setCanvasScale(1);
    showCanvasControls(false);

    divider();
    auto zoomButton = [&](QString text, QString tip, int step) {
        auto *button = new QToolButton(summaryWidget);
        button->setText(text);
        button->setToolTip(tip);
        if (step != 0) button->setAccessibleName(tip);
        connect(button, &QToolButton::clicked, this, [step] {
            UiScale::setPercent(step == 0 ? 100 : UiScale::percent() + step);
        });
        summaryLayout->addWidget(button);
        return button;
    };
    auto *minus = zoomButton(QStringLiteral("−"), tr("Zoom out the interface"), -10);
    auto *zoom = zoomButton({}, tr("Reset interface zoom to 100%"), 0);
    zoom->setObjectName("windowZoom");
    auto *plus = zoomButton(QStringLiteral("+"), tr("Zoom in the interface"), 10);
    const auto refreshZoom = [minus, zoom, plus] {
        zoom->setText(tr("UI %1%").arg(UiScale::percent()));
        minus->setEnabled(UiScale::percent() > 70);
        plus->setEnabled(UiScale::percent() < 150);
    };
    UiScale::onChanged(this, refreshZoom);
    UiScale::onLanguageChanged(this, refreshZoom);
    mainLayout->addWidget(summaryWidget);

    statusContent = new QWidget(this);
    statusLayout = new QVBoxLayout(statusContent);
    statusLayout->setContentsMargins(4, 4, 4, 6);
    statusLayout->setSpacing(2);
    statusLayout->setAlignment(Qt::AlignTop);

    scrollArea = new QScrollArea(this);
    scrollArea->setObjectName(QStringLiteral("statusLog"));
    scrollArea->setWidget(statusContent);
    scrollArea->setWidgetResizable(true);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setMaximumHeight(112);
    scrollArea->hide();
    mainLayout->addWidget(scrollArea);

    connect(detailsButton, &QToolButton::toggled, this, [this](bool visible) {
        if (visible) flushLog();
        scrollArea->setVisible(visible);
        detailsButton->defaultAction()->setText(visible ? tr("Hide Log") : tr("Log"));
        updateGeometry();
    });
}

void CustomStatusBar::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // Reserve space for the filename before decorating the commands.
    const bool narrow = width() < 600;
    const int side = qBound(12, fontMetrics().height() - 1, 20);
    for (auto *button : {detailsButton, fitCanvas}) {
        button->setToolButtonStyle(narrow ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon);
        button->setIconSize(QSize(side, side));
    }
}

void CustomStatusBar::setCanvasScale(qreal scale, qreal minimum)
{
    for (auto *action : canvasZoom->menu()->actions())
        action->setVisible(action->data().toDouble() >= minimum);
    const auto percent = QString::number(100 * scale, 'f', scale < 0.01 ? 2 : scale < 0.1 ? 1 : 0);
    canvasZoom->setText(tr("Canvas %1%").arg(percent));
}

void CustomStatusBar::showCanvasControls(bool show)
{
    canvasDivider->setVisible(show);
    canvasZoom->setVisible(show);
    fitCanvas->setVisible(show);
}

void CustomStatusBar::addMessage(const QString &message)
{
    appendMessage(message, Qt::RichText);
}

void CustomStatusBar::addPlacementMessage(const QString &message)
{
    appendMessage(message, Qt::PlainText);
}

void CustomStatusBar::appendMessage(const QString &message, Qt::TextFormat format)
{
    if (statusMessagesMuted) {
        return;
    }

    if (summaryBadgeLabel->property("state") == "error")
        setSummaryState(tr("Ready"), QStringLiteral("ready"));
    latestMessageLabel->setMessage(message, format);

    // Capture links and timestamps now. A hidden log needs no widget layout
    // or scroll events while the user places cells.
    const auto prefix = QTime::currentTime().toString(QStringLiteral("HH:mm:ss  "));
    const auto text = prefix + latestMessageLabel->logText();
    if (pendingLog.size() == maxLogEntries) pendingLog.removeFirst();
    pendingLog.append({text, format == Qt::PlainText ? text : prefix + latestMessageLabel->toolTip(), format});
    if (detailsButton->isChecked()) flushLog();
}

void CustomStatusBar::flushLog()
{
    if (pendingLog.isEmpty()) return;
    while (!pendingLog.isEmpty()) {
        const auto entry = pendingLog.takeFirst();
        QLabel *row;
        if (statusLayout->count() == maxLogEntries) {
            row = static_cast<QLabel *>(statusLayout->itemAt(0)->widget());
            statusLayout->removeWidget(row);
        } else {
            row = new QLabel(statusContent);
            row->setObjectName("statusMessage");
            row->setWordWrap(true);
            enablePathOpening(row);
            row->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        }
        row->setMinimumHeight(row->fontMetrics().lineSpacing() + 12);
        row->setTextFormat(entry.format);
        row->setText(entry.text);
        row->setToolTip(entry.toolTip);
        statusLayout->addWidget(row);
    }

    QTimer::singleShot(0, this, [this]() {
        scrollArea->verticalScrollBar()->setValue(scrollArea->verticalScrollBar()->maximum());
    });
}

void CustomStatusBar::setMessagesMuted(bool muted)
{
    statusMessagesMuted = muted;
}

bool CustomStatusBar::messagesMuted() const
{
    return statusMessagesMuted;
}

void CustomStatusBar::startOperation(const QString &title, const QString &detail)
{
    ensureOperationWidget();
    const auto titleMetrics = operationTitleLabel->fontMetrics();
    operationTitleLabel->setText(titleMetrics.elidedText(title, Qt::ElideRight, qMin(215, width() / 4)));
    operationTitleLabel->setToolTip(title);
    operationElapsed.restart();
    operationTimer->start(1000);
    updateOperation(detail);
}

void CustomStatusBar::updateOperation(const QString &detail, int value, int maximum)
{
    ensureOperationWidget();
    // The progress units come directly from the engine. Preparation,
    // compaction and mapping have no predictable number of iterations.
    const int total = qMax(0, maximum);
    operationProgressBar->setRange(0, total);
    operationCountLabel->setVisible(total > 0);
    if (total > 0) {
        const int completed = qBound(0, value, total);
        operationProgressBar->setValue(completed);
        operationCountLabel->setText(QStringLiteral("%1 / %2").arg(completed).arg(total));
    }
    setSummaryState(tr("Running"), QStringLiteral("running"));
    latestMessageLabel->setMessage(detail);
    showOperationWidget();
    refreshOperationElapsed();
}

void CustomStatusBar::finishOperation(const QString &message)
{
    endOperation(message, true);
}

void CustomStatusBar::failOperation(const QString &message)
{
    endOperation(message, false);
}

void CustomStatusBar::endOperation(const QString &message, bool success)
{
    if (operationWidget) {
        operationTimer->stop();
        operationWidget->hide();
        updateGeometry();
    }
    addMessage(message);
    setSummaryState(success ? tr("Done") : tr("Failed"),
                    success ? QStringLiteral("success") : QStringLiteral("error"));
}

void CustomStatusBar::ensureOperationWidget()
{
    if (operationWidget != nullptr) {
        return;
    }

    operationWidget = new QWidget(this);
    operationWidget->setObjectName("operationStatus");
    operationWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    operationTitleLabel = new QLabel(operationWidget);
    operationTitleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    operationTitleLabel->setMinimumWidth(92);
    operationTitleLabel->setMaximumWidth(220);
    operationTitleLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);

    operationDetailLabel = new QLabel(operationWidget);
    operationDetailLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    operationCountLabel = new QLabel(operationWidget);
    operationCountLabel->setObjectName("operationCount");
    operationProgressBar = new QProgressBar(operationWidget);
    operationProgressBar->setObjectName("operationProgress");
    operationProgressBar->setTextVisible(false);
    operationProgressBar->setMinimumWidth(120);
    const int scale = UiScale::workspacePercent(window()->size());
    for (auto *label : {operationTitleLabel, operationCountLabel, operationDetailLabel})
        label->setFont(UiScale::statusFont(scale));
    operationProgressBar->setFixedHeight(UiScale::px(10, scale));

    auto *operationLayout = new QHBoxLayout(operationWidget);
    operationLayout->setContentsMargins(10, 0, 10, 5);
    operationLayout->setSpacing(12);
    operationLayout->addWidget(operationTitleLabel);
    operationLayout->addWidget(operationProgressBar, 1);
    operationLayout->addWidget(operationCountLabel);
    operationLayout->addWidget(operationDetailLabel);

    operationTimer = new QTimer(this);
    connect(operationTimer, &QTimer::timeout, this, &CustomStatusBar::refreshOperationElapsed);

    mainLayout->insertWidget(1, operationWidget);
    operationWidget->hide();
}

void CustomStatusBar::showOperationWidget()
{
    if (operationWidget == nullptr) {
        return;
    }
    operationWidget->show();
    operationWidget->raise();
}

void CustomStatusBar::refreshOperationElapsed()
{
    if (operationDetailLabel == nullptr) {
        return;
    }

    const qint64 elapsedSeconds = operationElapsed.isValid() ? operationElapsed.elapsed() / 1000 : 0;
    operationDetailLabel->setText(tr("Elapsed %1s").arg(elapsedSeconds));
}

void CustomStatusBar::setSummaryState(const QString &label, const QString &state)
{
    if (!summaryBadgeLabel || summaryBadgeLabel->property("state").toString() == state) {
        return;
    }
    summaryBadgeLabel->setText(label);
    summaryBadgeLabel->setProperty("state", state);
    const auto badgeFont = summaryBadgeLabel->font();
    summaryBadgeLabel->style()->unpolish(summaryBadgeLabel);
    summaryBadgeLabel->style()->polish(summaryBadgeLabel);
    summaryBadgeLabel->setFont(badgeFont);
    summaryBadgeLabel->update();
}
