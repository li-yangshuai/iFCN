#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/widgets/LayoutDialog.h"
#include "ui/widgets/LibraryPage.h"
#include "layout/FixedClock.h"
#include "layout/LayoutPaths.h"
#include "ui/widgets/CircuitSchematicView.h"
#include "ui/widgets/LayeredStructure3DView.h"
#include <layout/algorithms/phase_codec.h>
#include <QAbstractButton>
#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QSpinBox>
#include <QInputDialog>
#include <QLabel>
#include <QCursor>
#include <QDir>
#include <QGraphicsRectItem>
#include <QGraphicsSimpleTextItem>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QDialog>
#include <QFile>
#include "ui/UiScale.h"
#include "ui/widgets/VerilogSourceEditor.h"
#include <QSettings>
#include <QStyle>
#include <QStatusBar>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QMessageBox>
#include <QMenu>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidgetItem>
#include <QTextCursor>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QSvgGenerator>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <map>
#include <utility>

void MainWindow::resizePhaseTable()
{
    // A tile contains one packed byte per row, followed by the decoded rows.
    // Stretch into spare space, but scroll before any matrix has to wrap.
    const int scale = UiScale::workspacePercent(phaseCodecTable->window()->size());
    const auto metrics = phaseCodecTable->fontMetrics();
    const QString code = QStringLiteral("0x") + QString(phaseCodecBlockSize * 2, QLatin1Char('8'));
    const int height = metrics.height() + metrics.lineSpacing() * phaseCodecBlockSize;
    phaseCodecTable->horizontalHeader()->setMinimumSectionSize(metrics.horizontalAdvance(code) + UiScale::px(12, scale));
    phaseCodecTable->verticalHeader()->setMinimumSectionSize(height + UiScale::px(10, scale));
}

namespace {
QCursor placementCursor(qreal pixelRatio)
{
    // A native cursor tracks the pointer without repainting the canvas.
    // Leave the middle open so the newly placed cell remains visible.
    constexpr int radius = 12;
    const int size = qRound((2 * radius + 1) * pixelRatio);
    QPixmap image(size, size);
    image.setDevicePixelRatio(pixelRatio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    for (const QRect &tick : {QRect(1, 12, 5, 1), QRect(19, 12, 5, 1),
                              QRect(12, 1, 1, 5), QRect(12, 19, 1, 5)}) {
        painter.fillRect(tick.adjusted(-1, -1, 1, 1), Qt::white);
        painter.fillRect(tick, QColor(26, 39, 54));
    }
    painter.end();
    return QCursor(image, radius, radius);
}

class LayoutInfoTable final : public QTableWidget
{
public:
    using QTableWidget::QTableWidget;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTableWidget::resizeEvent(event);
        // Leave the larger share for values, even in a narrow floating panel.
        const int labelWidth = qMin(viewport()->width() * 42 / 100, fontMetrics().averageCharWidth() * 22);
        if (columnWidth(0) != labelWidth) setColumnWidth(0, labelWidth);
    }
};

class LayoutInfoDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        // Match the header inset for both painting and word-wrap measurements.
        if (const auto *view = option->widget) {
            const int margin = view->style()->pixelMetric(QStyle::PM_FocusFrameHMargin) + 1;
            const int inset = qMax(0, UiScale::px(8) - margin);
            option->rect.adjust(inset, 0, -inset, 0);
        }
        if (index.column() != 1) return;
        const auto fileName = index.data(Qt::UserRole).toString();
        if (!fileName.isEmpty()) {
            option->text = fileName;
            option->features.setFlag(QStyleOptionViewItem::WrapText, false);
            option->textElideMode = Qt::ElideMiddle;
        } else {
            static const QRegularExpression breaks(QStringLiteral("(?<=_)|(?<=[a-z0-9])(?=[A-Z])"));
            option->text.replace(breaks, QChar(0x200b));
        }
    }
};

QToolButton *createDockToolButton(QWidget *parent,
                                  const QString &text,
                                  const QString &toolTip)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(toolTip);
    if (text.size() == 1) button->setAccessibleName(toolTip);
    button->setAutoRaise(true);
    return button;
}

class PanelTitle final : public QLabel
{
public:
    explicit PanelTitle(QDockWidget *dock)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setTextFormat(Qt::PlainText);
        const auto refresh = [this](const QString &title) {
            setToolTip(title);
            updateTitle();
        };
        setAttribute(Qt::WA_TransparentForMouseEvents);
        refresh(dock->windowTitle());
        connect(dock, &QWidget::windowTitleChanged, this, refresh);
    }
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateTitle();
    }
    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange) updateTitle();
    }
private:
    void updateTitle()
    {
        QString title = toolTip();
        const auto fits = [this](const QString &text) {
            return fontMetrics().horizontalAdvance(text) <= contentsRect().width();
        };
        if (!fits(title)) title = title.section(" - ", 0, 0);
        if (!fits(title)) {
            if (title == tr("Circuit Structure")) title = tr("Circuit");
            if (title == tr("Verilog Source")) title = QStringLiteral("Verilog");
        }
        setText(fontMetrics().elidedText(title, Qt::ElideRight, contentsRect().width()));
    }
};

class PanelHeader final : public QWidget
{
public:
    PanelHeader(QDockWidget *dock, QWidget *extra, QToolButton *restore, QToolButton *detach, QToolButton *close)
        : extra(extra), restore(restore), detach(detach), closeButton(close)
    {
        setObjectName("panelTitle");
        bar = new QGridLayout(this);
        UiScale::onChanged(this, [this] {
            bar->setContentsMargins(UiScale::px(8), 2, 2, 2);
            const int side = qBound(14, UiScale::px(15), 22);
            for (auto *button : {this->restore, this->detach, closeButton})
                button->setIconSize(QSize(side, side));
        });
        bar->setSpacing(1);
        bar->addWidget(new PanelTitle(dock), 0, 0);
        bar->setColumnStretch(0, 1);
        if (extra) bar->addWidget(extra, 0, 1);
        bar->addWidget(restore, 0, 2);
        bar->addWidget(detach, 0, 3);
        bar->addWidget(close, 0, 4);
    }
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (!extra) return;
        // Keep a readable title on short rows, including detached windows.
        const int controls = extra->sizeHint().width() + closeButton->sizeHint().width()
                             + (restore->isHidden() ? detach : restore)->sizeHint().width();
        const bool wrap = width() - controls < fontMetrics().averageCharWidth() * 12 + 16;
        if (wrap == stacked) return;
        stacked = wrap;
        bar->removeWidget(extra);
        if (stacked) bar->addWidget(extra, 1, 0, 1, 5);
        else bar->addWidget(extra, 0, 1);
    }
private:
    QGridLayout *bar;
    QWidget *extra;
    QToolButton *restore, *detach, *closeButton;
    bool stacked = false;
};

// Keep title and actions together when a panel moves to a floating window.
void panelHeader(QDockWidget *dock, QHBoxLayout *row, QToolButton *close,
                 QToolButton *restore, QToolButton *detach, QWidget *extra = nullptr)
{
    auto *empty = new QWidget(dock);
    empty->setFixedHeight(0);
    dock->setTitleBarWidget(empty);
    restore->setObjectName("restorePanel");
    restore->setText(QObject::tr("Dock"));
    detach->setObjectName("floatPanel");
    close->setObjectName("closePanel");
    const auto setIcon = [](QToolButton *button, const char *path) {
        auto *action = new QAction(button->text(), button);
        action->setToolTip(button->toolTip());
        WorkbenchIcons::line(action, path);
        button->setDefaultAction(action);
    };
    setIcon(restore, "M5 8V5h14v14h-3M3 11h10v10H3z");
    setIcon(detach, "M10 4H4v16h16v-6M13 3h8v8M21 3L10 14");
    setIcon(close, "M5 5l14 14M5 19L19 5");
    row->addWidget(new PanelHeader(dock, extra, restore, detach, close));
    restore->hide();
}

void setDetached(QWidget *content, bool detached)
{
    content->findChild<QToolButton *>("restorePanel")->setVisible(detached);
    content->findChild<QToolButton *>("floatPanel")->setVisible(!detached);
}

// All palettes stay within reach even when the active page needs to scroll.
class LibraryTabs final : public QTabWidget
{
public:
    explicit LibraryTabs(QWidget *parent) : QTabWidget(parent)
    {
        setObjectName("library");
        setDocumentMode(true);
        setUsesScrollButtons(false);
        setElideMode(Qt::ElideRight);
        tabBar()->setExpanding(true);
        tabBar()->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == tabBar() && count() == 3 &&
            (event->type() == QEvent::Resize || event->type() == QEvent::FontChange)) {
            const auto metrics = tabBar()->fontMetrics();
            const auto maxText = qMax(metrics.horizontalAdvance(tr("Cell Library")),
                                      metrics.horizontalAdvance(tr("Clocking")));
            const bool compact = tabBar()->width() / 3 < maxText + 6;
            setTabText(0, compact ? tr("Cells") : tr("Cell Library"));
            setTabText(2, compact ? tr("Clocks") : tr("Clocking"));
        }
        return QTabWidget::eventFilter(object, event);
    }
};
} // namespace

void MainWindow::createViewAndScene()
{
    // layout
    centralWidget = new QWidget(this);  
    verticalLayout = new QVBoxLayout(centralWidget);
    splitter = new QSplitter(centralWidget);
    splitter->setOrientation(Qt::Horizontal);
    toolBox = new LibraryTabs(splitter);

    splitter->setOpaqueResize(true);
    splitter->setChildrenCollapsible(false);

    scene = new QCADScene(this); 
    scene->setSceneRect(QRectF(0,0,SCENE_WIDTH, SCENE_HEIGHT));
    view = new QCADView(this);
    view->setScene(scene);
    connect(view, &QCADView::layoutRequested, this, &MainWindow::configureLayout);
    connect(view, &QCADView::openRequested, this, &MainWindow::slotOpen);
    view->setMinimumSize(80, 80);
    view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    splitter->addWidget(toolBox);
    splitter->addWidget(view);
    verticalLayout->setContentsMargins(0, 0, 0, 0);
    verticalLayout->setSpacing(0);
    verticalLayout->addWidget(splitter, 1);
    this->setCentralWidget(centralWidget);
    createVerilogSourceDock();
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 1);
    splitter->setSizes({UiScale::px(146, qMin(110, UiScale::percent())), 335, 565});
    createCircuitSchematicDock();
    createPhaseCodecDock();
    createLayoutInfoDock();
    createStructure3DDock();
    view->centerOn(scene->sceneRect().center());

    customStatusBar = new CustomStatusBar(this);
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addPermanentWidget(customStatusBar, 1);

}

namespace {
QString phaseBlockTip(unsigned int x, unsigned int y, int blockSize)
{
    return MainWindow::tr("Tile (%1, %2), %3x%3").arg(x).arg(y).arg(blockSize);
}

QString phaseBlockSummary(int blockSize, int count, QSize repeatGrid)
{
    if (repeatGrid.isValid())
        return MainWindow::tr("%1-phase · One %1×%1 pattern repeats across %2×%3 clock zones.")
            .arg(blockSize).arg(repeatGrid.width()).arg(repeatGrid.height());
    return MainWindow::tr("%1-phase · %2×%2 blocks · %3 total. Click a block to highlight it on the layout.")
        .arg(blockSize).arg(blockSize).arg(count);
}
}

QWidget* MainWindow::createPhaseCodecPanel()
{
    QWidget *panel = new QWidget;

    panel->setObjectName(QStringLiteral("phaseCodecPanel"));

    QVBoxLayout *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto *toolbarLayout = new QVBoxLayout;
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(2);

    auto *closeButton = createDockToolButton(panel,
                                             QStringLiteral("×"),
                                             tr("Close Phase Codes"));

    auto *dockButton = createDockToolButton(panel,
                                            QStringLiteral("↙"),
                                            tr("Dock Phase Codes back into the main window"));

    auto *floatButton = createDockToolButton(panel,
                                             QStringLiteral("↗"),
                                             tr("Float Phase Codes as a standalone window"));

    encodeClockPhasesAction = new QAction(tr("Encode Clock Phases"), this);
    encodeClockPhasesAction->setObjectName(QStringLiteral("encodeClockPhases"));
    encodeClockPhasesAction->setToolTip(tr("Preview hexadecimal codes and 3×3 or 4×4 phase matrices. Repeating patterns are shown once. Click a block to highlight it."));
    connect(encodeClockPhasesAction, &QAction::triggered, this, &MainWindow::slotEncodeClockRegions);
    auto *phaseCodecEncodeButton = new QToolButton(panel);
    phaseCodecEncodeButton->setDefaultAction(encodeClockPhasesAction);
    phaseCodecEncodeButton->setAutoRaise(true);
    phaseCodecEncodeButton->setText(tr("Encode Phases"));
    phaseCodecEncodeButton->setObjectName(QStringLiteral("phaseCodecEncodeButton"));

    phaseCodecCancelButton = createDockToolButton(panel,
                                                  tr("Clear"),
                                                  tr("Clear the preview and highlights. Keep all clock zones."));
    phaseCodecCancelButton->setObjectName(QStringLiteral("phaseCodecCancelButton"));

    phaseCodecShowAllButton = createDockToolButton(panel,
                                                   tr("Show All"),
                                                   tr("Highlight all encoded blocks on the layout"));
    phaseCodecShowAllButton->setObjectName(QStringLiteral("phaseCodecShowAllButton"));
    phaseCodecShowAllButton->setCheckable(true);

    phaseCodec3DButton = createDockToolButton(panel,
                                              tr("3D View"),
                                              tr("View clock zones and cell layers in 3D"));
    phaseCodec3DButton->setObjectName(QStringLiteral("phaseCodec3DButton"));

    phaseCodecModeComboBox = new QComboBox(panel);
    phaseCodecModeComboBox->setToolTip(tr("Detect the clock phase count or choose a 3×3 or 4×4 encoding block"));
    phaseCodecModeComboBox->addItem(tr("Auto phase"), 0);
    phaseCodecModeComboBox->addItem(tr("4-phase / 4x4"), 4);
    phaseCodecModeComboBox->addItem(tr("3-phase / 3x3"), 3);

    auto *phaseNavigationLayout = new QHBoxLayout;
    phaseNavigationLayout->setContentsMargins(0, 0, 0, 0);
    phaseNavigationLayout->setSpacing(2);
    panelHeader(phaseCodecDock, phaseNavigationLayout, closeButton, dockButton, floatButton, phaseCodecModeComboBox);

    auto *phaseActionsLayout = new QHBoxLayout;
    phaseActionsLayout->setContentsMargins(0, 0, 0, 0);
    phaseActionsLayout->setSpacing(2);
    phaseActionsLayout->addWidget(phaseCodecEncodeButton);
    phaseActionsLayout->addWidget(phaseCodecCancelButton);
    phaseActionsLayout->addWidget(phaseCodecShowAllButton);
    phaseActionsLayout->addWidget(phaseCodec3DButton);
    phaseActionsLayout->addStretch(1);
    toolbarLayout->addLayout(phaseNavigationLayout);
    toolbarLayout->addLayout(phaseActionsLayout);

    phaseCodecTable = new QTableWidget(panel);
    phaseCodecTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    phaseCodecTable->setSelectionMode(QAbstractItemView::SingleSelection);
    phaseCodecTable->setSelectionBehavior(QAbstractItemView::SelectItems);
    phaseCodecTable->setFocusPolicy(Qt::NoFocus);
    phaseCodecTable->setShowGrid(false);
    phaseCodecTable->setWordWrap(true);
    phaseCodecTable->setAlternatingRowColors(true);
    phaseCodecTable->setCornerButtonEnabled(false);
    phaseCodecTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    phaseCodecTable->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    phaseCodecTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    phaseCodecTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    phaseCodecStatusLabel = new QLabel(tr("Encode clock phases to preview hex codes and phase matrices."), panel);
    phaseCodecStatusLabel->setObjectName(QStringLiteral("phaseCodecStatusLabel"));
    phaseCodecStatusLabel->setWordWrap(true);
    UiScale::onLanguageChanged(panel, [this, phaseCodecEncodeButton] {
        phaseCodecEncodeButton->setText(tr("Encode Phases"));
        // Keep the current table selection and canvas highlights intact.
        if (phaseCodecTiles.isEmpty()) return;
        phaseCodecStatusLabel->setText(phaseBlockSummary(phaseCodecBlockSize, phaseCodecTiles.size(), phaseCodecRepeatGrid));
        for (const auto &tile : qAsConst(phaseCodecTiles)) {
            if (auto *item = phaseCodecTable->item(tile.tileY, tile.tileX))
                item->setToolTip(phaseBlockTip(tile.tileX, tile.tileY, phaseCodecBlockSize));
        }
    });

    layout->addLayout(toolbarLayout);
    layout->addWidget(phaseCodecTable, 1);
    layout->addWidget(phaseCodecStatusLabel);

    connect(closeButton, &QToolButton::clicked, this, [this]() {
        closeDockContent(phaseCodecDock, &phaseCodecFloatWindow);
    });
    connect(dockButton, &QToolButton::clicked, this, [this]() {
        restoreDockContent(phaseCodecDock, &phaseCodecFloatWindow);
    });
    connect(floatButton, &QToolButton::clicked, this, [this]() {
        floatDockContent(phaseCodecDock,
                         &phaseCodecFloatWindow,
                         tr("Phase Codes"),
                         QSize(720, 560));
    });
    connect(phaseCodecCancelButton, &QToolButton::clicked,
            this, &MainWindow::slotCancelPhaseCodecEncoding);
    connect(phaseCodecModeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::slotPhaseCodecModeChanged);
    connect(phaseCodecShowAllButton, &QToolButton::toggled, this, [this](bool checked) {
        if (checked) {
            if (!phaseCodecPreviewActive) {
                phaseCodecPreviewActive = true;
                updatePhaseCodecPreview();
                return;
            }
            highlightAllPhaseCodecTiles();
        } else {
            clearPhaseCodecHighlight();
        }
    });
    connect(phaseCodec3DButton, &QToolButton::clicked,
            this, &MainWindow::showStructure3DView);
    connect(phaseCodecTable, &QTableWidget::cellClicked,
            this, &MainWindow::slotPhaseCodecTileActivated);


    return panel;
}

