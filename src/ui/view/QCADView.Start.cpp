#include "QCADView.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/widgets/LayoutDialog.h"

#include <QBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStyle>
#include <QTabBar>

namespace {
const QString recentKey = QStringLiteral("recent/designs");
constexpr int recentCount = 3;

bool canOpen(const QFileInfo &file)
{
    const auto suffix = file.suffix().toLower();
    return (suffix == "ifcn" || suffix == "qca" || DesignFile::isVerilog(file.fileName()))
        && file.isFile() && file.isReadable();
}

// Use fixed column proportions so paths cannot push the launcher off-screen.
class RecentDesign final : public QPushButton
{
public:
    explicit RecentDesign(QWidget *parent) : QPushButton(parent)
    {
        setObjectName("recentDesign");
        setCursor(Qt::PointingHandCursor);
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(6, 2, 6, 2);
        for (auto *label : {file, folder}) {
            label->setTextFormat(Qt::PlainText);
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
        }
        file->setObjectName("recentFile");
        row->addWidget(file, 2);
        row->addWidget(folder, 3);
    }

    void setPath(const QString &value)
    {
        path = value;
        setAccessibleName(QFileInfo(path).fileName());
        setToolTip(QDir::toNativeSeparators(path));
        setVisible(!path.isEmpty());
    }

    void fitText()
    {
        const QFileInfo info(path);
        file->setText(file->fontMetrics().elidedText(info.fileName(), Qt::ElideMiddle, file->width()));
        folder->setText(folder->fontMetrics().elidedText(
            QDir::toNativeSeparators(info.absolutePath()), Qt::ElideLeft, folder->width()));
    }

    QString path;
private:
    QLabel *file = new QLabel(this);
    QLabel *folder = new QLabel(this);
};
}

// A scrollable overlay, independent of the cell scene and its white background.
class QCADView::StartPanel final : public QScrollArea
{
public:
    explicit StartPanel(QCADView *view);
    void refreshRecentDesigns();
    void reflow();
    void setSourceReady(bool ready);
    int scale = 0;

private:
    void showEvent(QShowEvent *event) override;
    void applyScale(int value);
    void arrangeMethods(int count);
    QWidget *welcome;
    QLabel *logo;
    QLabel *subtitle;
    QBoxLayout *actions;
    QLabel *dropHint;
    QList<RecentDesign *> recent;
    QLabel *methodsTitle;
    QGridLayout *methods;
    int columns = 0;
    bool sourceReady = false;
};

QCADView::StartPanel::StartPanel(QCADView *view) : QScrollArea(view->viewport())
{
    setFrameShape(QFrame::NoFrame);
    setAlignment(Qt::AlignCenter);
    auto *content = new QWidget;
    content->setObjectName("startPanel");
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);

    welcome = new QWidget(content);
    welcome->setObjectName("welcome");
    auto *home = new QVBoxLayout(welcome);
    home->setContentsMargins(0, 0, 0, 0);
    auto *heading = new QHBoxLayout;
    logo = new QLabel(welcome);
    heading->addWidget(logo);
    auto *title = new QLabel(QStringLiteral("iFCN"), welcome);
    title->setObjectName("startTitle");
    heading->addWidget(title);
    subtitle = new QLabel(tr("FCN/QCA Layout Designer"), welcome);
    subtitle->setObjectName("startSubtitle");
    heading->addWidget(subtitle);
    heading->addStretch(1);
    home->addLayout(heading);

    actions = new QBoxLayout(QBoxLayout::LeftToRight);
    const auto launch = [&](const char *name, const QString &text, const QString &hint, auto signal) {
        auto *button = new QPushButton(text, welcome);
        button->setObjectName(name);
        button->setToolTip(hint);
        button->setCursor(Qt::PointingHandCursor);
        connect(button, &QPushButton::clicked, view, signal);
        actions->addWidget(button, 1);
    };
    launch("newDesign", tr("New Design"), tr("Place QCA cells by hand on a blank canvas."), &QCADView::manualRequested);
    launch("openDesign", tr("Open Design…"), tr("Open a layout (.ifcn or .qca) or a source file (.v or .sv)."), &QCADView::openRequested);
    launch("importVerilog", tr("Import Verilog…"), tr("Load a .v or .sv file and choose a placement and routing algorithm."), &QCADView::importRequested);
    home->addLayout(actions);

    auto *recentTitle = new QLabel(tr("Recent Designs"), welcome);
    recentTitle->setObjectName("recentTitle");
    recentTitle->setIndent(0);
    home->addWidget(recentTitle);
    dropHint = new QLabel(tr("Drop a .v, .sv, .ifcn or .qca file here"), welcome);
    dropHint->setWordWrap(true);
    home->addWidget(dropHint);
    auto *rows = new QVBoxLayout;
    rows->setSpacing(0);
    for (int i = 0; i < recentCount; ++i) {
        auto *entry = new RecentDesign(welcome);
        connect(entry, &QPushButton::clicked, view, [view, entry] {
            const auto path = entry->path; // A failed open can refresh this row synchronously.
            emit view->recentRequested(path);
        });
        entry->hide();
        recent.append(entry);
        rows->addWidget(entry);
    }
    home->addLayout(rows);
    layout->addWidget(welcome);

    methodsTitle = new QLabel(tr("Automatic Design"), content);
    methodsTitle->setObjectName("methodsTitle");
    methodsTitle->setIndent(0);
    methodsTitle->setWordWrap(true);
    layout->addWidget(methodsTitle);
    auto *family = new QTabBar(content);
    family->setObjectName("startCircuitFamily");
    family->setDrawBase(false);
    family->setElideMode(Qt::ElideRight);
    family->setExpanding(true);
    family->setUsesScrollButtons(false);
    family->setTabToolTip(family->addTab(tr("Combinational")), tr("Show algorithms for circuits without stored state."));
    family->setTabToolTip(family->addTab(tr("Sequential")), tr("Show algorithms for circuits with registers or feedback paths."));
    layout->addWidget(family);
    methods = new QGridLayout;
    methods->setColumnStretch(0, 1);
    layout->addLayout(methods);
    for (const auto method : LayoutMethods::all) {
        auto *choice = LayoutMethods::button(method, content);
        choice->setObjectName("startChoice");
        // Keep both tabs under the cursor when the family changes.
        auto policy = choice->sizePolicy();
        policy.setRetainSizeWhenHidden(true);
        choice->setSizePolicy(policy);
        const bool sequential = method == LayoutMethod::RegisterCut || method == LayoutMethod::CyclicFeedback;
        choice->setVisible(!sequential);
        connect(family, &QTabBar::currentChanged, choice, [choice, sequential](int index) {
            choice->setVisible(sequential == (index == 1));
        });
        methods->addWidget(choice);
        connect(choice, &QPushButton::clicked, view, [view, method] { emit view->layoutRequested(method); });
    }
    connect(family, &QTabBar::currentChanged, this, &StartPanel::reflow);
    setWidget(content);
}

