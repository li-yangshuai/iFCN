#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WindowMenuBar.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include <QApplication>
#include <QDialog>
#include <QCloseEvent>
#include <QPlainTextEdit>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QScreen>
#include <QMenuBar>
#include <QTabBar>
#include "ui/UiScale.h"
#include <QSize>
#include <QTimer>
#include <QWindow>

namespace {
const QScreen *screenForWidget(const QWidget *widget)
{
    if (widget != nullptr) {
        const QWidget *topLevel = widget->window();
        if (topLevel != nullptr && topLevel->windowHandle() != nullptr
            && topLevel->windowHandle()->screen() != nullptr) {
            return topLevel->windowHandle()->screen();
        }
    }
    return qApp != nullptr ? qApp->primaryScreen() : nullptr;
}

QSize initialMainWindowSize(const QScreen *screen)
{
    const QSize available = screen ? screen->availableGeometry().size() : QSize(1440, 900);
    // Avoid losing an extra panel's worth of space on a small laptop.
    if (available.width() <= 1024 || available.height() <= 640)
        return available - QSize(8, 12);
    return QSize(qMin(UiScale::px(1560), qRound(available.width() * 0.90)),
                 qMin(UiScale::px(980), qRound(available.height() * 0.88)));
}

void centerWindowOnScreen(QWidget *window, const QScreen *screen)
{
    if (window == nullptr || screen == nullptr) {
        return;
    }

    const QRect available = screen->availableGeometry();
    QRect target(QPoint(0, 0), window->size());
    target.moveCenter(available.center());
    window->move(target.topLeft());
}

} // namespace

TabbedMainWindow::TabbedMainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(tr("iFCN — FCN/QCA Layout Designer"));
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    setMenuBar(new WindowMenuBar(this));
#endif
    auto *logo = new QLabel(menuBar());
    logo->setObjectName("applicationLogo");
    logo->setAlignment(Qt::AlignCenter);
    logo->setAttribute(Qt::WA_TransparentForMouseEvents);
    logo->setAccessibleName("iFCN");
    menuBar()->setCornerWidget(logo, Qt::TopLeftCorner);
    tabWidget = new QTabWidget(this);
    tabWidget->setMovable(true);
    tabWidget->setElideMode(Qt::ElideMiddle);
    tabWidget->setUsesScrollButtons(true);
    tabWidget->setObjectName("editorTabs");
    connect(tabWidget, &QTabWidget::currentChanged, this, [this](int) {
        menuBar()->clear();
        auto *editor = qobject_cast<MainWindow *>(tabWidget->currentWidget());
        if (editor) menuBar()->addActions(editor->menuBar()->actions());
    });
    tabWidget->setTabsClosable(true);
    tabWidget->setDocumentMode(true);
    tabWidget->setAcceptDrops(true);
    tabWidget->installEventFilter(this);
    setCentralWidget(tabWidget);
    setAcceptDrops(true);
    qApp->installEventFilter(this);

    connect(tabWidget, &QTabWidget::tabCloseRequested, this, [this](int index) {
        QWidget *w = tabWidget->widget(index);
        auto *editor = qobject_cast<MainWindow *>(w);
        if (editor != nullptr && !editor->close()) {
            return;
        }
        tabWidget->removeTab(index);
        w->deleteLater();
        if (tabWidget->count() == 0) {
            openNewTab();
        }
    });

    openNewTab();

    const QScreen *targetScreen = screenForWidget(this);
    const QSize initialSize = initialMainWindowSize(targetScreen);
    resize(initialSize);
    setMinimumSize(qMin(480, initialSize.width()), qMin(320, initialSize.height()));
    centerWindowOnScreen(this, targetScreen);
    UiScale::onChanged(this, [this] { updateWindowFont(); });
}