void MainWindow::floatDockContent(QDockWidget *dock,
                                  QDialog **floatWindowPtr,
                                  const QString &title,
                                  const QSize &size)
{
    if (dock == nullptr || floatWindowPtr == nullptr) {
        return;
    }

    if (*floatWindowPtr != nullptr) {
        (*floatWindowPtr)->show();
        (*floatWindowPtr)->raise();
        (*floatWindowPtr)->activateWindow();
        return;
    }

    QWidget *content = dock->widget();
    if (content == nullptr) {
        return;
    }

    content->setParent(nullptr);
    dock->setWidget(nullptr);
    dock->hide();

    auto *dialog = new QDialog(this);
    *floatWindowPtr = dialog;
    // A detached panel is a separate window. Keep it with the FCN tab
    // that owns its data, including when switching to the home page.
    if (auto *pages = qobject_cast<QStackedWidget *>(parentWidget())) {
        connect(pages, &QStackedWidget::currentChanged, dialog, [this, pages, dialog, floatWindowPtr] {
            if (*floatWindowPtr == dialog)
                dialog->setVisible(pages->currentWidget() == this);
        });
    }
    dialog->setAttribute(Qt::WA_DeleteOnClose, false);
    dialog->setWindowTitle(title);
    dialog->setWindowFlags(Qt::Window |
                           Qt::WindowTitleHint |
                           Qt::WindowSystemMenuHint |
                           Qt::WindowMinMaxButtonsHint |
                           Qt::WindowCloseButtonHint);

    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(content);

    connect(dialog, &QDialog::finished, this, [this, dock, floatWindowPtr, dialog](int) {
        if (dialog->property("maximizedFromDock").toBool())
            restoreDockContent(dock, floatWindowPtr);
        else
            closeDockContent(dock, floatWindowPtr);
    });

    setDetached(content, true);
    dialog->resize(UiScale::windowSize(this, size));
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void MainWindow::restoreDockContent(QDockWidget *dock, QDialog **floatWindowPtr)
{
    if (dock == nullptr || floatWindowPtr == nullptr) {
        return;
    }

    QDialog *dialog = *floatWindowPtr;
    if (dialog != nullptr) {
        QWidget *content = nullptr;
        if (dialog->layout() != nullptr && dialog->layout()->count() > 0) {
            content = dialog->layout()->itemAt(0)->widget();
        }

        if (content != nullptr) {
            dialog->layout()->removeWidget(content);
            content->setParent(nullptr);
            dock->setWidget(content);
            setDetached(content, false);
        }

        *floatWindowPtr = nullptr;
        dialog->hide();
        dialog->deleteLater();
    }

    dock->show();
    dock->raise();
}

void MainWindow::closeDockContent(QDockWidget *dock, QDialog **floatWindowPtr)
{
    if (dock == nullptr || floatWindowPtr == nullptr) {
        return;
    }

    QDialog *dialog = *floatWindowPtr;
    if (dialog != nullptr) {
        QWidget *content = nullptr;
        if (dialog->layout() != nullptr && dialog->layout()->count() > 0) {
            content = dialog->layout()->itemAt(0)->widget();
        }

        if (content != nullptr) {
            dialog->layout()->removeWidget(content);
            content->setParent(nullptr);
            dock->setWidget(content);
            setDetached(content, false);
        }

        *floatWindowPtr = nullptr;
        dialog->hide();
        dialog->deleteLater();
    }

    dock->hide();
    dock->setProperty("autoFolded", false);
    // The panel's title-bar close button has the same effect as Appearance.
    if (auto *action = dock->property("panelAction").value<QAction *>()) {
        const auto key = "panels/" + action->data().toString();
        if (UiScale::settings().value(key, action->property("defaultVisible")).toBool()) {
            {
                QSignalBlocker blocker(action);
                action->setChecked(true);
            }
            action->trigger();
        }
    }
}

QWidget* MainWindow::createLayoutInfoPanel()
{
    QWidget *panel = new QWidget;

    panel->setObjectName(QStringLiteral("layoutInfoPanel"));

    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *toolbarLayout = new QHBoxLayout;
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(2);

    auto *closeButton = createDockToolButton(panel,
                                             QStringLiteral("×"),
                                             tr("Close Layout Info"));
    auto *dockButton = createDockToolButton(panel,
                                            QStringLiteral("↙"),
                                            tr("Dock Layout Info back into the main window"));
    auto *floatButton = createDockToolButton(panel,
                                             QStringLiteral("↗"),
                                             tr("Float Layout Info as a standalone window"));

    panelHeader(layoutInfoDock, toolbarLayout, closeButton, dockButton, floatButton);

    layoutInfoTable = new LayoutInfoTable(panel);
    layoutInfoTable->setColumnCount(2);
    layoutInfoTable->setItemDelegate(new LayoutInfoDelegate(layoutInfoTable));
    layoutInfoTable->setHorizontalHeaderLabels(QStringList() << tr("Metric") << tr("Value"));
    layoutInfoTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layoutInfoTable->horizontalHeader()->setSectionsClickable(false);
    layoutInfoTable->verticalHeader()->hide();
    layoutInfoTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layoutInfoTable->setSelectionMode(QAbstractItemView::NoSelection);
    layoutInfoTable->setFocusPolicy(Qt::NoFocus);
    layoutInfoTable->setShowGrid(false);
    layoutInfoTable->setWordWrap(true);
    layoutInfoTable->setAlternatingRowColors(true);
    layoutInfoTable->setCornerButtonEnabled(false);
    layoutInfoTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    layoutInfoTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    layoutInfoTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    layoutInfoTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layoutInfoTable->setMinimumHeight(45);

    layout->addLayout(toolbarLayout);
    // Keep the optional search with the results, out of the main toolbar.
    auto *choices = new QWidget(panel);
    choices->setObjectName("waveChoices");
    auto *choiceLayout = new QGridLayout(choices);
    choiceLayout->setContentsMargins(6, 4, 6, 4);
    choiceLayout->setSpacing(4);
    auto *goal = new QComboBox(choices);
    goal->setObjectName("waveGoal");
    goal->setAccessibleName(tr("Optimization goal"));
    goal->addItem(tr("Initial layout"), "initial");
    goal->addItem(tr("Crossings first"), "cross");
    goal->addItem(tr("Area first"), "area");
    goal->addItem(tr("Balanced"), "balance");
    goal->addItem(tr("High Quality (SA)"), "sa");
    goal->setToolTip(tr("Choose a search or reopen a saved layout. High Quality runs three-stage simulated annealing on the CPU."));
    auto *saHint = new QLabel(tr("Three-stage SA optimizes area, crossings and wire length on the CPU. This can take several minutes."), choices);
    saHint->setWordWrap(true);
    saHint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    saHint->hide();
    auto *device = new QComboBox(choices);
    device->setObjectName("waveDevice");
    device->setAccessibleName(tr("Candidate evaluation"));
    device->addItem(tr("Auto"), "auto");
    device->addItem("CPU", "cpu");
    device->addItem("GPU", "gpu");
    device->setToolTip(tr("Auto can use the CPU. GPU requires a working CUDA backend. Validation and cell mapping use the CPU."));
    auto *deviceLabel = new QLabel(device->accessibleName(), choices);
    deviceLabel->setBuddy(device);
    deviceLabel->setToolTip(device->toolTip());
    auto *apply = new QPushButton(choices);
    apply->setObjectName("applyWaveGoal");
    auto *summary = new QLabel(choices);
    summary->setObjectName("waveComparison");
    summary->setWordWrap(true);
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *slack = new QSpinBox(choices);
    slack->setObjectName("waveAreaSlack");
    slack->setRange(0, 100);
    slack->setSuffix("%");
    slack->setAccessibleName(tr("Maximum area increase"));
    slack->setToolTip(tr("0% keeps the CPU Area first limit. Allow more tiles to search for fewer crossings."));
    auto *limit = new QLabel(choices);
    limit->setObjectName("waveAreaLimit");
    limit->setBuddy(slack);
    limit->setWordWrap(true);
    limit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    limit->setToolTip(slack->toolTip());
    choiceLayout->addWidget(goal, 0, 0);
    choiceLayout->addWidget(apply, 0, 1);
    choiceLayout->addWidget(deviceLabel, 1, 0);
    choiceLayout->addWidget(device, 1, 1);
    choiceLayout->addWidget(saHint, 1, 0, 1, 2);
    choiceLayout->addWidget(limit, 2, 0);
    choiceLayout->addWidget(slack, 2, 1);
    choiceLayout->addWidget(summary, 3, 0, 1, 2);
    choiceLayout->setColumnStretch(0, 1);
    layout->addWidget(choices);
    choices->hide();
    const auto updateAction = [this, goal, apply, slack, limit, device, deviceLabel, saHint] {
        const auto selected = goal->currentData().toString();
        const auto backend = device->currentData().toString();
        const bool initial = selected == "initial";
        const bool selectable = VerilogHandler::waveDeviceSelectable(selected);
        device->setVisible(selectable);
        deviceLabel->setVisible(selectable);
        const bool balanced = selected == "balance";
        slack->setVisible(balanced);
        limit->setVisible(balanced);
        const int pct = balanced ? slack->value() : 0;
        if (balanced) {
            const int reference = verilogHandler->waveReferenceArea();
            limit->setText(reference ? tr("CPU area limit · %1 tiles").arg(qint64(reference) * (100 + pct) / 100)
                                     : tr("Increase over CPU Area first"));
        }
        const bool current = selected == verilogHandler->waveGoal()
                          && (!selectable || backend == verilogHandler->waveDevice())
                          && (!balanced || pct == verilogHandler->waveAreaSlack());
        const bool saved = !current && verilogHandler->hasWaveLayout(selected, pct, backend);
        saHint->setVisible(selected == "sa" && !current && !saved);
        apply->setEnabled(!current);
        apply->setText(current ? tr("Current") : saved ? tr("Show") :
                       initial ? tr("Rebuild") : tr("Optimize"));
    };
    connect(slack, QOverload<int>::of(&QSpinBox::valueChanged), choices, updateAction);
    connect(goal, QOverload<int>::of(&QComboBox::currentIndexChanged), choices, updateAction);
    connect(device, QOverload<int>::of(&QComboBox::currentIndexChanged), choices, updateAction);
    connect(apply, &QPushButton::clicked, choices, [this, goal, slack, device] {
        const auto selected = goal->currentData().toString();
        verilogHandler->selectWaveGoal(selected, selected == "balance" ? slack->value() : 0,
                                       device->currentData().toString());
    });
    // Keep the same controls available with Layout Info folded.
    auto *waveMenu = new QMenu(tr("Optimization goal"), choices);
    waveMenu->setObjectName("waveMenu");
    auto *budgets = new QMenu(waveMenu);
    budgets->setObjectName("waveBudgetMenu");
    for (int i = 0; i < goal->count(); ++i) {
        auto *action = waveMenu->addAction(goal->itemText(i));
        action->setData(goal->itemData(i));
        action->setCheckable(true);
        if (action->data() == "balance") {
            action->setMenu(budgets);
            continue;
        }
        connect(action, &QAction::triggered, choices, [this, action, device] {
            action->setChecked(false);
            verilogHandler->selectWaveGoal(action->data().toString(), 0, device->currentData().toString());
        });
    }
    for (int pct : {0, 1, 2, 5, 10, 20}) {
        auto *action = budgets->addAction(pct == 0 ? tr("Keep CPU Area first limit") : QStringLiteral("+%1%").arg(pct));
        action->setCheckable(true);
        action->setData(pct);
        connect(action, &QAction::triggered, choices, [this, action, pct, device] {
            action->setChecked(false);
            verilogHandler->selectWaveGoal("balance", pct, device->currentData().toString());
        });
    }
    auto *custom = budgets->addAction(tr("Custom increase…"));
    connect(custom, &QAction::triggered, choices, [this, slack, device] {
        bool ok = false;
        const int pct = QInputDialog::getInt(this, tr("Balanced"), tr("Maximum increase over CPU Area first (%)"),
                                             slack->value(), 0, 100, 1, &ok);
        if (ok) verilogHandler->selectWaveGoal("balance", pct, device->currentData().toString());
    });
    waveMenu->addSeparator();
    auto *devices = waveMenu->addMenu(tr("Candidate evaluation"));
    devices->setObjectName("waveDeviceMenu");
    auto *deviceGroup = new QActionGroup(devices);
    for (int i = 0; i < device->count(); ++i) {
        auto *action = devices->addAction(device->itemText(i));
        action->setCheckable(true);
        action->setData(device->itemData(i));
        deviceGroup->addAction(action);
        connect(action, &QAction::triggered, choices, [device, i] { device->setCurrentIndex(i); });
    }
    const auto updateMenu = [this, waveMenu, budgets, deviceGroup, device] {
        if (verilogHandler->waveGoal().isEmpty()) {
            placeRouteMenu->removeAction(waveMenu->menuAction());
            return;
        }
        if (!placeRouteMenu->actions().contains(waveMenu->menuAction()))
            placeRouteMenu->insertMenu(placeRouteMenu->actions().first(), waveMenu);
        const bool sameDevice = verilogHandler->waveDevice() == device->currentData().toString();
        if (auto *selected = deviceGroup->actions().value(device->currentIndex()))
            selected->setChecked(true);
        for (auto *action : waveMenu->actions()) {
            if (!action->isCheckable()) continue;
            const auto mode = action->data().toString();
            const bool current = mode == verilogHandler->waveGoal()
                              && (!VerilogHandler::waveDeviceSelectable(mode) || sameDevice);
            action->setChecked(current);
            action->setEnabled(!current || action->menu());
        }
        for (auto *action : budgets->actions()) {
            if (!action->isCheckable()) continue;
            const bool current = sameDevice && verilogHandler->waveGoal() == "balance"
                              && action->data().toInt() == verilogHandler->waveAreaSlack();
            action->setChecked(current);
            action->setEnabled(!current);
        }
    };
    connect(device, QOverload<int>::of(&QComboBox::currentIndexChanged), choices, updateMenu);
    const auto updateComparison = [this, goal, summary] {
        const auto current = verilogHandler->waveGoal();
        if (current.isEmpty()) return;
        const auto name = goal->itemText(goal->findData(current));
        summary->setText(verilogHandler->waveComparison());
        auto tip = current == "initial" ? name : tr("Initial layout → %1").arg(name);
        const auto note = verilogHandler->waveDeviceNote();
        if (!note.isEmpty()) tip += QLatin1Char('\n') + note;
        summary->setToolTip(tip);
    };
    UiScale::onLanguageChanged(choices, updateComparison);
    UiScale::onLanguageChanged(choices, updateAction);
    connect(verilogHandler, &VerilogHandler::waveChoicesChanged, choices,
            [this, goal, choices, slack, device, updateComparison, updateAction, updateMenu] {
        const auto current = verilogHandler->waveGoal();
        choices->setVisible(!current.isEmpty());
        if (!current.isEmpty()) device->setCurrentIndex(device->findData(verilogHandler->waveDevice()));
        updateMenu();
        if (current.isEmpty()) return;
        slack->setValue(verilogHandler->waveAreaSlack());
        goal->setCurrentIndex(goal->findData(current));
        updateAction();
        updateComparison();
    });
    connect(verilogHandler, &VerilogHandler::operationStarted, choices, [choices] { choices->setEnabled(false); });
    connect(verilogHandler, &VerilogHandler::operationFinished, choices, [choices] { choices->setEnabled(true); });
    connect(verilogHandler, &VerilogHandler::operationFailed, choices, [choices, updateAction] {
        choices->setEnabled(true);
        updateAction();
    });
    layout->addWidget(layoutInfoTable, 1);

    connect(closeButton, &QToolButton::clicked, this, [this]() {
        closeDockContent(layoutInfoDock, &layoutInfoFloatWindow);
    });
    connect(dockButton, &QToolButton::clicked, this, [this]() {
        restoreDockContent(layoutInfoDock, &layoutInfoFloatWindow);
    });
    connect(floatButton, &QToolButton::clicked, this, [this]() {
        floatDockContent(layoutInfoDock,
                         &layoutInfoFloatWindow,
                         tr("Layout Info"),
                         QSize(560, 460));
    });


    return panel;
}

void MainWindow::createVerilogSourceDock()
{
    verilogSourceDock = new QDockWidget(tr("Verilog Source"), splitter);
    verilogSourceDock->setObjectName(QStringLiteral("verilogSourceDock"));
    verilogSourceDock->setAllowedAreas(Qt::LeftDockWidgetArea |
                                       Qt::RightDockWidgetArea |
                                       Qt::BottomDockWidgetArea);
    verilogSourceDock->setFeatures(QDockWidget::DockWidgetClosable);

    auto *content = new QWidget(verilogSourceDock);
    content->setObjectName(QStringLiteral("verilogSourceDockContent"));

    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto *toolbarLayout = new QHBoxLayout;
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(2);

    auto *closeButton = createDockToolButton(content,
                                             QStringLiteral("×"),
                                             tr("Close the Verilog source dock"));
    auto *dockButton = createDockToolButton(content,
                                            QStringLiteral("↙"),
                                            tr("Dock the Verilog source view back into the main window"));
    auto *floatButton = createDockToolButton(content,
                                             QStringLiteral("↗"),
                                             tr("Float the Verilog source view as a standalone window"));
    auto *generateButton = createDockToolButton(content,
                                                tr("Place && Route"),
                                                tr("Set up placement and routing for this Verilog source"));
    generateButton->setObjectName(QStringLiteral("verilogGenerateButton"));

    panelHeader(verilogSourceDock, toolbarLayout, closeButton, dockButton, floatButton, generateButton);

    verilogSourceEditor = new VerilogSourceEditor(content);
    verilogSourceEditor->setObjectName(QStringLiteral("verilogSourceEditor"));
    connect(verilogSourceEditor, &QPlainTextEdit::textChanged, verilogHandler, &VerilogHandler::clearWaveChoices);
    verilogSourceEditor->setReadOnly(false);
    verilogSourceEditor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    verilogSourceEditor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    verilogSourceEditor->setUndoRedoEnabled(true);
    verilogSourceEditor->setAcceptDrops(true);
    verilogSourceEditor->setToolTip(tr("Edit Verilog source here. Use Ctrl + mouse wheel to zoom text."));
    verilogSourceEditor->setPlaceholderText(
        tr("Open a .v or .sv file or paste Verilog here. Choose Place & Route to set up a layout."));

    layout->addLayout(toolbarLayout);
    layout->addWidget(verilogSourceEditor, 1);
    verilogSourceDock->setWidget(content);

    connect(closeButton, &QToolButton::clicked, this, [this]() {
        closeDockContent(verilogSourceDock, &verilogSourceFloatWindow);
    });
    connect(dockButton, &QToolButton::clicked, this, [this]() {
        restoreDockContent(verilogSourceDock, &verilogSourceFloatWindow);
    });
    connect(floatButton, &QToolButton::clicked, this, [this]() {
        const QString title = verilogSourceDock != nullptr
            ? verilogSourceDock->windowTitle()
            : tr("Verilog Source");
        floatDockContent(verilogSourceDock,
                         &verilogSourceFloatWindow,
                         title,
                         QSize(640, 620));
    });
    connect(generateButton, &QToolButton::clicked,
            this, &MainWindow::slotGenerateFromVerilogSource);
    connect(verilogHandler, &VerilogHandler::operationStarted,
            generateButton, [generateButton](const QString &, const QString &) {
        generateButton->setEnabled(false);
    });
    connect(verilogHandler, &VerilogHandler::operationFinished,
            generateButton, [generateButton](const QString &) {
        generateButton->setEnabled(true);
    });
    connect(verilogHandler, &VerilogHandler::operationFailed,
            generateButton, [generateButton](const QString &) {
        generateButton->setEnabled(true);
    });


    if (splitter != nullptr) {
        splitter->insertWidget(1, verilogSourceDock);
    }
}

void MainWindow::updateVerilogSourceFile(const QString &fileName)
{
    if (verilogSourceEditor == nullptr) {
        return;
    }

    const auto source = DesignFile::readVerilog(this, fileName);
    if (source) setVerilogSourceContent(*source, fileName);
}

void MainWindow::setVerilogSourceContent(const QString &sourceText, const QString &filePath)
{
    if (filePath != verilogSourceFilePath) emit documentReplaced();
    verilogSourceFilePath = filePath;
    verilogFileDigest = DesignFile::fileDigest(filePath);
    const auto fileName = QFileInfo(filePath).fileName();
    const auto title = fileName.isEmpty() ? tr("Verilog Source") : tr("Verilog Source - %1").arg(fileName);
    verilogSourceDock->setWindowTitle(title);
    if (verilogSourceFloatWindow) verilogSourceFloatWindow->setWindowTitle(title);
    verilogSourceEditor->setPlainText(sourceText);
    verilogSourceEditor->document()->setModified(false);
    verilogSourceEditor->moveCursor(QTextCursor::Start);
    if (!filePath.isEmpty()) QCADView::rememberDesign(filePath);
    if (view->isEmptyStateVisible()) {
        manualCanvas = false;
        refreshWorkspace();
        if (!verilogSourceDock->isHidden()) verilogSourceEditor->setFocus();
    }
}

QString MainWindow::verilogSourceContent() const
{
    return verilogSourceEditor != nullptr ? verilogSourceEditor->toPlainText() : QString();
}

QString MainWindow::verilogSourcePath() const
{
    return verilogSourceFilePath;
}

bool MainWindow::currentCanvasHasItemsOrData() const
{
    // The empty-state prompt describes an entirely blank canvas.  Any scene
    // item placed by any editing/import path counts as canvas content, even if
    // it is not a cell or a clock region known to the layout serializers.
    // Asking Qt for all items also sorts them. Most paints can answer from
    // the layer sizes and bounds without materializing that list.
    if (currentSceneCellCount() > 0) return true;
    // Manual clock templates are stored in the spatial index without items.
    if (scene != nullptr && scene->fastRenderBounds().isValid()) return true;
    if (gateLevelMapping != nullptr &&
        (!gateLevelMapping->nodes.isEmpty() ||
         !gateLevelMapping->routes.isEmpty() ||
         !gateLevelMapping->coordPhaseMap.isEmpty() ||
         !gateLevelMapping->mappedRouteCells.isEmpty() ||
         !gateLevelMapping->metadata.isEmpty())) {
        return true;
    }
    return scene && !scene->items().isEmpty();
}

QString MainWindow::writeVerilogSourceRunFile(QString *errorMessage) const
{
    if (verilogSourceEditor == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = tr("Verilog source editor is not available.");
        }
        return QString();
    }

    const QString sourceText = verilogSourceEditor->toPlainText();
    if (sourceText.trimmed().isEmpty()) {
        if (errorMessage != nullptr) {
            *errorMessage = tr("Verilog source is empty.");
        }
        return QString();
    }

    const QFileInfo sourceInfo(verilogSourceFilePath);
    QString sourceStem = sourceInfo.completeBaseName().isEmpty()
        ? QStringLiteral("verilog_source")
        : sourceInfo.completeBaseName();
    QDir baseDir = layoutOutputBase(sourceInfo);
    if (sourceStem.endsWith(QStringLiteral("_source")) &&
        baseDir.dirName().endsWith(QStringLiteral("_source_generate"))) {
        sourceStem.chop(QStringLiteral("_source").size());
        baseDir.cdUp();
    }
    QDir output(baseDir.filePath(sourceStem + QStringLiteral("_source_generate")));
    if (!ensureLayoutDirectory(output, sourceInfo)) {
        if (errorMessage != nullptr) {
            *errorMessage = tr("Cannot create source run directory: %1")
                .arg(QDir::toNativeSeparators(output.absolutePath()));
        }
        return QString();
    }

    // Each asynchronous run owns its source and outputs, even when two tabs
    // edit the same file or start different algorithms at the same time.
    QTemporaryDir run(output.filePath(QStringLiteral("run-XXXXXX")));
    if (!run.isValid()) {
        if (errorMessage) *errorMessage = run.errorString();
        return {};
    }
    const QString runPath = run.filePath(sourceStem + QStringLiteral("_source.v"));
    QSaveFile file(runPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        if (errorMessage != nullptr) {
            *errorMessage = tr("Cannot write %1\n\n%2")
                .arg(QDir::toNativeSeparators(runPath), file.errorString());
        }
        return QString();
    }

    const QByteArray bytes = sourceText.toUtf8();
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (errorMessage) *errorMessage = tr("Cannot write %1").arg(runPath);
        return {};
    }
    run.setAutoRemove(false);
    return runPath;
}

