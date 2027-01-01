#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WindowMenuBar.h"
#include "ui/molecular/MolecularEditor.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/mainwindow/DesignHome.h"
#include "ui/widgets/PreviewSelector.h"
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
#include <QShortcut>
#include <QMenu>
#include <QMenuBar>
#include <QStyle>
#include <QSysInfo>
#include <QMouseEvent>
#include <QTabBar>
#include "ui/UiScale.h"
#include <QSize>
#include <QTimer>
#include <QWindow>

namespace {
void fitMenus(QMenuBar *bar, QMainWindow *editor, int width, int padding)
{
    const auto actions = editor ? editor->menuBar()->actions() : QList<QAction *>{};
    auto visible = actions;
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    // Leave room for the window buttons. The native Qt overflow control
    // can end up underneath them in a very narrow frameless window.
    const int spacing = bar->style()->pixelMetric(QStyle::PM_MenuBarItemSpacing, nullptr, bar);
    int room = width - bar->cornerWidget(Qt::TopLeftCorner)->width() - 16;
    if (const auto *controls = bar->cornerWidget(Qt::TopRightCorner))
        room -= controls->width();
    const auto itemWidth = [&](const QString &title) {
        return bar->fontMetrics().size(Qt::TextShowMnemonic, title).width() + 2 * padding + spacing;
    };
    for (auto *action : actions) room -= itemWidth(action->text());
    auto *more = bar->findChild<QMenu *>("menuOverflow", Qt::FindDirectChildrenOnly);
    if (room < 0 && !actions.isEmpty()) {
        if (!more) {
            more = new QMenu(QObject::tr("More"), bar);
            more->setObjectName("menuOverflow");
        }
        if (more->font() != bar->font()) more->setFont(bar->font());
        room -= itemWidth(more->title());
        while (room < 0 && !visible.isEmpty()) room += itemWidth(visible.takeLast()->text());
        auto hidden = actions.mid(visible.size());
        if (more->actions() != hidden) {
            more->clear();
            more->addActions(hidden);
        }
        visible.append(more->menuAction());
    } else if (more && !more->isEmpty()) {
        more->clear();
    }
#else
    Q_UNUSED(width)
    Q_UNUSED(padding)
#endif
    if (bar->actions() == visible) return;
    bar->clear();
    bar->addActions(visible);
}

class DocumentTabs final : public QTabBar {
public:
    using QTabBar::QTabBar;

protected:
    QSize minimumTabSizeHint(int index) const override
    {
        // Prefer scrolling over reducing every short filename to a few letters.
        QSize size = tabSizeHint(index);
        size.setWidth(qMin(size.width(), fontMetrics().height() * 9));
        return size;
    }
};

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

TabbedMainWindow::TabbedMainWindow(InitialPage page, QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(tr("iFCN — FCN and MolFCN"));
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    // With a frameless X11 window, WSLg can include an invisible shadow in
    // the maximized image but omit it from mouse coordinates. A normal Qt
    // frame keeps the client origin and the displayed content aligned.
    if (!WindowMenuBar::needsNativeFrame(QGuiApplication::platformName(), QSysInfo::kernelVersion()))
        setMenuBar(new WindowMenuBar(this));
#endif
    auto *logo = new QLabel(menuBar());
    logo->setObjectName("applicationLogo");
    logo->setAlignment(Qt::AlignCenter);
    logo->setAttribute(Qt::WA_TransparentForMouseEvents);
    logo->setAccessibleName("iFCN");
    menuBar()->setCornerWidget(logo, Qt::TopLeftCorner);
    editors = new QStackedWidget(this);
    setCentralWidget(editors);
    // Keep one tab bar across documents so a drag keeps its mouse grab
    // even when the active page has different panels or splitter widths.
    documentTabs = new DocumentTabs(this);
    documentTabs->setObjectName("editorTabs");
    documentTabs->setMovable(true);
    documentTabs->setExpanding(false);
    documentTabs->setElideMode(Qt::ElideMiddle);
    documentTabs->setUsesScrollButtons(true);
    documentTabs->setTabsClosable(true);
    documentTabs->setDocumentMode(true);
    documentTabs->setDrawBase(false);
    connect(documentTabs, &QTabBar::currentChanged, this, [this](int index) {
        if (auto *editor = editorAt(index)) editors->setCurrentWidget(editor);
    });
    connect(editors, &QStackedWidget::currentChanged, this, [this](int) {
        if (auto *editor = qobject_cast<QMainWindow *>(editors->currentWidget())) {
            documentTabs->setCurrentIndex(tabIndex(editor));
            if (qobject_cast<DesignHome *>(editor))
                setWindowTitle(tr("iFCN — FCN and MolFCN"));
            else if (qobject_cast<Array32Editor *>(editor))
                setWindowTitle(tr("iFCN — MolFCN FPGA Designer"));
            else
                setWindowTitle(qobject_cast<MolecularEditor *>(editor)
                                   ? tr("iFCN — MolFCN Layout Designer")
                                   : tr("iFCN — FCN/QCA Layout Designer"));
        }
        updateWindowFont();
    });
    for (int step : {-1, 1}) {
        auto *shortcut = new QShortcut(step > 0 ? QKeySequence("Ctrl+Tab") : QKeySequence("Ctrl+Shift+Tab"), this);
        connect(shortcut, &QShortcut::activated, this, [this, step] {
            const int count = documentTabs->count();
            if (count > 1)
                documentTabs->setCurrentIndex((documentTabs->currentIndex() + step + count) % count);
        });
    }
    editors->setAcceptDrops(true);
    documentTabs->setAcceptDrops(true);
    setAcceptDrops(true);
    qApp->installEventFilter(this);

    connect(documentTabs, &QTabBar::tabCloseRequested, this, [this](int index) {
        auto *editor = editorAt(index);
        if (!editor || !editor->close()) return;
        documentTabs->removeTab(index);
        editors->removeWidget(editor);
        editor->deleteLater();
        if (!documentTabs->count()) openHome();
    });

    if (page == InitialPage::Home) openHome();
    else openNewTab();

    const QScreen *targetScreen = screenForWidget(this);
    const QSize initialSize = initialMainWindowSize(targetScreen);
    resize(initialSize);
    setMinimumSize(qMin(480, initialSize.width()), qMin(320, initialSize.height()));
    centerWindowOnScreen(this, targetScreen);
    UiScale::onChanged(this, [this] { updateWindowFont(); });
    UiScale::onLanguageChanged(this, [this] { updateWindowFont(); });
}

QMainWindow *TabbedMainWindow::editorAt(int index) const
{
    return documentTabs->tabData(index).value<QMainWindow *>();
}

int TabbedMainWindow::tabIndex(QMainWindow *editor) const
{
    for (int index = 0; index < documentTabs->count(); ++index)
        if (editorAt(index) == editor) return index;
    return -1;
}

void TabbedMainWindow::alignDocumentTabs()
{
    auto *editor = qobject_cast<QMainWindow *>(editors->currentWidget());
    if (!editor) return;
    QWidget *view = nullptr;
    const int height = documentTabs->sizeHint().height();
    if (auto *qca = qobject_cast<MainWindow *>(editor)) {
        qca->view->setDocumentTabHeight(height);
        view = qca->view;
    } else {
        if (auto *mol = qobject_cast<MolecularPage *>(editor)) view = mol->tabSlot();
        if (auto *home = qobject_cast<DesignHome *>(editor)) view = home->tabSlot();
        if (view && view->height() != height) view->setFixedHeight(height);
    }
    if (!view) return;
    // Moving the bar between press and release turns a click into a drag
    // when the two documents have different side panels.
    if (tabPressed) return;
    const auto origin = view->mapTo(this, QPoint());
    auto *preview = view->findChild<PreviewSelector *>(QString(), Qt::FindDirectChildrenOnly);
    const int reserved = preview ? preview->fitToTabRow(height, documentTabs->font()) : 0;
    documentTabs->setGeometry(QRect(origin, QSize(view->width() - reserved, height)));
    documentTabs->raise();
}

void TabbedMainWindow::updateWindowFont()
{
    const int scale = UiScale::workspacePercent(size());
    const auto text = UiScale::workspaceFont(scale);
    auto *editor = qobject_cast<QMainWindow *>(editors->currentWidget());
    auto menuText = text;
    if (qobject_cast<DesignHome *>(editor))
        menuText.setPixelSize(text.pixelSize() - 1);
    const bool compact = scale != UiScale::percent() || width() < 900 || height() < 550;
    auto *logo = qobject_cast<QLabel *>(menuBar()->cornerWidget(Qt::TopLeftCorner));
    const int side = UiScale::px(compact ? 18 : 22, scale);
    const int textHeight = QFontMetrics(menuText).height();
    const int height = qMax(textHeight + 4, UiScale::px(compact ? 22 : 28, scale));
    const QSize logoSlot(UiScale::px(compact ? 22 : 28, scale), height);
    if (logo && logo->size() != logoSlot) {
        logo->setFixedSize(logoSlot);
        logo->setPixmap(QIcon(":/icons/ifcn-small.png").pixmap(QSize(side, side)));
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    if (auto *caption = dynamic_cast<WindowMenuBar *>(menuBar()))
        caption->fitControls(height, scale);
#endif
    const int vertical = (height - textHeight) / 2;
    const int horizontal = UiScale::px(width() < 540 ? 2 : width() < 700 ? 5 : 10, scale);
    auto menuStyle = QStringLiteral("QMenuBar::item { padding: %1px %2px; }")
                         .arg(vertical).arg(horizontal);
    if (width() < 540) menuStyle += QStringLiteral("QMenuBar { spacing: 1px; padding: 0 2px; }");
    const auto tabStyle = UiScale::style(
        "QTabBar::tab { padding: 4px 12px; }"
        "QTabBar::close-button { width: 14px; height: 14px; }", scale);
    if (menuBar()->styleSheet() != menuStyle) menuBar()->setStyleSheet(menuStyle);
    if (documentTabs->styleSheet() != tabStyle) documentTabs->setStyleSheet(tabStyle);
    if (font() != text) setFont(text);
    // Qt's stylesheet style can keep a widget's application font even when
    // its parent changes font. Size the two controls outside the editor too.
    if (menuBar()->font() != menuText) menuBar()->setFont(menuText);
    fitMenus(menuBar(), editor, width(), horizontal);
    if (documentTabs->font() != text) documentTabs->setFont(text);
    alignDocumentTabs();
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
    for (int index = 0; index < documentTabs->count(); ++index) {
        auto *page = editorAt(index);
        if (auto *mol = qobject_cast<MolecularPage *>(page)) {
            if (mol->isWindowModified()) documentTabs->setCurrentIndex(index);
            if (!mol->maybeSave()) {
                event->ignore();
                return;
            }
            continue;
        }
        auto *editor = qobject_cast<MainWindow *>(page);
        if (!editor || (!editor->isWindowModified() && !editor->hasModifiedVectors() &&
            !editor->verilogSourceEditor->document()->isModified())) continue;
        documentTabs->setCurrentIndex(index);
        if (!editor->maybeSave()) {
            event->ignore();
            return;
        }
    }
    // A later tab may veto the close. Keep all jobs alive until every
    // document has accepted it. Hiding to the tray bypasses this handler.
    for (int index = 0; index < documentTabs->count(); ++index) {
        if (auto *editor = qobject_cast<MainWindow *>(editorAt(index)))
            editor->layoutHandler()->cancelLarge2DDWave();
    }
    QMainWindow::closeEvent(event);
}

bool TabbedMainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == documentTabs && event) {
        if (event->type() == QEvent::MouseButtonPress)
            tabPressed = static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
        if (tabPressed && (event->type() == QEvent::MouseButtonRelease ||
                           event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide)) {
            tabPressed = false;
            QTimer::singleShot(0, this, &TabbedMainWindow::alignDocumentTabs);
        }
    }
    if (event && (event->type() == QEvent::Move || event->type() == QEvent::Resize ||
                  event->type() == QEvent::Show)) {
        auto *editor = qobject_cast<MainWindow *>(editors->currentWidget());
        auto *mol = qobject_cast<MolecularPage *>(editors->currentWidget());
        auto *home = qobject_cast<DesignHome *>(editors->currentWidget());
        if (home && (watched == home->tabSlot() || watched == home || watched == editors))
            alignDocumentTabs();
        // Changes to the toolbar height or side panel widths can move the
        // entire canvas without moving the tab slot inside its own parent.
        if (mol && (watched == mol->tabSlot() || watched == mol || watched == editors ||
                    watched == mol->centralWidget() ||
                    (mol->tabSlot() && watched == mol->tabSlot()->parentWidget())))
            alignDocumentTabs();
        if (editor && (watched == editor->view || watched == editor->splitter ||
                       watched == editor->centralWidget || watched == editors || watched == editor))
            alignDocumentTabs();
    }
    if ((watched == editors || watched == documentTabs) && event != nullptr) {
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

MainWindow *TabbedMainWindow::createEditor()
{
    MainWindow *editor = new MainWindow(editors);
    // QMainWindow defaults to a top-level window even with a parent. The
    // stack already owns this page, so addWidget won't reparent it for us.
    editor->setWindowFlags(Qt::Widget);
    editor->disableStartupRestore();
    editor->setTabHost(this);
    editor->menuBar()->hide();
    return editor;
}

MainWindow *TabbedMainWindow::addEditorTab(const QString &title, MainWindow *editor)
{
    if (!editor) editor = createEditor();
    addHomeAction(editor);

    const int idx = documentTabs->addTab(title.contains('&') ? QString(title).replace('&', "&&") : title);
    documentTabs->setTabData(idx, QVariant::fromValue<QMainWindow *>(editor));
    documentTabs->setTabToolTip(idx, title);
    editors->addWidget(editor);
    documentTabs->setCurrentIndex(idx);

    connect(editor, &MainWindow::savedname, this, [this, editor](const QString &fileName) {
        updateTabTitle(editor, fileName);
    });
    UiScale::onLanguageChanged(editor, [this, editor] {
        if (editor->currentFilePath().isEmpty() && editor->verilogSourcePath().isEmpty())
            updateTabTitle(editor, {});
    });

    return editor;
}

void TabbedMainWindow::openHome()
{
    for (int i = 0; i < documentTabs->count(); ++i) {
        if (auto *home = qobject_cast<DesignHome *>(editorAt(i))) {
            documentTabs->setCurrentIndex(i);
            home->refresh();
            return;
        }
    }
    auto *home = new DesignHome(this, editors);
    const int idx = documentTabs->addTab(tr("Start"));
    documentTabs->setTabData(idx, QVariant::fromValue<QMainWindow *>(home));
    documentTabs->setTabToolTip(idx, tr("Start an FCN or MolFCN design"));
    editors->addWidget(home);
    documentTabs->setCurrentIndex(idx);
}

void TabbedMainWindow::addHomeAction(QMainWindow *editor)
{
    auto *file = editor->menuBar()->actions().first()->menu();
    auto *action = new QAction(tr("Start Page"), editor);
    action->setObjectName("showDesignHome");
    action->setShortcut(QKeySequence("Ctrl+Alt+Home"));
    action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    editor->addAction(action);
    file->insertAction(file->actions().first(), action);
    connect(action, &QAction::triggered, this, &TabbedMainWindow::openHome);
}

void TabbedMainWindow::openManualTab()
{
    addEditorTab(tr("Untitled · FCN"))->enterManualDesign();
}

void TabbedMainWindow::openNewTab()
{
    addEditorTab(tr("Untitled · FCN"));
}

MolecularEditor *TabbedMainWindow::openMolecularTab(const QString &fileName)
{
    if (!fileName.isEmpty() && Array32Editor::recognizes(fileName)) {
        openArray32Tab(fileName);
        return nullptr;
    }
    auto *editor = new MolecularEditor(this, editors);
    return addMolecularPage(editor, fileName) ? editor : nullptr;
}

Array32Editor *TabbedMainWindow::openArray32Tab(const QString &fileName)
{
    auto *editor = new Array32Editor(this, editors);
    return addMolecularPage(editor, fileName) ? editor : nullptr;
}

bool TabbedMainWindow::addMolecularPage(MolecularPage *editor, const QString &fileName)
{
    if (!fileName.isEmpty() && !editor->load(fileName)) {
        delete editor;
        return false;
    }
    addHomeAction(editor);
    const int idx = documentTabs->addTab(QString());
    documentTabs->setTabData(idx, QVariant::fromValue<QMainWindow *>(editor));
    auto rename = [this, editor] {
        const int number = tabIndex(editor);
        if (number < 0) return;
        const auto name = editor->documentName();
        documentTabs->setTabToolTip(number, name);
        documentTabs->setTabText(number, QFileInfo(name).fileName().replace("&", "&&")
            + (editor->isWindowModified() ? QStringLiteral(" •") : QString()));
    };
    connect(editor, &MolecularPage::titleChanged, this, rename);
    UiScale::onLanguageChanged(editor, rename);
    rename();
    editors->addWidget(editor);
    documentTabs->setCurrentIndex(idx);
    return true;
}

MainWindow *TabbedMainWindow::openFileInNewTab(const QString &fileName, bool forceGateLevelMapping)
{
    if (DesignFile::isMolecular(fileName)) {
        openMolecularTab(fileName);
        return nullptr; // Only QCA editors expose the legacy MainWindow API.
    }
    if (DesignFile::isVerilog(fileName)) {
        const auto source = DesignFile::readVerilog(this, fileName);
        return source ? openVerilogSourceInNewTab(*source, QFileInfo(fileName).absoluteFilePath())
                      : nullptr;
    }

    MainWindow *editor = createEditor();
    const bool map = forceGateLevelMapping &&
        QFileInfo(fileName).suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0;
    if (!(map ? editor->mapIfcnFile(fileName) : editor->loadFile(fileName))) {
        delete editor;
        return nullptr;
    }
    addEditorTab(tr("Untitled · FCN"), editor);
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
    if (!sourcePath.isEmpty()) updateTabTitle(editor, sourcePath);
    return editor;
}

void TabbedMainWindow::updateTabTitle(MainWindow *editor, const QString &fileName)
{
    int idx = tabIndex(editor);
    if (idx < 0) {
        return;
    }
    const auto *source = editor->verilogSourceEditor->document();
    QString title = fileName.isEmpty() ? (source->isEmpty() ? tr("Untitled · FCN") : tr("Verilog Source"))
                                       : QFileInfo(fileName).fileName();
    documentTabs->setTabToolTip(idx, fileName.isEmpty() ? title : fileName);
    title.replace('&', "&&");
    if (editor->isWindowModified() || source->isModified()) title += QStringLiteral(" •");
    documentTabs->setTabText(idx, title);
}