void QCADView::StartPanel::showEvent(QShowEvent *event)
{
    QScrollArea::showEvent(event);
    // A design might have been opened, saved or removed while another tab was active.
    if (!sourceReady) refreshRecentDesigns();
}

void QCADView::StartPanel::refreshRecentDesigns()
{
    int count = 0;
    for (const auto &path : UiScale::settings().value(recentKey).toStringList()) {
        if (!canOpen(QFileInfo(path))) continue;
        recent.at(count++)->setPath(path);
        if (count == recentCount) break;
    }
    dropHint->setVisible(count == 0);
    while (count < recentCount) recent.at(count++)->setPath({});
    reflow();
}

void QCADView::StartPanel::setSourceReady(bool ready)
{
    if (sourceReady == ready) return;
    sourceReady = ready;
    welcome->setVisible(!ready);
    methodsTitle->setText(ready ? tr("Choose a layout algorithm") : tr("Automatic Design"));
    if (ready) reflow();
    else refreshRecentDesigns();
}

void QCADView::StartPanel::applyScale(int value)
{
    scale = value;
    const auto px = [this](int n) { return UiScale::px(n, scale); };
    widget()->setFont(UiScale::uiFont(scale));
    widget()->setStyleSheet(UiScale::style(
        "QWidget#welcome, QLabel { background: transparent; color: #52647a; font-size: 13px; }"
        "QLabel#startTitle { font-size: 28px; font-weight: 600; color: #142b49; }"
        "QLabel#startSubtitle { font-size: 16px; }"
        "QLabel#recentTitle, QLabel#methodsTitle { font-size: 16px; font-weight: 600;"
        " color: #253242; padding-top: 8px; }"
        "QPushButton { font-size: 14px; min-height: 0; padding: 6px 8px; border-radius: 3px; }"
        "QPushButton#newDesign { background: @primary; color: white; border-color: @primary; }"
        "QPushButton#newDesign:hover { background: @primaryHover; }"
        "QPushButton#recentDesign, QPushButton#startChoice { padding: 0; border: 1px solid transparent;"
        " background: transparent; }"
        "QPushButton#recentDesign:hover, QPushButton#startChoice:hover { background: #eaf3fd; }"
        "QPushButton:focus, QPushButton#recentDesign:focus, QPushButton#startChoice:focus { border: 1px solid @accent; }"
        "QLabel#recentFile { color: #144d81; }"
        "QTabBar { font-size: 13px; background: transparent; }"
        "QTabBar::tab { min-width: 0; padding: 5px 4px; background: transparent; color: #52647a;"
        " border: none; border-bottom: 2px solid #e2e7ed; }"
        "QTabBar::tab:hover { background: #eaf3fd; }"
        "QTabBar::tab:selected { color: #144d81; border-bottom-color: @accent; }"
        "QLabel#methodTitle { color: #253242; font-size: 14px; font-weight: 600; }"
        "QLabel#methodHint { font-size: 12px; }", scale));
    logo->setPixmap(QIcon(":/icons/ifcn.png").pixmap(px(40), px(40)));
    actions->setSpacing(px(8));
    methods->setHorizontalSpacing(px(14));
    methods->setVerticalSpacing(px(2));
    for (int i = 0; i < methods->count(); ++i) {
        auto *choice = methods->itemAt(i)->widget();
        auto *grid = static_cast<QGridLayout *>(choice->layout());
        grid->setContentsMargins(px(6), px(5), px(6), px(5));
        grid->setVerticalSpacing(px(1));
        grid->setHorizontalSpacing(px(9));
        auto *icon = choice->findChild<QLabel *>("methodIcon");
        icon->setPixmap(LayoutMethods::icon(LayoutMethods::all.at(i)).pixmap(px(28), px(28)));
    }
}