void MainWindow::slotGenerateFromVerilogSource()
{
    configureLayout(layoutOptions.method);
}

void MainWindow::configureLayout(LayoutMethod method)
{
    if (!placeRouteButton->isEnabled()) return;
    const bool hasSource = !verilogSourceContent().trimmed().isEmpty();
    LayoutOptions initial = layoutOptions;
    initial.method = method;
    LayoutDialog dialog(initial, hasSource, verilogSourcePath(), this);
    if (dialog.exec() != QDialog::Accepted) return;

    const QString filePath = dialog.selectedFile();
    const bool useEditor = filePath.isEmpty();
    const auto text = useEditor ? std::optional<QString>(verilogSourceContent())
                                : DesignFile::readVerilog(this, filePath);
    if (!text) return;
    const QString sourcePath = useEditor ? verilogSourcePath() : filePath;
    MainWindow *target = this;
    // A different input file should never overwrite the editor buffer.
    bool newTab = !useEditor && hasSource && tabHost;
    if (!newTab && (currentCanvasHasItemsOrData() || (!useEditor && hasSource))) {
        QMessageBox prompt(QMessageBox::Question, tr("Existing design"),
                           tr("Where should the new layout open?"), QMessageBox::Cancel, this);
        auto *replace = prompt.addButton(tr("Replace current design"), QMessageBox::DestructiveRole);
        QPushButton *openNew = nullptr;
        if (tabHost) {
            openNew = prompt.addButton(tr("New tab"), QMessageBox::AcceptRole);
            prompt.setDefaultButton(openNew);
        }
        prompt.exec();
        newTab = openNew && prompt.clickedButton() == openNew;
        if (!newTab && prompt.clickedButton() != replace) return;
    }

    QString runFile = filePath;
    if (useEditor) {
        QString error;
        runFile = writeVerilogSourceRunFile(&error);
        if (runFile.isEmpty()) {
            QMessageBox::warning(this, tr("Place & Route"), error);
            return;
        }
    }
    if (newTab) {
        target = tabHost->openVerilogSourceInNewTab(*text, sourcePath);
        if (!target) return;
    } else if (!useEditor) {
        setVerilogSourceContent(*text, sourcePath);
    }
    layoutOptions = dialog.options();
    target->layoutOptions = layoutOptions;
    target->verilogHandler->runLayout(runFile, target->layoutOptions);
}