void TabbedMainWindow::updateWindowFont()
{
    const int scale = UiScale::workspacePercent(size());
    const auto text = UiScale::uiFont(scale);
    const bool compact = scale != UiScale::percent() || width() < 900 || height() < 550;
    auto *logo = qobject_cast<QLabel *>(menuBar()->cornerWidget(Qt::TopLeftCorner));
    const int side = UiScale::px(compact ? 15 : 18, scale);
    const int height = UiScale::px(compact ? 23 : 32, scale);
    const QSize logoSlot(UiScale::px(compact ? 22 : 28, scale), height);
    if (logo && logo->size() != logoSlot) {
        logo->setFixedSize(logoSlot);
        logo->setPixmap(QIcon(":/icons/ifcn-small.png").pixmap(QSize(side, side)));
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    static_cast<WindowMenuBar *>(menuBar())->fitControls(height, scale);
#endif
    const int vertical = qMax(2, (height - QFontMetrics(text).height()) / 2);
    const int horizontal = UiScale::px(width() < 540 ? 2 : width() < 700 ? 5 : 10, scale);
    const auto menuStyle = QStringLiteral("QMenuBar::item { padding: %1px %2px; }")
                               .arg(vertical).arg(horizontal);
    const auto tabStyle = compact ? UiScale::style(
        "QTabBar::tab { padding: 5px 12px; }"
        "QTabBar::close-button { width: 14px; height: 14px; }", scale) : QString();
    if (menuBar()->styleSheet() != menuStyle) menuBar()->setStyleSheet(menuStyle);
    if (tabWidget->tabBar()->styleSheet() != tabStyle) tabWidget->tabBar()->setStyleSheet(tabStyle);
    if (font() != text) setFont(text);
    // Qt's stylesheet style can keep a widget's application font even when
    // its parent changes font. Size the two controls outside the editor too.
    if (menuBar()->font() != text) menuBar()->setFont(text);
    if (tabWidget->tabBar()->font() != text) tabWidget->tabBar()->setFont(text);
}

void TabbedMainWindow::resizeEvent(QResizeEvent *event)
{
    updateWindowFont();
    QMainWindow::resizeEvent(event);
}

TabbedMainWindow::~TabbedMainWindow()
{
    if (qApp != nullptr) {
        qApp->removeEventFilter(this);
    }
}

void TabbedMainWindow::closeEvent(QCloseEvent *event)
{
    // Closing the host does not dispatch close events to its tab pages.
    for (int index = 0; index < tabWidget->count(); ++index) {
        auto *editor = qobject_cast<MainWindow *>(tabWidget->widget(index));
        if (!editor || (!editor->isWindowModified() &&
            !editor->verilogSourceEditor->document()->isModified())) continue;
        tabWidget->setCurrentIndex(index);
        if (!editor->maybeSave()) {
            event->ignore();
            return;
        }
    }
    QMainWindow::closeEvent(event);
}

bool TabbedMainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == tabWidget && event != nullptr) {
        switch (event->type()) {
            case QEvent::DragEnter: {
                auto *dragEvent = static_cast<QDragEnterEvent *>(event);
                if (!DesignFile::firstSupportedDrop(dragEvent->mimeData()).isEmpty()) {
                    dragEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            case QEvent::DragMove: {
                auto *dragEvent = static_cast<QDragMoveEvent *>(event);
                if (!DesignFile::firstSupportedDrop(dragEvent->mimeData()).isEmpty()) {
                    dragEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            case QEvent::Drop: {
                auto *dropEvent = static_cast<QDropEvent *>(event);
                const QString fileName = DesignFile::firstSupportedDrop(dropEvent->mimeData());
                if (!fileName.isEmpty()) {
                    openFileInNewTab(fileName);
                    dropEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            default:
                break;
        }
    }

    if (event != nullptr && event->type() == QEvent::Show) {
        auto *popup = qobject_cast<QWidget *>(watched);
        if (shouldCenterPopupWidget(popup)) {
            scheduleCenterPopupWidget(popup);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void TabbedMainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event != nullptr && !DesignFile::firstSupportedDrop(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dragEnterEvent(event);
}

void TabbedMainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event != nullptr && !DesignFile::firstSupportedDrop(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dragMoveEvent(event);
}

void TabbedMainWindow::dropEvent(QDropEvent *event)
{
    const QString fileName = event != nullptr
        ? DesignFile::firstSupportedDrop(event->mimeData())
        : QString();
    if (!fileName.isEmpty()) {
        openFileInNewTab(fileName);
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dropEvent(event);
}

bool TabbedMainWindow::shouldCenterPopupWidget(QWidget *popup) const
{
    if (popup == nullptr || !popup->isWindow() || popup == this) {
        return false;
    }

    if (qobject_cast<QDialog *>(popup) != nullptr) {
        return true;
    }

    return popup->inherits("WaveformWindow") || popup->inherits("Typewindow");
}

void TabbedMainWindow::scheduleCenterPopupWidget(QWidget *popup) const
{
    QPointer<QWidget> guardedPopup(popup);
    const auto centerIfVisible = [this, guardedPopup]() {
        if (guardedPopup != nullptr && guardedPopup->isVisible()) {
            centerPopupWidget(guardedPopup);
        }
    };

    QTimer::singleShot(0, this, centerIfVisible);
    QTimer::singleShot(50, this, centerIfVisible);
    QTimer::singleShot(150, this, centerIfVisible);
}

void TabbedMainWindow::centerPopupWidget(QWidget *popup) const
{
    if (popup == nullptr) {
        return;
    }

    const QRect hostRect = isVisible() ? frameGeometry() : geometry();
    const QSize popupSize = popup->frameGeometry().isValid()
        ? popup->frameGeometry().size()
        : popup->sizeHint();
    QPoint topLeft(hostRect.center().x() - popupSize.width() / 2,
                   hostRect.center().y() - popupSize.height() / 2);

    const QScreen *screen = screenForWidget(this);
    if (screen != nullptr) {
        const QRect available = screen->availableGeometry();
        topLeft.setX(qBound(available.left(), topLeft.x(), available.right() - popupSize.width() + 1));
        topLeft.setY(qBound(available.top(), topLeft.y(), available.bottom() - popupSize.height() + 1));
    }
    popup->move(topLeft);
}

MainWindow *TabbedMainWindow::addEditorTab(const QString &title)
{
    MainWindow *editor = new MainWindow(tabWidget);
    editor->disableStartupRestore();
    editor->setTabHost(this);
    editor->menuBar()->hide();

    int idx = tabWidget->addTab(editor, title);
    tabWidget->setCurrentIndex(idx);

    connect(editor, &MainWindow::savedname, this, [this, editor](const QString &fileName) {
        updateTabTitle(editor, fileName);
    });

    return editor;
}

void TabbedMainWindow::openNewTab()
{
    addEditorTab(tr("Untitled"));
}

MainWindow *TabbedMainWindow::openFileInNewTab(const QString &fileName, bool forceGateLevelMapping)
{
    if (DesignFile::isVerilog(fileName)) {
        const auto source = DesignFile::readVerilog(this, fileName);
        return source ? openVerilogSourceInNewTab(*source, QFileInfo(fileName).absoluteFilePath())
                      : nullptr;
    }

    MainWindow *editor = addEditorTab(tr("Untitled"));
    if (forceGateLevelMapping && QFileInfo(fileName).suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0) {
        editor->mapIfcnFile(fileName);
    } else {
        editor->loadFile(fileName);
    }
    updateTabTitle(editor, fileName);
    return editor;
}

MainWindow *TabbedMainWindow::openVerilogSourceInNewTab(const QString &sourceText,
                                                        const QString &sourcePath)
{
    const QString sourceName = QFileInfo(sourcePath).fileName();
    MainWindow *editor = addEditorTab(sourceName.isEmpty()
        ? tr("Verilog Source")
        : sourceName);
    editor->setVerilogSourceContent(sourceText, sourcePath);
    return editor;
}

void TabbedMainWindow::updateTabTitle(MainWindow *editor, const QString &fileName)
{
    int idx = tabWidget->indexOf(editor);
    if (idx < 0) {
        return;
    }
    QString title = fileName.isEmpty() ? tr("Untitled") : QFileInfo(fileName).fileName();
    tabWidget->setTabText(idx, title);
}