void QCADView::StartPanel::arrangeMethods(int count)
{
    if (columns == count) return;
    columns = count;
    QList<QWidget *> buttons;
    while (auto *item = methods->takeAt(0)) {
        buttons.append(item->widget());
        delete item;
    }
    // Both families share the same grid cells in publication order.
    int index = 0;
    const auto addFamily = [&](int size) {
        for (int i = 0; i < size; ++i)
            methods->addWidget(buttons.at(index++), i / columns, i % columns);
    };
    addFamily(LayoutMethods::combinational.size());
    addFamily(LayoutMethods::sequential.size());
    methods->setColumnStretch(1, columns == 2 ? 1 : 0);
}

void QCADView::StartPanel::reflow()
{
    const int target = UiScale::workspacePercent(window()->size());
    if (scale != target) applyScale(target);
    const auto px = [this](int n) { return UiScale::px(n, scale); };
    const int space = width() - style()->pixelMetric(QStyle::PM_ScrollBarExtent) - px(16);
    const int available = qMin(space, px(600));
    const bool compact = height() < px(370) && !sourceReady;
    widget()->layout()->setSpacing(px(compact ? 4 : 8));
    welcome->layout()->setSpacing(px(height() < px(435) ? 6 : 10));
    int actionWidth = 0;
    for (int i = 0; i < actions->count(); ++i)
        actionWidth = qMax(actionWidth, actions->itemAt(i)->widget()->sizeHint().width());
    actions->setDirection(actionWidth * actions->count() + (actions->count() - 1) * actions->spacing() <= available
                          ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    subtitle->setVisible(available >= px(370));

    int minimum = px(236);
    for (int i = 0; i < methods->count(); ++i) {
        auto *choice = methods->itemAt(i)->widget();
        choice->findChild<QLabel *>("methodHint")->setVisible(!compact);
        minimum = qMax(minimum, LayoutMethods::arrangeCard(choice, available < px(236) || compact));
    }
    arrangeMethods(available >= 2 * minimum + methods->horizontalSpacing() ? 2 : 1);
    const int panelWidth = columns == 1 && sourceReady ? qMin(available, px(360)) : available;
    auto *layout = widget()->layout();
    welcome->layout()->activate();
    layout->activate();
    const int w = qMax(panelWidth, layout->minimumSize().width());
    widget()->resize(w, qMax(layout->minimumSize().height(), layout->totalHeightForWidth(w)));
    for (auto *entry : recent) {
        if (!entry->isHidden()) entry->fitText();
    }
}

void QCADView::createStartPanel()
{
    startPanel = new StartPanel(this);
    UiScale::onChanged(this, [this] {
        setStyleSheet(UiScale::style(
            "QCADView { padding: 0; border: none; background: white; }"
            "QScrollArea, QScrollArea QWidget#qt_scrollarea_viewport, QWidget#startPanel {"
            " padding: 0; border: none; background: #ffffff; }"));
        startPanel->scale = 0;
        updateStartPanel();
    });
}

void QCADView::updateStartPanel()
{
    if (!startPanel) return;
    if (!emptyStateVisible || !startPanelEnabled || cellGridVisible) {
        startPanel->hide();
        return;
    }
    startPanel->setGeometry(viewport()->rect());
    startPanel->reflow();
    startPanel->show();
}

void QCADView::setSourceReady(bool ready)
{
    startPanel->setSourceReady(ready);
}

void QCADView::refreshRecentDesigns()
{
    startPanel->refreshRecentDesigns();
}

void QCADView::rememberDesign(const QString &path)
{
    const QFileInfo file(path);
    if (!canOpen(file)) return;
    auto paths = UiScale::settings().value(recentKey).toStringList();
    paths.removeAll(file.absoluteFilePath());
    paths.prepend(file.absoluteFilePath());
    UiScale::settings().setValue(recentKey, QStringList(paths.mid(0, recentCount)));
}