void MainWindow::createCircuitSchematicDock()
{
    circuitSchematicDock = new QDockWidget(tr("Circuit Structure"), this);
    circuitSchematicDock->setObjectName(QStringLiteral("circuitSchematicDock"));
    circuitSchematicDock->setAllowedAreas(Qt::LeftDockWidgetArea |
                                          Qt::RightDockWidgetArea |
                                          Qt::BottomDockWidgetArea);
    circuitSchematicDock->setFeatures(QDockWidget::DockWidgetClosable);

    auto *content = new QWidget(circuitSchematicDock);
    content->setObjectName(QStringLiteral("circuitSchematicDockContent"));

    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto *toolbarLayout = new QVBoxLayout;
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(2);

    auto *closeButton = createDockToolButton(content,
                                             QStringLiteral("×"),
                                             tr("Close the circuit structure dock"));

    auto *dockButton = createDockToolButton(content,
                                            QStringLiteral("↙"),
                                            tr("Dock the circuit view back into the main window"));

    auto *floatButton = createDockToolButton(content,
                                             QStringLiteral("↗"),
                                             tr("Float the circuit view as a standalone window"));

    auto *exportButton = createDockToolButton(content,
                                              tr("Export"),
                                              tr("Save circuit structure as SVG or cropped PDF"));

    auto *labelButton = createDockToolButton(content,
                                             tr("Labels"),
                                             tr("Show or hide node labels"));
    labelButton->setCheckable(true);
    labelButton->setChecked(true);

    auto *cancelButton = createDockToolButton(content,
                                              tr("Deselect"),
                                              tr("Clear the current circuit selection and its layout highlight"));

    auto *zoomOutButton = createDockToolButton(content, QStringLiteral("-"), tr("Zoom out"));

    auto *zoomInButton = createDockToolButton(content, QStringLiteral("+"), tr("Zoom in"));

    auto *fitButton = createDockToolButton(content, tr("Fit"), tr("Fit the entire circuit in this panel"));

    auto *circuitNavigationLayout = new QHBoxLayout;
    circuitNavigationLayout->setContentsMargins(0, 0, 0, 0);
    circuitNavigationLayout->setSpacing(2);
    panelHeader(circuitSchematicDock, circuitNavigationLayout, closeButton, dockButton, floatButton, exportButton);

    auto *circuitActionsLayout = new QHBoxLayout;
    circuitActionsLayout->setContentsMargins(0, 0, 0, 0);
    circuitActionsLayout->setSpacing(2);
    circuitActionsLayout->addWidget(labelButton);
    circuitActionsLayout->addWidget(cancelButton);
    circuitActionsLayout->addStretch(1);
    circuitActionsLayout->addWidget(zoomOutButton);
    circuitActionsLayout->addWidget(zoomInButton);
    circuitActionsLayout->addWidget(fitButton);
    toolbarLayout->addLayout(circuitNavigationLayout);
    toolbarLayout->addLayout(circuitActionsLayout);

    schematicTabs = new QTabWidget(content);
    schematicTabs->setObjectName("circuitViews");
    schematicTabs->setDocumentMode(true);
    schematicTabs->setMinimumHeight(55);
    logicSchematicView = new CircuitSchematicView(schematicTabs);
    logicSchematicView->setObjectName("logicSchematic");
    circuitSchematicView = new CircuitSchematicView(schematicTabs);
    circuitSchematicView->setObjectName("routedSchematic");
    schematicTabs->addTab(logicSchematicView, tr("Logic"));
    schematicTabs->addTab(circuitSchematicView, tr("Routed"));
    schematicTabs->setTabToolTip(1, tr("Show gate positions, wires and clock zones after routing."));
    schematicTabs->setTabEnabled(0, false);
    schematicTabs->setTabEnabled(1, false);
    auto *hint = new QLabel(tr("Open a Verilog file or a mapped layout to preview the circuit."), content);
    hint->setObjectName("schematicHint");
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    const auto showCircuit = [=](int index, bool ready) {
        schematicTabs->setTabEnabled(index, ready);
        const bool available = schematicTabs->isTabEnabled(0) || schematicTabs->isTabEnabled(1);
        schematicTabs->tabBar()->setVisible(schematicTabs->isTabEnabled(0));
        if (ready && (!index || !schematicTabs->isTabEnabled(0))) schematicTabs->setCurrentIndex(index);
        hint->setVisible(!available);
        schematicTabs->setVisible(available);
        for (auto *button : {exportButton, labelButton, cancelButton, zoomOutButton, zoomInButton, fitButton})
            button->setVisible(available);
    };
    connect(logicSchematicView, &CircuitSchematicView::circuitAvailable, content,
            [showCircuit](bool ready) { showCircuit(0, ready); });
    connect(circuitSchematicView, &CircuitSchematicView::circuitAvailable, content,
            [showCircuit](bool ready) { showCircuit(1, ready); });
    connect(schematicTabs, &QTabWidget::currentChanged, this, [this] {
        clearCircuitNodeHighlight();
        requestInspectorFit();
    });
    showCircuit(0, false);

    layout->addLayout(toolbarLayout);
    layout->addWidget(hint, 1);
    layout->addWidget(schematicTabs, 1);
    circuitSchematicDock->setWidget(content);

    connect(closeButton, &QToolButton::clicked, this, [this]() {
        closeDockContent(circuitSchematicDock, &circuitSchematicFloatWindow);
    });
    connect(dockButton, &QToolButton::clicked, this, [this]() {
        restoreDockContent(circuitSchematicDock, &circuitSchematicFloatWindow);
    });
    connect(floatButton, &QToolButton::clicked, this, [this]() {
        const QString title = circuitSchematicDock != nullptr
            ? circuitSchematicDock->windowTitle()
            : tr("Circuit Structure");
        floatDockContent(circuitSchematicDock,
                         &circuitSchematicFloatWindow,
                         title,
                         QSize(860, 620));
    });
    connect(exportButton, &QToolButton::clicked,
            this, &MainWindow::exportCircuitSchematicSvg);
    connect(labelButton, &QToolButton::toggled,
            circuitSchematicView, &CircuitSchematicView::setNodeLabelsVisible);
    connect(labelButton, &QToolButton::toggled,
            logicSchematicView, &CircuitSchematicView::setNodeLabelsVisible);
    connect(cancelButton, &QToolButton::clicked,
            this, &MainWindow::slotClearCircuitSelection);
    connect(zoomOutButton, &QToolButton::clicked, this, [this] { activeSchematic()->zoomOut(); });
    connect(zoomInButton, &QToolButton::clicked, this, [this] { activeSchematic()->zoomIn(); });
    connect(fitButton, &QToolButton::clicked, this, [this] { activeSchematic()->fitToCircuit(); });
    connect(circuitSchematicView, &CircuitSchematicView::nodeActivated,
            this, &MainWindow::slotCircuitNodeActivated);
    connect(circuitSchematicView, &CircuitSchematicView::edgeActivated,
            this, &MainWindow::slotCircuitEdgeActivated);


    addDockWidget(Qt::RightDockWidgetArea, circuitSchematicDock);
    resizeDocks(QList<QDockWidget*>() << circuitSchematicDock,
                QList<int>() << UiScale::px(285),
                Qt::Horizontal);
}

void MainWindow::createPhaseCodecDock()
{
    phaseCodecDock = new QDockWidget(tr("Phase Codes"), this);
    phaseCodecDock->setObjectName(QStringLiteral("phaseCodecDock"));
    phaseCodecDock->setAllowedAreas(Qt::LeftDockWidgetArea |
                                    Qt::RightDockWidgetArea |
                                    Qt::BottomDockWidgetArea);
    phaseCodecDock->setFeatures(QDockWidget::DockWidgetClosable);
    phaseCodecPanel = createPhaseCodecPanel();
    phaseCodecDock->setWidget(phaseCodecPanel);

    addDockWidget(Qt::RightDockWidgetArea, phaseCodecDock);
    if (circuitSchematicDock != nullptr) {
        splitDockWidget(circuitSchematicDock, phaseCodecDock, Qt::Vertical);
    }
}

void MainWindow::createLayoutInfoDock()
{
    layoutInfoDock = new QDockWidget(tr("Layout Info"), this);
    layoutInfoDock->setObjectName(QStringLiteral("layoutInfoDock"));
    layoutInfoDock->setAllowedAreas(Qt::LeftDockWidgetArea |
                                    Qt::RightDockWidgetArea |
                                    Qt::BottomDockWidgetArea);
    layoutInfoDock->setFeatures(QDockWidget::DockWidgetClosable);
    layoutInfoPanel = createLayoutInfoPanel();
    layoutInfoDock->setWidget(layoutInfoPanel);

    addDockWidget(Qt::RightDockWidgetArea, layoutInfoDock);
    tabifyDockWidget(phaseCodecDock, layoutInfoDock);
    layoutInfoDock->raise();
    resizeDocks({circuitSchematicDock, layoutInfoDock}, {380, 360}, Qt::Vertical);
}

void MainWindow::createStructure3DDock()
{
    structure3DDock = new QDockWidget(tr("3D Structure"), this);
    structure3DDock->setObjectName(QStringLiteral("structure3DDock"));
    structure3DDock->setAllowedAreas(Qt::LeftDockWidgetArea |
                                     Qt::RightDockWidgetArea |
                                     Qt::BottomDockWidgetArea);
    structure3DDock->setFeatures(QDockWidget::DockWidgetClosable);

    auto *content = new QWidget(structure3DDock);
    content->setObjectName(QStringLiteral("structure3DDockContent"));

    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto *toolbarLayout = new QHBoxLayout;
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(2);

    auto *closeButton = createDockToolButton(content,
                                             QStringLiteral("×"),
                                             tr("Close the 3D structure dock"));
    auto *dockButton = createDockToolButton(content,
                                            QStringLiteral("↙"),
                                            tr("Dock the 3D structure view back into the main window"));
    auto *floatButton = createDockToolButton(content,
                                             QStringLiteral("↗"),
                                             tr("Float the 3D structure view as a standalone window"));
    auto *refreshButton = createDockToolButton(content,
                                               tr("Refresh"),
                                               tr("Refresh the 3D structure from the current layout"));
    auto *saveButton = createDockToolButton(content,
                                            tr("Export"),
                                            tr("Save the current 3D structure as SVG or cropped PDF"));
    auto *zoomOutButton = createDockToolButton(content, QStringLiteral("-"), tr("Zoom out"));
    auto *zoomInButton = createDockToolButton(content, QStringLiteral("+"), tr("Zoom in"));
    auto *fitButton = createDockToolButton(content, tr("Fit"), tr("Fit all layers in the 3D view"));

    auto *navigation = new QHBoxLayout;
    panelHeader(structure3DDock, navigation, closeButton, dockButton, floatButton);
    layout->addLayout(navigation);
    toolbarLayout->addWidget(refreshButton);
    toolbarLayout->addWidget(saveButton);
    toolbarLayout->addStretch(1);
    toolbarLayout->addWidget(zoomOutButton);
    toolbarLayout->addWidget(zoomInButton);
    toolbarLayout->addWidget(fitButton);

    structure3DView = new LayeredStructure3DView(content);

    layout->addLayout(toolbarLayout);
    layout->addWidget(structure3DView, 1);
    structure3DDock->setWidget(content);

    connect(closeButton, &QToolButton::clicked, this, [this]() {
        closeDockContent(structure3DDock, &structure3DFloatWindow);
    });
    connect(dockButton, &QToolButton::clicked, this, [this]() {
        restoreDockContent(structure3DDock, &structure3DFloatWindow);
    });
    connect(floatButton, &QToolButton::clicked, this, [this]() {
        floatDockContent(structure3DDock,
                         &structure3DFloatWindow,
                         tr("3D Structure"),
                         QSize(980, 720));
    });
    connect(refreshButton, &QToolButton::clicked,
            this, &MainWindow::updateStructure3DView);
    connect(saveButton, &QToolButton::clicked,
            this, &MainWindow::exportStructure3DGraphic);
    connect(zoomOutButton, &QToolButton::clicked,
            structure3DView, &LayeredStructure3DView::zoomOut);
    connect(zoomInButton, &QToolButton::clicked,
            structure3DView, &LayeredStructure3DView::zoomIn);
    connect(fitButton, &QToolButton::clicked,
            structure3DView, &LayeredStructure3DView::fitToStructure);


    addDockWidget(Qt::RightDockWidgetArea, structure3DDock);
    tabifyDockWidget(layoutInfoDock, structure3DDock);
    layoutInfoDock->raise();

    // Refresh the model only when its tab is on screen. A run of placements
    // should not rebuild the entire 3D view in the mouse event handler.
    structureRefresh = new QTimer(this);
    auto *refresh = structureRefresh;
    refresh->setSingleShot(true);
    connect(refresh, &QTimer::timeout, this, [this] {
        if (!structure3DView->visibleRegion().isEmpty()) updateStructure3DView();
    });
    connect(structure3DDock, &QDockWidget::visibilityChanged, refresh, [refresh](bool visible) {
        if (visible) refresh->start(0);
    });
    connect(this, &MainWindow::designEdited, refresh, [this, refresh] {
        if (!structure3DView->visibleRegion().isEmpty()) refresh->start(100);
    });
}

void MainWindow::exportStructure3DGraphic()
{
    if (structure3DView == nullptr) {
        return;
    }

    const QFileInfo currentInfo(curFile);
    const QString defaultDir = currentInfo.absoluteDir().exists()
        ? currentInfo.absoluteDir().absolutePath()
        : QDir::currentPath();
    const QString defaultName = QStringLiteral("ifcn_3d_structure.pdf");
    QString selectedFilter;
    QString filePath = QFileDialog::getSaveFileName(this,
                                                    tr("Save 3D Structure"),
                                                    QDir(defaultDir).absoluteFilePath(defaultName),
                                                    tr("PDF files (*.pdf);;SVG files (*.svg)"),
                                                    &selectedFilter);
    if (filePath.isEmpty()) {
        return;
    }

    const auto suffix = QFileInfo(filePath).suffix().toLower();
    if (suffix != "svg" && suffix != "pdf") {
        filePath += selectedFilter.contains("*.svg", Qt::CaseInsensitive) ? ".svg" : ".pdf";
        if (!DesignFile::confirmReplacement(this, filePath)) return;
    }

    const bool saved = saveStructure3DGraphic(filePath);

    if (!saved) {
        QMessageBox::warning(this,
                             tr("Save 3D Structure"),
                             tr("Failed to save the 3D structure graphic."));
        return;
    }

    printToStatusBar(tr("3D structure saved: %1")
                         .arg(QDir::toNativeSeparators(filePath)));
}

bool MainWindow::saveStructure3DGraphic(const QString &filePath)
{
    if (structure3DView == nullptr || filePath.trimmed().isEmpty()) {
        return false;
    }

    updateStructure3DView();
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    if (suffix == QStringLiteral("pdf")) {
        return structure3DView->exportToPdf(filePath);
    }
    if (suffix == QStringLiteral("svg")) {
        return structure3DView->exportToSvg(filePath);
    }
    return false;
}

bool MainWindow::exportStructure3DLayout(const QString &outputPath)
{
    if (structure3DView == nullptr || outputPath.trimmed().isEmpty()) {
        return false;
    }
    updatePhaseCodecPreview();
    updateStructure3DView();
    return outputPath.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)
        ? structure3DView->exportToPdf(outputPath)
        : structure3DView->exportToSvg(outputPath);
}

bool MainWindow::saveCellLevelLayoutGraphic(const QString &filePath)
{
    if (isGatePreview() || scene == nullptr || filePath.trimmed().isEmpty()) {
        return false;
    }

    QRectF sourceRect = scene->exportContentBounds();
    if (!sourceRect.isValid() || sourceRect.isEmpty()) {
        return false;
    }
    sourceRect = sourceRect.normalized();

    const QSize exportSize(qMax(1, static_cast<int>(std::ceil(sourceRect.width()))),
                           qMax(1, static_cast<int>(std::ceil(sourceRect.height()))));
    const QSizeF figureSize(exportSize);
    const QString suffix = QFileInfo(filePath).suffix().toLower();

    if (suffix != QStringLiteral("pdf") && suffix != QStringLiteral("svg")) return false;
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const auto paint = [&](QPaintDevice &device) {
        QPainter painter(&device);
        if (!painter.isActive()) return false;
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        scene->renderForExport(&painter, QRectF(QPointF(0.0, 0.0), figureSize),
                               sourceRect, Qt::IgnoreAspectRatio);
        return painter.end();
    };

    if (suffix == QStringLiteral("pdf")) {
        QPdfWriter writer(&file);
        writer.setResolution(72);
        writer.setTitle(QStringLiteral("iFCN cell-level layout"));
        writer.setCreator(QStringLiteral("iFCN"));
        const QPageSize pageSize(figureSize,
                                 QPageSize::Point,
                                 QStringLiteral("iFCN cell-level layout"));
        QPageLayout pageLayout(pageSize,
                               QPageLayout::Portrait,
                               QMarginsF(0.0, 0.0, 0.0, 0.0),
                               QPageLayout::Point);
        pageLayout.setMode(QPageLayout::FullPageMode);
        writer.setPageLayout(pageLayout);
        if (!paint(writer)) return false;
    } else {
        QSvgGenerator generator;
        generator.setOutputDevice(&file);
        generator.setSize(exportSize);
        generator.setViewBox(QRect(QPoint(0, 0), exportSize));
        generator.setTitle(QStringLiteral("iFCN cell-level layout"));
        generator.setDescription(QStringLiteral("Vector cell-level layout exported by iFCN."));
        if (!paint(generator)) return false;
    }
    // Both writers must have finalized their output before replacing a file.
    return file.commit();
}

void MainWindow::centerViewOnItems(bool fitToView)
{
    if (scene == nullptr || view == nullptr) {
        return;
    }

    QRectF contentRect = scene->itemsBoundingRect();
    // Fit manual designs to their cells, using the full clock sheet only
    // while it is empty. Mapped cells and clocks share the indexed bounds.
    if (scene->hasFastRender() || !contentRect.isValid()) {
        const QRectF fastRect = scene->fastRenderBounds();
        contentRect = contentRect.isValid() ? contentRect.united(fastRect) : fastRect;
    }
    if (!contentRect.isValid() || contentRect.isEmpty()) {
        view->centerOn(scene->sceneRect().center());
        return;
    }

    // Keep a small design readable on a narrow canvas and leave space for labels.
    const qreal margin = qBound<qreal>(24, 0.08 * qMin(contentRect.width(), contentRect.height()), 120);
    contentRect = contentRect.adjusted(-margin, -margin, margin, margin);

    // Expand scene boundaries to always include the full mapped layout.
    scene->setSceneRect(scene->sceneRect().united(contentRect));

    if (fitToView) {
        view->fitLayout(contentRect);
    } else {
        view->centerOn(contentRect.center());
    }
}

quint64 MainWindow::packSceneCoord(int x, int y)
{
    const quint32 ux = static_cast<quint32>(x);
    const quint32 uy = static_cast<quint32>(y);
    return (static_cast<quint64>(ux) << 32) | uy;
}

void MainWindow::beginSceneBatchUpdate()
{
    if (isBatchUpdating || scene == nullptr || view == nullptr) {
        return;
    }

    isBatchUpdating = true;
    canAppendCellToSnapshot = false;
    batchDirtyPending = false;

    batchOccupiedByLayer.clear();
    batchOccupiedByLayer.resize(layers.size());
    for (int layerIdx = 0; layerIdx < layers.size(); ++layerIdx) {
        for (QGraphicsItem* item : layers[layerIdx]) {
            if (item == nullptr) {
                continue;
            }
            batchOccupiedByLayer[layerIdx].insert(packSceneCoord(static_cast<int>(item->x()), static_cast<int>(item->y())));
        }
    }

    view->setUpdatesEnabled(false);
    // Keep the existing spatial index. Recreating it after a bulk load on
    // Qt 5 can leave it without the scene bounds until the next pan.
}

void MainWindow::endSceneBatchUpdate(bool recenter)
{
    if (!isBatchUpdating || scene == nullptr || view == nullptr) {
        return;
    }

    scene->placeCellLabels();
    view->setUpdatesEnabled(true);
    scene->update();

    isBatchUpdating = false;
    batchOccupiedByLayer.clear();

    if (batchDirtyPending) {
        analysisDesignChanged();
        setWindowModified(true);
        updateUi();
    }
    batchDirtyPending = false;
    const bool mappedIfcn = QFileInfo(curFile).suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0 &&
                            gateLevelMapping != nullptr &&
                            !gateLevelMapping->metadata.isEmpty();
    if (mappedIfcn) {
        updateLayoutInfoFromMapping(*gateLevelMapping);
    } else {
        refreshLayoutInfoPanel();
    }

    if (recenter) {
        centerViewOnItems(true);
    }
}

namespace {
// Use one phase matrix for both the library preview and the actual canvas.
void clockPattern(const QString &name, int (&phases)[4][4])
{
    if (const auto scheme = FixedClock::scheme(name)) {
        fcngraph::GridChessboard board(*scheme, {0,0}, {4,4});
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) phases[y][x] = board.getCoorPos_Phase(x, y) - 1;
    } else {
        for (auto &row : phases) for (int x = 0; x < 4; ++x) row[x] = x;
    }
}

QIcon clockPatternIcon(const QString &name)
{
    int phases[4][4];
    clockPattern(name, phases);
    const QColor colors[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    QPixmap preview(128, 128);
    QPainter painter(&preview);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            painter.fillRect(x * 32, y * 32, 32, 32, colors[phases[y][x]]);
    painter.setPen(QPen(QColor(68, 78, 89, 175), 3));
    painter.drawRect(1, 1, 125, 125);
    painter.end();
    return QIcon(preview);
}
} // namespace

void MainWindow::createToolBox(){
    buttonGroup = new QButtonGroup(this);
    connect(buttonGroup, SIGNAL(buttonClicked(int)), this, SLOT(buttonGroupClicked(int)));

    auto *cells = libraryPage({
        createCellWidget(tr("Normal"), CellType::NormalCell,
                         tr("Place a standard QCA cell to carry a signal")),
        createCellWidget(tr("Fixed 0"), CellType::FixedCell_0,
                         tr("Place a constant logic 0 with polarization −1")),
        createCellWidget(tr("Fixed 1"), CellType::FixedCell_1,
                         tr("Place a constant logic 1 with polarization +1")),
        createCellWidget(tr("Input"), CellType::InputCell,
                         tr("Place an input cell to drive the circuit during simulation")),
        createCellWidget(tr("Output"), CellType::OutputCell,
                         tr("Place an output cell to observe its signal during simulation")),
        createCellWidget(tr("Vertical"), CellType::VerticalCell,
                         tr("Place a vertical cell for a connection between layers")),
        createCellWidget(tr("Crossover"), CellType::CrossoverCell,
                         tr("Place a crossover cell where signal paths cross"))
    });
    const int standardLibraryIndex = toolBox->addTab(cells, tr("Cell Library"));
    toolBox->setTabToolTip(standardLibraryIndex, tr("Choose a cell type to place on the canvas"));
    connect(insertModeButton, &QToolButton::toggled, this, [this](bool active) {
        if (active && !buttonGroup->checkedButton())
            buttonGroup->button(int(CellType::NormalCell))->setChecked(true);
    });
    connect(clockComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
        for (const auto type : {CellType::NormalCell, CellType::VerticalCell, CellType::CrossoverCell}) {
            QCADCellItem preview(type);
            buttonGroup->button(int(type))->setIcon(QIcon(preview.image(qMax(0, selectedClockPhase()))));
        }
    });

    createTilePage();
    clockSchemeGroup = new QButtonGroup(this);
    // The exclusive button group changes its selection before buttonClicked.
    connect(clockSchemeGroup, qOverload<QAbstractButton *>(&QButtonGroup::buttonPressed),
            this, [this] { previousClockButtonId = clockSchemeGroup->checkedId(); });
    connect(clockSchemeGroup, SIGNAL(buttonClicked(QAbstractButton*)),  this, SLOT(slotClockSchemeGroupClicked(QAbstractButton*)));
    clearClockButton = createClockSchemeWidget(tr("Clear"), ":/cleanCS.svg");
    clearClockButton->setToolTip(tr("Clear all clock zones and keep cell phases"));
    paintClockButton = createClockSchemeWidget(tr("Paint"), ":/custom.svg");
    paintClockButton->setToolTip(tr("Click to paint a zone. Right-click to edit. Press Esc to finish."));
    auto *clocks = libraryPage({
        clearClockButton, paintClockButton,
        createClockSchemeWidget(tr("ONE-D"), {}),
        createClockSchemeWidget(QStringLiteral("2DDWave"), {}),
        createClockSchemeWidget(tr("USE"), {}),
        createClockSchemeWidget(tr("RES"), {})
    });
    const int clockSchemeIndex = toolBox->addTab(clocks, tr("Clocking"));
    toolBox->setTabToolTip(clockSchemeIndex, tr("Paint individual clock zones or apply a scheme to the entire canvas"));

    // Use the same commands as the library, even when it is folded.
    auto *zones = qobject_cast<QToolButton *>(workspaceTool->widgetForAction(toggleClockGridAction));
    zones->setObjectName("clockZoneButton");
    zones->setToolTip(tr("Show or hide clock zones. Use the arrow to place zones or choose a scheme."));
    // Keep the popup outside the toolbar's transparent child-widget style.
    auto *menu = new QMenu(this);
    menu->setObjectName("clockToolsMenu");
    for (auto *button : clockSchemeGroup->buttons()) {
        if (button == clearClockButton) continue;
        const bool custom = button == paintClockButton;
        auto *action = menu->addAction(button->icon(), custom ? tr("Paint Clock Zones") : button->text());
        const auto refreshTip = [action, button, custom] {
            if (!custom)
                button->setToolTip(tr("Apply %1 to the whole canvas and choose whether to sync cell phases").arg(button->text()));
            action->setStatusTip(button->toolTip());
        };
        refreshTip();
        UiScale::onLanguageChanged(action, refreshTip);
        connect(action, &QAction::triggered, button, &QAbstractButton::click);
        if (custom) {
            action->setObjectName("placeClockZone");
            connect(scene, &QCADScene::clockZoneEdited, button, [button] { button->setChecked(true); });
            connect(menu, &QMenu::aboutToShow, this, [this, button, action] {
                action->setText(currentMode == EditMode::ClockScheme
                    ? tr("Finish Painting") : tr("Paint Clock Zones"));
                action->setIcon(button->icon());
            });
            menu->addSeparator();
            auto *heading = new QWidgetAction(menu);
            auto *title = new QLabel(tr("Apply to Entire Canvas"));
            title->setObjectName("clockSchemeHeading");
            heading->setDefaultWidget(title);
            heading->setEnabled(false);
            menu->addAction(heading);
        } else {
            action->setCheckable(true);
            connect(menu, &QMenu::aboutToShow, button, [button, action] {
                action->setChecked(button->isChecked());
            });
        }
    }
    menu->addSeparator();
    auto *sync = menu->addAction(tr("Sync Cell Phases to Zones"), this, [this] {
        toggleClockGridAction->setChecked(true);
        const int count = scene->syncCellPhasesToZones();
        customStatusBar->addMessage(count ? tr("Cell phases updated across all layers (%1)").arg(count)
                                          : tr("Cell phases already match the assigned zones"));
    });
    sync->setObjectName("syncZonePhases");
    auto *clearAll = menu->addAction(tr("Clear All Clock Zones"), clearClockButton, &QAbstractButton::click);
    clearAll->setObjectName("clearClockZones");
    const auto updateZoneTools = [this, clearAll, sync] {
        const bool hasZones = !scene->clockRegions().isEmpty();
        clearAll->setEnabled(hasZones);
        clearClockButton->setEnabled(hasZones);
        sync->setEnabled(hasZones && currentSceneCellCount() > 0);
    };
    connect(scene, &QCADScene::clockRegionsChanged, this, updateZoneTools);
    connect(menu, &QMenu::aboutToShow, this, updateZoneTools);
    connect(scene, &QCADScene::showClockZonesRequested, this, [this] { toggleClockGridAction->setChecked(true); });
    updateZoneTools();
    zones->setMenu(menu);
    zones->setPopupMode(QToolButton::MenuButtonPopup);

}

void MainWindow::buttonGroupClicked(int id){
    toolBox->setCurrentIndex(0);
    scene->setItemType(CellType(id));
    // Selecting a library cell is an intent to place it.  Reflect that intent
    // immediately in the mode selector instead of requiring a second click.
    insertModeButton->setChecked(true);
}

void MainWindow::slotClockSchemeGroupClicked(QAbstractButton* button){
    const QString text = button->text();
    const bool preset = button != clearClockButton && button != paintClockButton;
    int phases[4][4];
    int changes = 0;
    bool sync = false;
    if (preset) {
        clockPattern(text, phases);
        changes = scene->countClockSchemePhaseChanges(phases);
        if (changes) {
            QMessageBox prompt(QMessageBox::Question, tr("Apply Clock Scheme"),
                               tr("Update cell phases to match %1?").arg(text),
                               QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
            prompt.setObjectName("syncClockSchemePhases");
            prompt.setInformativeText(tr("Syncing changes %1 cell(s) across all layers, including hidden layers. "
                                         "Undo restores the previous scheme and cell phases.").arg(changes));
            prompt.button(QMessageBox::Yes)->setText(tr("Sync Phases"));
            prompt.button(QMessageBox::No)->setText(tr("Keep Phases"));
            prompt.setDefaultButton(QMessageBox::No);
            prompt.setEscapeButton(QMessageBox::Cancel);
            const auto choice = prompt.exec();
            if (choice != QMessageBox::Yes && choice != QMessageBox::No) {
                clockSchemeGroup->setExclusive(false);
                button->setChecked(false);
                if (auto *previous = clockSchemeGroup->button(previousClockButtonId))
                    previous->setChecked(true);
                clockSchemeGroup->setExclusive(true);
                return;
            }
            sync = choice == QMessageBox::Yes;
        }
    }
    if (currentMode == EditMode::ClockScheme) {
        selectModeButton->setChecked(true);
        if (button == paintClockButton) return;
    }
    bool changedClockRegions = false;
    if(button == clearClockButton){
        if (scene->clockRegions().isEmpty()) return;
        scene->clearPhaseRecord();
        changedClockRegions = true;
    }else if(button == paintClockButton){
        toggleClockGridAction->setChecked(true);
        viewModeButtonGroup->setExclusive(false);
        selectModeButton->setChecked(false);
        insertModeButton->setChecked(false);
        dragModeButton->setChecked(false);
        viewModeButtonGroup->setExclusive(true);
        setEditMode(EditMode::ClockScheme);
        scene->setEditMode(EditMode::ClockScheme);
        view->setFocus();
        customStatusBar->addMessage(tr("Click to paint a zone. Right-click to edit. Press Esc to finish."));
    } else {
        if (const auto scheme = FixedClock::scheme(text))
            layoutOptions.clockScheme = FixedClock::name(*scheme);
        toggleClockGridAction->setChecked(true);
        changedClockRegions = scene->placeClockScheme(phases);
        // Sync commits the zones and cells together, even on reapplying the
        // same preset after a manual phase edit.
        if (sync) {
            const int count = scene->syncCellPhasesToZones();
            if (count) {
                customStatusBar->addMessage(tr("Cell phases updated across all layers (%1)").arg(count));
                view->setFocus();
                return;
            }
        }
    }
    if (changedClockRegions) {
        setDirty(true);
        pushUndoSnapshot();
        view->setFocus();
        if (button == clearClockButton && currentSceneCellCount())
            customStatusBar->addMessage(tr("Clock zones cleared. Cell phases preserved."));
    }
    if (changes && !sync)
        customStatusBar->addMessage(tr("Cell phases preserved. Use Sync Cell Phases to Zones to update them."));
}

int MainWindow::selectedClockPhase() const
{
    if (clockComboBox == nullptr) {
        return 0;
    }
    const QVariant phaseData = clockComboBox->itemData(clockComboBox->currentIndex());
    if (phaseData.isValid()) {
        return phaseData.toInt();
    }
    return clockComboBox->currentIndex();
}

const fcngraph::phase_codec::PhaseMatrix *MainWindow::mappedClockTemplate(
    const QVector<QCADScene::ClockRegionRecord> &regions) const
{
    if (!gateLevelMapping || regions.isEmpty() ||
        regions.size() != gateLevelMapping->coordPhaseMap.size()) return nullptr;
    const auto *matrix = gateLevelMapping->clockTemplate();
    if (!matrix || matrix->empty()) return nullptr;
    // A saved period also describes cropped edges and sparse large layouts.
    // Only trust it while the actual scene still agrees with the mapping.
    for (const auto &region : regions) {
        const QPoint pos = clockRegionGridCoord(region) - GateLevelMapping::clockGridOrigin();
        if (pos.x() < 0 || pos.y() < 0 || region.phase < 0 ||
            gateLevelMapping->coordPhaseMap.value(pos, -1) != region.phase ||
            (*matrix)[pos.y() % matrix->size()][pos.x() % matrix->size()] != region.phase)
            return nullptr;
    }
    return matrix;
}

int MainWindow::selectedPhaseCodecCount(const QVector<QCADScene::ClockRegionRecord> &regions) const
{
    const int mode = phaseCodecModeComboBox != nullptr
        ? phaseCodecModeComboBox->currentData().toInt()
        : 4;
    if (mode == 3 || mode == 4) {
        return mode;
    }

    for (const QCADScene::ClockRegionRecord &region : regions) {
        if (region.phase == 3) {
            return 4;
        }
    }
    return 3;
}

QPoint MainWindow::clockRegionGridCoord(const QCADScene::ClockRegionRecord &region) const
{
    const int gridX = static_cast<int>(std::round((region.x - 40.0) / CLOCK_SCHEME_SIZE_5));
    const int gridY = static_cast<int>(std::round((region.y - 40.0) / CLOCK_SCHEME_SIZE_5));
    return QPoint(gridX, gridY);
}

void MainWindow::clearPhaseCodecHighlight()
{
    for (QGraphicsItem *item : phaseCodecHighlightItems) {
        if (item == nullptr) {
            continue;
        }
        if (scene != nullptr && item->scene() == scene) {
            scene->removeItem(item);
        }
        delete item;
    }
    phaseCodecHighlightItems.clear();
}

QRectF MainWindow::phaseCodecTileSceneRect(const PhaseCodecTilePreview &tile) const
{
    const int startGridX = phaseCodecOriginGrid.x()
        + static_cast<int>(tile.tileX) * phaseCodecBlockSize;
    const int startGridY = phaseCodecOriginGrid.y()
        + static_cast<int>(tile.tileY) * phaseCodecBlockSize;
    const qreal left = 40.0 + startGridX * CLOCK_SCHEME_SIZE_5 - CLOCK_SCHEME_SIZE_5 / 2.0;
    const qreal top = 40.0 + startGridY * CLOCK_SCHEME_SIZE_5 - CLOCK_SCHEME_SIZE_5 / 2.0;
    return QRectF(left,
                  top,
                  phaseCodecBlockSize * CLOCK_SCHEME_SIZE_5,
                  phaseCodecBlockSize * CLOCK_SCHEME_SIZE_5);
}

namespace {
void revealPhaseBlocks(QCADView *view, const QRectF &blocks)
{
    // Keep the user's zoom if the selected blocks and their labels already fit.
    const QRectF area = blocks.adjusted(-12, -32, 12, 12);
    const auto size = view->mapFromScene(area).boundingRect().size();
    if (size.width() > view->viewport()->width() || size.height() > view->viewport()->height())
        view->fitLayout(area);
    else
        view->centerOn(area.center());
}
}

void MainWindow::highlightPhaseCodecTile(const PhaseCodecTilePreview &tile)
{
    if (scene == nullptr || view == nullptr) {
        return;
    }

    clearPhaseCodecHighlight();
    const QRectF blockRect = phaseCodecTileSceneRect(tile);

    QPen outerPen(QColor(0, 103, 192, 235), 4.0);
    outerPen.setCosmetic(true);
    outerPen.setJoinStyle(Qt::MiterJoin);
    auto *overlay = scene->addRect(blockRect,
                                   outerPen,
                                   QBrush(QColor(0, 103, 192, 42)));
    overlay->setZValue(1000000);
    phaseCodecHighlightItems.push_back(overlay);

    QPen innerPen(QColor(255, 255, 255, 230), 1.6);
    innerPen.setCosmetic(true);
    auto *inner = scene->addRect(blockRect.adjusted(3, 3, -3, -3), innerPen, Qt::NoBrush);
    inner->setZValue(1000001);
    phaseCodecHighlightItems.push_back(inner);

    QPen markerPen(QColor(255, 255, 255, 240), 1.8);
    markerPen.setCosmetic(true);
    const QBrush markerBrush(QColor(0, 103, 192, 230));
    const qreal markerSize = 24.0;
    const QVector<QRectF> markerRects = {
        QRectF(blockRect.left(), blockRect.top(), markerSize, markerSize),
        QRectF(blockRect.right() - markerSize, blockRect.top(), markerSize, markerSize),
        QRectF(blockRect.left(), blockRect.bottom() - markerSize, markerSize, markerSize),
        QRectF(blockRect.right() - markerSize, blockRect.bottom() - markerSize, markerSize, markerSize)
    };
    for (const QRectF &markerRect : markerRects) {
        auto *marker = scene->addRect(markerRect, markerPen, markerBrush);
        marker->setZValue(1000002);
        phaseCodecHighlightItems.push_back(marker);
    }

    auto *label = scene->addSimpleText(tr("tile(%1,%2) 0x%3")
                                       .arg(tile.tileX)
                                       .arg(tile.tileY)
                                       .arg(tile.hex));
    QFont labelFont = label->font();
    labelFont.setBold(true);
    labelFont.setPointSize(10);
    label->setFont(labelFont);
    label->setBrush(QBrush(QColor(0, 63, 120)));
    label->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
    label->setPos(blockRect.left() + 8, blockRect.top() - 24);
    label->setZValue(1000003);
    phaseCodecHighlightItems.push_back(label);

    revealPhaseBlocks(view, blockRect);

    if (customStatusBar != nullptr) {
        customStatusBar->addMessage(tr("Located encoded tile (%1, %2)")
                                    .arg(tile.tileX)
                                    .arg(tile.tileY));
    }
}

void MainWindow::highlightAllPhaseCodecTiles()
{
    if (scene == nullptr || view == nullptr) {
        return;
    }

    clearPhaseCodecHighlight();
    QRectF combinedRect;
    for (const PhaseCodecTilePreview &tile : phaseCodecTiles) {
        QRectF blockRect = phaseCodecTileSceneRect(tile);
        if (phaseCodecRepeatGrid.isValid())
            blockRect.setSize(QSizeF(phaseCodecRepeatGrid) * CLOCK_SCHEME_SIZE_5);
        combinedRect = combinedRect.isValid() ? combinedRect.united(blockRect) : blockRect;

        QPen outerPen(QColor(0, 103, 192, 205), 2.8);
        outerPen.setCosmetic(true);
        outerPen.setJoinStyle(Qt::MiterJoin);
        auto *overlay = scene->addRect(blockRect,
                                       outerPen,
                                       QBrush(QColor(0, 103, 192, 24)));
        overlay->setZValue(999990);
        phaseCodecHighlightItems.push_back(overlay);

        auto *label = scene->addSimpleText(tr("tile(%1,%2)\n0x%3")
                                           .arg(tile.tileX)
                                           .arg(tile.tileY)
                                           .arg(tile.hex));
        QFont labelFont = label->font();
        labelFont.setBold(true);
        labelFont.setPointSize(8);
        label->setFont(labelFont);
        label->setBrush(QBrush(QColor(0, 63, 120)));
        label->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        label->setPos(blockRect.left() + 6, blockRect.top() + 6);
        label->setZValue(999991);
        phaseCodecHighlightItems.push_back(label);
    }

    if (combinedRect.isValid()) {
        revealPhaseBlocks(view, combinedRect);
    }

    if (customStatusBar != nullptr) {
        customStatusBar->addMessage(tr("Showing all %1 encoded phase tile(s)")
                                    .arg(phaseCodecTiles.size()));
    }
}

void MainWindow::updateStructure3DView()
{
    if (structure3DView == nullptr || scene == nullptr) {
        return;
    }

    structureRefresh->stop();
    QVector<LayeredStructure3DView::ClockRegionRecord> clockRegions;
    const QVector<QCADScene::ClockRegionRecord> sceneClockRegions = scene->clockRegions();
    if (phaseCodecTiles.isEmpty() && !sceneClockRegions.isEmpty()) {
        phaseCodecPreviewActive = true;
        updatePhaseCodecPreview();
    }
    clockRegions.reserve(sceneClockRegions.size());
    for (const QCADScene::ClockRegionRecord &region : sceneClockRegions) {
        LayeredStructure3DView::ClockRegionRecord record;
        record.x = region.x;
        record.y = region.y;
        record.phase = region.phase;
        clockRegions.push_back(record);
    }

    QVector<QVector<LayeredStructure3DView::CellRecord>> cellsByLayer;
    cellsByLayer.resize(3);

    if (scene->hasFastRender()) {
        const auto &fastLayers = scene->fastCellsByLayer();
        const int layerLimit = qMin(3, fastLayers.size());
        for (int layer = 0; layer < layerLimit; ++layer) {
            cellsByLayer[layer].reserve(fastLayers[layer].size());
            for (const QCADScene::FastCellRecord &cell : fastLayers[layer]) {
                LayeredStructure3DView::CellRecord record;
                record.x = cell.x;
                record.y = cell.y;
                record.layer = layer;
                record.phase = cell.phase;
                record.type = cell.type;
                record.name = cell.name;
                cellsByLayer[layer].push_back(record);
            }
        }
    } else {
        const int layerLimit = qMin(3, layers.size());
        for (int layer = 0; layer < layerLimit; ++layer) {
            cellsByLayer[layer].reserve(layers[layer].size());
            for (QGraphicsItem *item : layers[layer]) {
                if (item == nullptr || item->type() != QCADCellItem::Type) {
                    continue;
                }
                const auto *cell = static_cast<const QCADCellItem *>(item);
                LayeredStructure3DView::CellRecord record;
                record.x = static_cast<int>(std::round(simon::x(*cell)));
                record.y = static_cast<int>(std::round(simon::y(*cell)));
                record.layer = layer;
                record.phase = simon::timezone(*cell);
                record.type = cell->getCellType();
                record.name = QString::fromStdString(simon::name(*cell));
                cellsByLayer[layer].push_back(record);
            }
        }
    }

    int phaseCount = 4;
    if (!sceneClockRegions.isEmpty()) {
        phaseCount = phaseCodecBlockSize;
    } else if (phaseCodecModeComboBox != nullptr) {
        const int requested = phaseCodecModeComboBox->currentData().toInt();
        if (requested == 3 || requested == 4) {
            phaseCount = requested;
        }
    }

    QVector<LayeredStructure3DView::EncodedTileRecord> encodedTiles;
    encodedTiles.reserve(phaseCodecTiles.size());
    for (const PhaseCodecTilePreview &tile : phaseCodecTiles) {
        LayeredStructure3DView::EncodedTileRecord record;
        record.tileX = tile.tileX;
        record.tileY = tile.tileY;
        record.startGridX = phaseCodecOriginGrid.x()
            + static_cast<int>(tile.tileX) * phaseCodecBlockSize;
        record.startGridY = phaseCodecOriginGrid.y()
            + static_cast<int>(tile.tileY) * phaseCodecBlockSize;
        record.blockSize = phaseCodecBlockSize;
        record.hex = tile.hex;
        encodedTiles.push_back(record);
    }

    structure3DView->setStructure(phaseCount, clockRegions, cellsByLayer, encodedTiles);

    if (customStatusBar != nullptr) {
        customStatusBar->addMessage(tr("3D view · %1-phase clock · %2 clock zones · Encoded blocks %3")
                                    .arg(phaseCount)
                                    .arg(clockRegions.size())
                                    .arg(encodedTiles.size()));
    }
}

void MainWindow::showStructure3DView()
{
    if (structure3DDock == nullptr || structure3DView == nullptr) {
        return;
    }

    structure3DDock->show();
    structure3DDock->raise();
    if (structure3DFloatWindow != nullptr) {
        structure3DFloatWindow->show();
        structure3DFloatWindow->raise();
    }
    // Coalesce activation with visibilityChanged after the dock has settled.
    structureRefresh->start(0);
}

void MainWindow::updatePhaseCodecPreview()
{
    if (scene == nullptr || phaseCodecTable == nullptr || phaseCodecStatusLabel == nullptr) {
        return;
    }

    const auto regions = scene->clockRegions();
    phaseCodecTiles.clear();
    phaseCodecRepeatGrid = {};
    phaseCodecTable->clear();
    phaseCodecTable->setRowCount(0);
    phaseCodecTable->setColumnCount(0);

    if (regions.isEmpty()) {
        clearPhaseCodecHighlight();
        phaseCodecStatusLabel->setText(tr("Choose a clock scheme or draw clock zones first."));
        return;
    }

    const auto *saved = mappedClockTemplate(regions);
    const bool automatic = phaseCodecModeComboBox && phaseCodecModeComboBox->currentData().toInt() == 0;
    const int phaseCount = automatic && saved ? static_cast<int>(saved->size()) : selectedPhaseCodecCount(regions);
    const int blockSize = phaseCount;
    phaseCodecBlockSize = blockSize;
    resizePhaseTable();

    int minGridX = std::numeric_limits<int>::max();
    int minGridY = std::numeric_limits<int>::max();
    int maxGridX = std::numeric_limits<int>::min();
    int maxGridY = std::numeric_limits<int>::min();

    struct RegionGridRecord {
        QPoint grid;
        int phase = 0;
    };
    QVector<RegionGridRecord> validRegions;
    validRegions.reserve(regions.size());

    for (const QCADScene::ClockRegionRecord &region : regions) {
        if (region.phase < 0) {
            continue;
        }
        if (region.phase >= phaseCount) {
            phaseCodecStatusLabel->setText(
                tr("Phase %1 is invalid in %2-phase mode")
                    .arg(region.phase)
                    .arg(phaseCount));
            clearPhaseCodecHighlight();
            return;
        }

        const QPoint grid = clockRegionGridCoord(region);
        minGridX = qMin(minGridX, grid.x());
        minGridY = qMin(minGridY, grid.y());
        maxGridX = qMax(maxGridX, grid.x());
        maxGridY = qMax(maxGridY, grid.y());
        validRegions.push_back({grid, region.phase});
    }

    if (validRegions.isEmpty()) {
        clearPhaseCodecHighlight();
        phaseCodecStatusLabel->setText(tr("Assign a phase to at least one clock zone first."));
        return;
    }

    phaseCodecOriginGrid = QPoint(minGridX, minGridY);

    // Test the unpadded zones. Encoding edge blocks first would introduce
    // zeroes along the right and bottom edges of a perfectly periodic grid.
    using namespace fcngraph::phase_codec;
    PhaseMatrix period;
    if (saved && static_cast<int>(saved->size()) == blockSize) {
        phaseCodecOriginGrid = GateLevelMapping::clockGridOrigin();
        period = *saved;
    } else {
        const int width = maxGridX - minGridX + 1, height = maxGridY - minGridY + 1;
        if (width >= blockSize && height >= blockSize && (width > blockSize || height > blockSize) &&
            qint64(width) * height == validRegions.size() && validRegions.size() == regions.size()) {
            period.assign(blockSize, std::vector<int>(blockSize, -1));
            for (const auto &region : std::as_const(validRegions)) {
                const QPoint pos = region.grid - phaseCodecOriginGrid;
                int &phase = period[pos.y() % blockSize][pos.x() % blockSize];
                if (phase >= 0 && phase != region.phase) {
                    period.clear();
                    break;
                }
                phase = region.phase;
            }
        }
    }
    const int gridWidth = maxGridX - phaseCodecOriginGrid.x() + 1;
    const int gridHeight = maxGridY - phaseCodecOriginGrid.y() + 1;
    try {
        std::vector<EncodedPhaseTile> encodedTiles;
        if (!period.empty()) {
            encodedTiles.push_back({0, 0, encodeMatrixToPackedHex(period, phaseCount, blockSize)});
            phaseCodecRepeatGrid = QSize(gridWidth, gridHeight);
        } else {
            std::map<PhaseCoord, int> phaseMap;
            for (const auto &region : std::as_const(validRegions)) {
                const QPoint pos = region.grid - phaseCodecOriginGrid;
                phaseMap[{static_cast<unsigned>(pos.x()), static_cast<unsigned>(pos.y())}] = region.phase;
            }
            encodedTiles = encodePhaseMapToTiles(phaseMap, phaseCount, blockSize, gridWidth, gridHeight);
        }

        const int tableColumns = period.empty() ? (gridWidth + blockSize - 1) / blockSize : 1;
        const int tableRows = period.empty() ? (gridHeight + blockSize - 1) / blockSize : 1;
        phaseCodecTable->setColumnCount(tableColumns);
        phaseCodecTable->setRowCount(tableRows);

        QStringList horizontalLabels;
        for (int column = 0; column < tableColumns; ++column) {
            horizontalLabels.push_back(tr("X%1").arg(column));
        }
        QStringList verticalLabels;
        for (int row = 0; row < tableRows; ++row) {
            verticalLabels.push_back(tr("Y%1").arg(row));
        }
        phaseCodecTable->setHorizontalHeaderLabels(horizontalLabels);
        phaseCodecTable->setVerticalHeaderLabels(verticalLabels);

        phaseCodecTiles.reserve(static_cast<int>(encodedTiles.size()));
        for (const auto &tile : encodedTiles) {
            PhaseCodecTilePreview preview;
            preview.tileX = tile.tileX;
            preview.tileY = tile.tileY;
            preview.hex = QString::fromStdString(tile.hex);
            const int previewIndex = phaseCodecTiles.size();
            phaseCodecTiles.push_back(preview);

            QString matrixText;
            const auto matrix = fcngraph::phase_codec::decodePackedHexToMatrix(
                tile.hex,
                phaseCount,
                blockSize
            );
            for (int row = 0; row < blockSize; ++row) {
                if (row > 0) {
                    matrixText += QLatin1Char('\n');
                }
                for (int column = 0; column < blockSize; ++column) {
                    if (column > 0) {
                        matrixText += QLatin1Char(' ');
                    }
                    matrixText += QString::number(matrix[static_cast<size_t>(row)]
                                                        [static_cast<size_t>(column)]);
                }
            }

            auto *item = new QTableWidgetItem(
                tr("0x%1\n%2").arg(preview.hex, matrixText)
            );
            item->setTextAlignment(Qt::AlignCenter);
            item->setData(Qt::UserRole, previewIndex);
            item->setToolTip(phaseBlockTip(preview.tileX, preview.tileY, blockSize));
            phaseCodecTable->setItem(static_cast<int>(preview.tileY),
                                     static_cast<int>(preview.tileX),
                                     item);
        }

        phaseCodecStatusLabel->setText(phaseBlockSummary(blockSize, phaseCodecTiles.size(), phaseCodecRepeatGrid));
        if (!phaseCodecDock->visibleRegion().isEmpty()) requestInspectorFit();
        if (phaseCodecShowAllButton != nullptr && phaseCodecShowAllButton->isChecked()) {
            highlightAllPhaseCodecTiles();
        } else {
            clearPhaseCodecHighlight();
        }
    } catch (const std::exception &ex) {
        clearPhaseCodecHighlight();
        phaseCodecStatusLabel->setText(tr("Encoding failed: %1").arg(ex.what()));
    }
}

void MainWindow::slotEncodeClockRegions()
{
    if (phaseCodecFloatWindow) {
        phaseCodecFloatWindow->show();
        phaseCodecFloatWindow->raise();
    } else {
        phaseCodecDock->show();
        phaseCodecDock->raise();
    }
    phaseCodecPreviewActive = true;
    updatePhaseCodecPreview();
}

void MainWindow::slotCancelPhaseCodecEncoding()
{
    phaseCodecPreviewActive = false;
    phaseCodecTiles.clear();
    phaseCodecRepeatGrid = {};
    if (phaseCodecShowAllButton != nullptr) {
        const QSignalBlocker blocker(phaseCodecShowAllButton);
        phaseCodecShowAllButton->setChecked(false);
    }
    clearPhaseCodecHighlight();
    if (phaseCodecTable != nullptr) {
        phaseCodecTable->clear();
        phaseCodecTable->setRowCount(0);
        phaseCodecTable->setColumnCount(0);
    }
    if (phaseCodecStatusLabel != nullptr) {
        phaseCodecStatusLabel->setText(tr("Encode clock phases to preview hex codes and phase matrices."));
    }
    if (customStatusBar != nullptr) {
        customStatusBar->addMessage(tr("Phase code preview cleared"));
    }
}

void MainWindow::slotPhaseCodecModeChanged(int idx)
{
    Q_UNUSED(idx);
    if (phaseCodecPreviewActive) {
        updatePhaseCodecPreview();
    }
    if (structure3DView && !structure3DView->visibleRegion().isEmpty()) {
        updateStructure3DView();
    }
}

void MainWindow::slotPhaseCodecTileActivated(int row, int column)
{
    if (phaseCodecTable == nullptr) {
        return;
    }
    QTableWidgetItem *item = phaseCodecTable->item(row, column);
    if (item == nullptr) {
        return;
    }

    bool ok = false;
    const int previewIndex = item->data(Qt::UserRole).toInt(&ok);
    if (!ok || previewIndex < 0 || previewIndex >= phaseCodecTiles.size()) {
        return;
    }
    if (phaseCodecShowAllButton != nullptr && phaseCodecShowAllButton->isChecked()) {
        const QSignalBlocker blocker(phaseCodecShowAllButton);
        phaseCodecShowAllButton->setChecked(false);
    }
    highlightPhaseCodecTile(phaseCodecTiles[previewIndex]);
}

QWidget* MainWindow::createCellWidget(const QString &text, CellType type, const QString &hint){
    int clockIdx = qMax(0, selectedClockPhase());
    QCADCellItem item(type);
    auto *button = new LibraryTile(text);
    button->setToolTip(hint);
    button->setIcon(QIcon(item.image(clockIdx)));
    buttonGroup->addButton(button, int(type));
    return button;
}

QAbstractButton* MainWindow::createClockSchemeWidget(const QString &text, const QString &image){
    auto *button = new LibraryTile(text);
    if (image.isEmpty()) {
        button->setIcon(clockPatternIcon(text));
    } else {
        // Keep command glyphs legible in both themes without changing the
        // clock patterns, which use the canvas's phase colours.
        UiScale::onChanged(button, [button, image] {
            auto symbol = QIcon(image).pixmap(128, 128);
            QPainter painter(&symbol);
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(symbol.rect(), UiScale::color(QColor("#344355")));
            painter.end();
            button->setIcon(QIcon(symbol));
        });
    }
    clockSchemeGroup->addButton(button);
    return button;
}


void MainWindow::updateLayerAndCellZValue()
{
    int num = layers.size();
    for(int i = 0; i < num; ++i)
    {
        auto itemGroup = layers[i];
        for(QGraphicsItem* item :itemGroup){
            item->setZValue(i);
            simon::layer_index(*static_cast<QCADCellItem *>(item)) = i;
        }
    }
}
void MainWindow::slotClockIndexChanged(int idx)
{
    Q_UNUSED(idx);
    const int phase = selectedClockPhase();
    scene->setCurrentClockIndex(phase);
    if (phase < 0) {
        return;
    }
    bool changed = false;
    for (auto *item : scene->selectedItems()) {
        if (auto *cell = qgraphicsitem_cast<QCADCellItem *>(item))
            changed |= scene->setCellPhase(cell, phase);
    }
    if (!changed) return;
    setDirty(true);
    pushUndoSnapshot();
}

void MainWindow::slotLayerActiveChanged(int idx){
    scene->setCurrentLayerIndex(idx);
}

void MainWindow::slotToggleClockGrid(bool on)
{
    if (!on && currentMode == EditMode::ClockScheme) selectModeButton->setChecked(true);
    if (scene != nullptr) {
        scene->setClockGridVisible(on);
    }
    if (customStatusBar != nullptr) {
        const auto message = on ? tr("Clock zones shown") : tr("Clock zones hidden");
        customStatusBar->addMessage(message);
    }
}

void MainWindow::setHighQualityMode(bool on)
{
    if (view != nullptr) {
        view->setHighQualityMode(on);
    }
    if (scene != nullptr) {
        scene->setHighQualityMode(on);
    }
}

void MainWindow::slotToggleHighQualityView(bool on)
{
    setHighQualityMode(on);
    if (customStatusBar)
        customStatusBar->addMessage(on ? tr("High-quality rendering enabled")
                                       : tr("High-quality rendering disabled"));
}

void MainWindow::viewModeChange() {
    if (selectModeButton->isChecked()) {
        setEditMode(EditMode::Select);
        scene->setEditMode(EditMode::Select);
    } else if (insertModeButton->isChecked()) {
        setEditMode(EditMode::Insert);
        scene->setEditMode(EditMode::Insert);
    } else if (dragModeButton->isChecked()) {
        setEditMode(EditMode::DragScene);
        scene->setEditMode(EditMode::DragScene);
    }
}

void MainWindow::setEditMode(EditMode mode) {
    if (workspace == Workspace::Mapped && (mode == EditMode::Insert) != (currentMode == EditMode::Insert))
        panelsNeedLayout = true;
    if (currentMode == EditMode::ClockScheme && mode != currentMode) {
        // Entering the tool alone does not change the applied preset.
        if (undoSnapshotIndex >= 0 && undoSnapshotIndex < undoSnapshots.size() &&
            clockSchemeGroup->checkedButton() == paintClockButton) {
            const int previous = undoSnapshots.at(undoSnapshotIndex).clockButtonId;
            clockSchemeGroup->setExclusive(false);
            for (auto *button : clockSchemeGroup->buttons())
                button->setChecked(clockSchemeGroup->id(button) == previous);
            clockSchemeGroup->setExclusive(true);
        }
        customStatusBar->addMessage(tr("Finished painting clock zones"));
    }
    currentMode = mode;
    updateTileTool();
    if (mode == EditMode::Insert || mode == EditMode::ClockScheme ||
        (mode == EditMode::DragScene && workspace == Workspace::Welcome))
        manualCanvas = true;
    refreshWorkspace();
    switch (mode) {
        case EditMode::Select:
            view->setDragMode(QGraphicsView::RubberBandDrag);
            view->setInteractive(true);  // 允许选择和移动item
            view->unsetCursor();
            break;
        case EditMode::Insert:
            view->setDragMode(QGraphicsView::NoDrag);
            view->setInteractive(true);  // 不允许交互，以便在鼠标点击时插入新item
            view->setCursor(placementCursor(view->devicePixelRatioF()));
            break;
        case EditMode::ClockScheme:
            view->setDragMode(QGraphicsView::NoDrag);
            view->setInteractive(true);
            view->setCursor(Qt::CrossCursor);
            break;
        case EditMode::DragScene:
            view->setDragMode(QGraphicsView::ScrollHandDrag);
            view->setInteractive(false);  // 允许拖动场景，但不允许选择或移动item
            view->setCursor(Qt::OpenHandCursor);
            break;
    }
}
void MainWindow::slotCellItemInserted(QCADCellItem *cellItem){
    const int idx = layerComboBox->currentIndex();
    if (!cellItem || idx < 0 || idx >= layers.size()) {
        delete cellItem;
        return;
    }
    const QPointF pos = cellItem->pos();
    const auto type = cellItem->getCellType();
    if (scene->usesFastCells()) {
        if (!scene->insertFastCell(cellItem, idx)) return;
        if (type == CellType::InputCell) refreshInputNames();
    } else {
        addCellToScene(cellItem, idx);
    }
    scene->forgetTileAt(idx, pos);
    // Show the committed cell on mouse-down, before the history and dock
    // updates. Qt still handles any displaced labels in its normal paint pass.
    if (type == CellType::NormalCell && view->isVisible()) {
        const QRectF site(pos.x() - GRID_SIZE / 2, pos.y() - GRID_SIZE / 2, GRID_SIZE, GRID_SIZE);
        const auto area = view->mapFromScene(site).boundingRect().adjusted(-1, -1, 1, 1);
        view->viewport()->repaint(area);
    }
    recordCellInsertion(idx);

    customStatusBar->addPlacementMessage(tr("Placed cell on layer %1 at (%2, %3)").arg(idx).arg(pos.x()).arg(pos.y()));
}


void MainWindow::slotCellItemInserted(QCADCellItem* cellItem, int layerIndex){
    addCellToScene(cellItem, layerIndex);
    if (cellItem) scene->forgetTileAt(layerIndex, cellItem->pos());
    setDirty(true); //这行代码很重要，否则操作的界面无法保存
    if (!isBatchUpdating) {
        pushUndoSnapshot();
    }

}

void MainWindow::ensureLayerExists(int layer)
{
    while (layer >= layers.size()) {
        const int nextLayer = layers.size();
        layerComboBox->AddItem(tr("New Layer %1").arg(nextLayer), true);
        layers.push_back(QVector<QGraphicsItem*>());
    }
}

void MainWindow::addCellToScene(QCADCellItem *cellItem, int layerIndex)
{
    if (cellItem == nullptr) {
        return;
    }
    ensureLayerExists(layerIndex);
    cellItem->setPos(simon::x(*cellItem), simon::y(*cellItem));
    cellItem->setZValue(layerIndex);
    cellItem->setVisible(true);
    layers[layerIndex].push_back(cellItem);
    scene->addItem(cellItem);
    if (!isBatchUpdating && !restoringSnapshot) scene->placeCellLabels(cellItem);
    if (cellItem->myCellType == CellType::InputCell) {
        inputname.append(cellItem->IOName);
        emit savedinputname(inputname);
    }
}

bool MainWindow::snapshotCellsEqual(const SnapshotCell &lhs, const SnapshotCell &rhs) const
{
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.layer == rhs.layer &&
           lhs.phase == rhs.phase && lhs.type == rhs.type && lhs.name == rhs.name &&
           lhs.importedCell == rhs.importedCell && lhs.labelShift == rhs.labelShift;
}

bool MainWindow::clockRegionsEqual(const QCADScene::ClockRegionRecord &lhs,
                                   const QCADScene::ClockRegionRecord &rhs) const
{
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.phase == rhs.phase;
}

bool MainWindow::snapshotsEqual(const DesignSnapshot &lhs, const DesignSnapshot &rhs) const
{
    // Active layer and visibility are view state, not edits.
    if (lhs.layerNames != rhs.layerNames ||
        lhs.declaredTiles != rhs.declaredTiles ||
        lhs.fastRender != rhs.fastRender ||
        lhs.fastCellsByLayer.size() != rhs.fastCellsByLayer.size() ||
        lhs.cellsByLayer.size() != rhs.cellsByLayer.size() ||
        lhs.clockRegions.size() != rhs.clockRegions.size()) {
        return false;
    }
    for (int layer = 0; layer < lhs.fastCellsByLayer.size(); ++layer) {
        const auto &a = lhs.fastCellsByLayer[layer];
        const auto &b = rhs.fastCellsByLayer[layer];
        if (a.size() != b.size()) return false;
        if (a.constData() == b.constData()) continue;
        for (int index = 0; index < a.size(); ++index) {
            const auto &u = a[index];
            const auto &v = b[index];
            if (u.x != v.x || u.y != v.y || u.layer != v.layer || u.phase != v.phase ||
                u.type != v.type || u.name != v.name || u.details != v.details) return false;
        }
    }
    for (int layer = 0; layer < lhs.cellsByLayer.size(); ++layer) {
        if (lhs.cellsByLayer[layer].size() != rhs.cellsByLayer[layer].size()) {
            return false;
        }
        for (int index = 0; index < lhs.cellsByLayer[layer].size(); ++index) {
            if (!snapshotCellsEqual(lhs.cellsByLayer[layer][index], rhs.cellsByLayer[layer][index])) {
                return false;
            }
        }
    }
    if (lhs.clockRegions.constData() == rhs.clockRegions.constData()) return true;
    for (int index = 0; index < lhs.clockRegions.size(); ++index) {
        if (!clockRegionsEqual(lhs.clockRegions[index], rhs.clockRegions[index])) {
            return false;
        }
    }
    return true;
}

MainWindow::DesignSnapshot MainWindow::captureDesignSnapshot(int insertedLayer) const
{
    // A single placement appends one record in export order. Qt shares the
    // other layers and the clock map with the preceding undo entry.
    const auto *previous = insertedLayer >= 0 && canAppendCellToSnapshot
        ? &undoSnapshots.at(undoSnapshotIndex) : nullptr;
    DesignSnapshot snapshot;
    snapshot.layerNames.reserve(layers.size());
    snapshot.layerVisible.reserve(layers.size());
    snapshot.activeLayer = layerComboBox->currentIndex();
    snapshot.cellsByLayer.resize(layers.size());
    if (scene) {
        // QVector shares unchanged mapped layers. Interactive proxies cover
        // only the visible, active layer and cannot represent a whole design.
        snapshot.fastCellsByLayer = scene->fastCellsByLayer();
        snapshot.declaredTiles = scene->declaredTiles;
        snapshot.fastRender = scene->usesFastCells();
    }

    for (int layer = 0; layer < layers.size(); ++layer) {
        const QStandardItem *layerItem = layerComboBox->GetItem(layer);
        snapshot.layerNames.push_back(layerItem != nullptr ? layerItem->text()
                                                           : tr("Layer %1").arg(layer));
        snapshot.layerVisible.push_back(!layerItem || layerItem->checkState() == Qt::Checked);
        auto &snapshotLayer = snapshot.cellsByLayer[layer];
        const int added = layer == insertedLayer && !snapshot.fastRender ? 1 : 0;
        if (previous && layer < previous->cellsByLayer.size() &&
            previous->cellsByLayer[layer].size() + added == layers[layer].size()) {
            snapshotLayer = previous->cellsByLayer[layer];
            if (!added) continue;
        }
        snapshotLayer.reserve(layers[layer].size());
        // Keep export order so undo does not reorder simulation input vectors.
        for (int i = snapshotLayer.size(); i < layers[layer].size(); ++i) {
            QGraphicsItem *item = layers[layer].at(i);
            if (item == nullptr || item->type() != QCADCellItem::Type) {
                continue;
            }
            const auto *cellItem = static_cast<const QCADCellItem *>(item);
            SnapshotCell cell;
            cell.x = simon::x(*cellItem);
            cell.y = simon::y(*cellItem);
            cell.importedCell = cellItem->importedCell;
            cell.labelShift = cellItem->labelShift();
            cell.layer = layer;
            cell.phase = qBound(0, simon::timezone(*cellItem), 3);
            cell.type = cellItem->getCellType();
            cell.name = QString::fromStdString(simon::name(*cellItem));
            snapshotLayer.push_back(cell);
        }
    }

    if (previous) {
        snapshot.clockRegions = previous->clockRegions;
        snapshot.insertedLayer = insertedLayer;
    }
    else if (scene) snapshot.clockRegions = scene->clockRegions();
    snapshot.clockButtonId = clockSchemeGroup->checkedId();
    snapshot.layoutClockScheme = layoutOptions.clockScheme;
    return snapshot;
}

void MainWindow::restoreDesignSnapshot(const DesignSnapshot &snapshot, bool markDirty)
{
    restoringSnapshot = true;
    scene->clearSelection();
    QSignalBlocker sceneSignals(scene);
    scene->clearFastRender();

    // Keep the user's current view unless undo is changing the layer list.
    const bool sameLayers = layerComboBox->GetNumRows() == snapshot.layerNames.size();
    const int activeLayer = sameLayers ? layerComboBox->currentIndex() : snapshot.activeLayer;
    auto visible = snapshot.layerVisible;
    if (sameLayers) {
        for (int layer = 0; layer < visible.size(); ++layer)
            visible[layer] = layerComboBox->GetItem(layer)->checkState() == Qt::Checked;
    }

    for (auto &layer : layers) qDeleteAll(layer);
    layers.clear();
    inputname.clear();

    {
        QSignalBlocker blocker(layerComboBox);
        while (layerComboBox->GetNumRows() > 0) {
            layerComboBox->RemoveItem(layerComboBox->GetNumRows() - 1);
        }
        for (int layer = 0; layer < snapshot.layerNames.size(); ++layer) {
            layerComboBox->AddItem(snapshot.layerNames[layer], visible.value(layer, true));
            layers.push_back(QVector<QGraphicsItem*>());
        }
    }

    if (layers.isEmpty()) {
        layerComboBox->AddItem(QStringLiteral("Main Cell Layer"), true);
        layers.push_back(QVector<QGraphicsItem*>());
    }

    const int current = qBound(0, activeLayer, layerComboBox->GetNumRows() - 1);
    layerComboBox->setCurrentIndex(current);
    scene->setCurrentLayerIndex(current);
    {
        // Publish the input list only once the entire design is back.
        const QSignalBlocker inputSignals(this);
        for (int layer = 0; layer < snapshot.cellsByLayer.size(); ++layer) {
            ensureLayerExists(layer);
            for (const SnapshotCell &cell : snapshot.cellsByLayer[layer]) {
                auto *cellItem = new QCADCellItem(cell.x, cell.y, layer, cell.phase, cell.type,
                                                  cell.name, cell.importedCell);
                cellItem->setLabelShift(cell.labelShift);
                addCellToScene(cellItem, layer);
                cellItem->setVisible(visible.value(layer, true));
            }
            if (layer < snapshot.fastCellsByLayer.size()) {
                for (const auto &cell : snapshot.fastCellsByLayer[layer])
                    if (cell.type == CellType::InputCell) inputname.append(cell.name);
            }
        }
    }

    if (snapshot.fastRender) {
        scene->clearPhaseRecord();
        scene->beginFastRenderBuild(snapshot.fastCellsByLayer.size());
        for (int layer = 0; layer < visible.size(); ++layer)
            scene->setFastLayerVisible(layer, visible[layer]);
        scene->replaceFastCells(snapshot.fastCellsByLayer);
        scene->replaceFastClockRegions(snapshot.clockRegions);
    } else {
        for (int layer = 0; layer < visible.size(); ++layer)
            scene->setFastLayerVisible(layer, visible[layer]);
        scene->restoreClockRegions(snapshot.clockRegions);
    }
    scene->declaredTiles = snapshot.declaredTiles;
    // Restore the preset without clicking its tool, which would regenerate the
    // entire grid. Keep an active custom placement tool available for editing.
    if (currentMode != EditMode::ClockScheme && clockSchemeGroup->checkedId() != snapshot.clockButtonId) {
        clockSchemeGroup->setExclusive(false);
        for (auto *button : clockSchemeGroup->buttons())
            button->setChecked(clockSchemeGroup->id(button) == snapshot.clockButtonId);
        clockSchemeGroup->setExclusive(true);
        layoutOptions.clockScheme = snapshot.layoutClockScheme;
    }
    scene->placeCellLabels();
    sceneSignals.unblock();
    scene->notifyClockRegionsChanged();
    emit savedinputname(inputname);

    restoringSnapshot = false;
    if (markDirty) {
        setDirty(true);
    }
}

void MainWindow::resetUndoHistory()
{
    canAppendCellToSnapshot = false;
    undoSnapshots.clear();
    savedSnapshotIndex = isWindowModified() ? -1 : 0;
    undoSnapshotIndex = -1;
    pushUndoSnapshot();
}

void MainWindow::recordCellInsertion(int layer)
{
    if (canAppendCellToSnapshot && !isBatchUpdating && !restoringSnapshot &&
        !ioContractionPreviewActive && refreshCellCount()) {
        view->setEmptyStateVisible(false);
        markDesignModified();
        appendUndoSnapshot(captureDesignSnapshot(layer));
        return;
    }
    setDirty(true);
    if (!isBatchUpdating) pushUndoSnapshot();
}

void MainWindow::pushUndoSnapshot()
{
    if (restoringSnapshot || scene == nullptr || layerComboBox == nullptr) {
        return;
    }

    const DesignSnapshot snapshot = captureDesignSnapshot();
    if (undoSnapshotIndex >= 0 && undoSnapshotIndex < undoSnapshots.size() &&
        snapshotsEqual(undoSnapshots[undoSnapshotIndex], snapshot)) {
        updateEditActions();
        return;
    }

    appendUndoSnapshot(snapshot);
}

void MainWindow::appendUndoSnapshot(const DesignSnapshot &snapshot)
{
    if (savedSnapshotIndex > undoSnapshotIndex && undoSnapshotIndex >= 0) savedSnapshotIndex = -1;
    while (undoSnapshots.size() > undoSnapshotIndex + 1) {
        undoSnapshots.removeLast();
    }
    undoSnapshots.push_back(snapshot);
    if (undoSnapshots.size() > 100) {
        undoSnapshots.removeFirst();
        if (savedSnapshotIndex >= 0) --savedSnapshotIndex;
    }
    undoSnapshotIndex = undoSnapshots.size() - 1;
    canAppendCellToSnapshot = true;
    updateEditActions();
}

// Undo a simple wire-cell placement without rebuilding the circuit or its
// clocks. Keep the full restore path for ports, layer edits and clock changes.
bool MainWindow::restoreCellInsertion(const DesignSnapshot &before, const DesignSnapshot &after, bool undo)
{
    // A drag can move a graphics item before mouse release commits its
    // coordinates. Restore that transient position from the snapshot too.
    if (scene->mouseGrabberItem()) return false;
    const int layer = after.insertedLayer;
    if (layer < 0 || layer >= layers.size() || layer != layerComboBox->currentIndex() ||
        before.fastRender != after.fastRender || after.fastRender != scene->usesFastCells() ||
        before.layerNames != after.layerNames || before.clockButtonId != after.clockButtonId ||
        before.layoutClockScheme != after.layoutClockScheme || !scene->isFastLayerVisible(layer)) return false;

    const auto apply = [&](const auto &oldCells, const auto &newCells) {
        if (newCells.size() != oldCells.size() + 1) return false;
        const auto &cell = newCells.last();
        if (cell.type != CellType::NormalCell || !cell.name.isEmpty()) return false;
        const int expected = undo ? newCells.size() : oldCells.size();
        if (after.fastRender) {
            const auto &records = scene->fastCellsByLayer();
            if (layer >= records.size() || records.at(layer).size() != expected) return false;
        } else {
            if (layers.at(layer).size() != expected) return false;
            if (undo && layers.at(layer).last()->data(QCADScene::DisplacedLabelRole).toBool()) return false;
        }
        scene->clearSelection();
        if (undo) {
            if (after.fastRender) return scene->undoFastInsertion(layer, before.fastCellsByLayer.at(layer));
            delete layers[layer].takeLast();
        } else {
            auto *item = new QCADCellItem(cell.x, cell.y, layer, cell.phase, cell.type, cell.name);
            if (after.fastRender) return scene->insertFastCell(item, layer);
            addCellToScene(item, layer);
        }
        return true;
    };
    if (after.fastRender) {
        if (layer >= before.fastCellsByLayer.size() || layer >= after.fastCellsByLayer.size()) return false;
        const auto &added = after.fastCellsByLayer.at(layer);
        if (!added.isEmpty() && added.last().details) return false;
        return apply(before.fastCellsByLayer.at(layer), after.fastCellsByLayer.at(layer));
    }
    if (layer >= before.cellsByLayer.size() || layer >= after.cellsByLayer.size()) return false;
    const auto &added = after.cellsByLayer.at(layer);
    if (!added.isEmpty() && added.last().importedCell) return false;
    return apply(before.cellsByLayer.at(layer), after.cellsByLayer.at(layer));
}

void MainWindow::stepHistory(int direction)
{
    const int next = undoSnapshotIndex + direction;
    if (undoSnapshotIndex < 0 || next < 0 || next >= undoSnapshots.size()) return;
    const int earlier = qMin(next, undoSnapshotIndex);
    undoSnapshotIndex = next;
    if (restoreCellInsertion(undoSnapshots.at(earlier), undoSnapshots.at(earlier + 1), direction < 0)) {
        scene->declaredTiles = undoSnapshots.at(next).declaredTiles;
        markDesignModified();
        if (!refreshCellCount()) refreshLayoutInfoPanel();
        view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
    } else {
        restoreDesignSnapshot(undoSnapshots.at(next), true);
    }
    if (next == savedSnapshotIndex) setDirty(false);
    canAppendCellToSnapshot = true;
    updateEditActions();
}

void MainWindow::slotUndo()
{
    if (editingSource()) return verilogSourceEditor->undo();
    stepHistory(-1);
}

void MainWindow::slotRedo()
{
    if (editingSource()) return verilogSourceEditor->redo();
    stepHistory(1);
}

void MainWindow::checkCellInserted(QVector<QVector<QGraphicsItem*>> &_layers, QCADCellItem* cellItem, int cell_layer, int x_coord, int y_coord)
{
    if (cell_layer < 0 || cell_layer >= _layers.size()) {  
        delete cellItem;
        return;  
    } 

    if (isBatchUpdating) {
        if (cell_layer >= batchOccupiedByLayer.size()) {
            batchOccupiedByLayer.resize(cell_layer + 1);
        }
        const quint64 key = packSceneCoord(x_coord, y_coord);
        if (batchOccupiedByLayer[cell_layer].contains(key)) {
            delete cellItem;
            return;
        }
        batchOccupiedByLayer[cell_layer].insert(key);
        slotCellItemInserted(cellItem, cell_layer);
        return;
    }

    for (QGraphicsItem* item : layers[cell_layer]) {  
        // 检查坐标是否匹配  
        if (item->x() == x_coord && item->y() == y_coord) {  
            delete cellItem;
            return; // 找到存在的cell
        }  
    }
    slotCellItemInserted(cellItem, cell_layer);
}
