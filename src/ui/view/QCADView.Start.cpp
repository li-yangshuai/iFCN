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
#include <QStackedLayout>
#include <QStyle>
#include <QTabBar>

namespace {
const QString recentKey = QStringLiteral("recent/designs");
constexpr int recentCount = 3;

// Selection guidance only. A layout may add wire nodes or simplify a
// subcircuit, so its final node count cannot define an input limit.
struct MethodGuide {
    QString use;
    QString layout;
    QString scale;
    QString detail;
};

MethodGuide methodGuide(LayoutMethod method)
{
    const auto recommended = [](int count) { return QObject::tr("≤ %1 nodes").arg(count); };
    // The remaining examples are from the saved layouts under results/.
    const auto example = [](int count) { return QObject::tr("%1 nodes*").arg(count); };
    switch (method) {
    case LayoutMethod::Heuristic:
        return {QObject::tr("Fixed clock schemes"), QObject::tr("USE, RES or 2DDWave grid"),
                recommended(30), QObject::tr("For larger circuits, automatic sizing can start from a pre-routed layout.")};
    case LayoutMethod::Irregular:
        return {QObject::tr("Flexible clock assignment"), QObject::tr("Locally assigned clock zones"),
                example(119), QObject::tr("IWLS93 / parity has 16 inputs and 103 logic gates.")};
    case LayoutMethod::Fixed2DDWave:
        return {QObject::tr("Synchronized inputs"), QObject::tr("Layers routed right and down"),
                recommended(237), {}};
    case LayoutMethod::MaxCompaction2DDWave:
        return {QObject::tr("Relaxed input timing"), QObject::tr("Compacted 2DDWave grid"),
                recommended(237), {}};
    case LayoutMethod::MultiAgent:
        return {QObject::tr("Comparing routing strategies"), QObject::tr("Optimized local clock zones"),
                example(119), QObject::tr("IWLS93 / parity has 16 inputs and 103 logic gates.")};
    case LayoutMethod::RegisterCut:
        return {QObject::tr("Register-based designs"), QObject::tr("Separate D and Q ports"),
                example(48), QObject::tr("REV / togglebank16_revision has 16 register boundaries.")};
    case LayoutMethod::CyclicFeedback:
        return {QObject::tr("Physical feedback paths"), QObject::tr("Closed feedback loops"),
                example(32), QObject::tr("REV / togglebank16_revision has 16 register boundaries.")};
    }
    return {};
}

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
    void arrangeMethods(int available);
    QWidget *welcome;
    QLabel *logo;
    QLabel *subtitle;
    QBoxLayout *actions;
    QLabel *dropHint;
    QList<RecentDesign *> recent;
    QLabel *methodsTitle;
    QList<QPushButton *> choices;
    QWidget *guideHeader;
    int guideMode = -1;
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
    guideHeader = new QWidget(content);
    guideHeader->setObjectName("methodHeader");
    auto *headingRow = new QGridLayout(guideHeader);
    const QStringList headings{tr("Algorithm"), tr("Best for"), tr("Layout style"), tr("Scale guide")};
    for (int i = 0; i < headings.size(); ++i) {
        auto *label = new QLabel(headings[i], guideHeader);
        headingRow->addWidget(label, 0, i);
    }
    layout->addWidget(guideHeader);
    // Both pages share the height of the taller list, so the family tabs
    // stay under the cursor and each note follows its own last choice.
    auto *families = new QStackedLayout;
    layout->addLayout(families);
    const auto addFamily = [&](const auto &methods, const QString &note) {
        auto *page = new QWidget(content);
        page->setObjectName("methodPage");
        auto *rows = new QVBoxLayout(page);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(1);
        for (const LayoutMethod method : methods) {
            QPushButton *choice = LayoutMethods::button(method, page);
            choice->setObjectName("startChoice");
            const auto guide = methodGuide(method);
            auto *use = choice->findChild<QLabel *>("methodHint");
            use->setText(guide.use);
            auto *shape = new QLabel(guide.layout, choice);
            shape->setObjectName("methodLayout");
            auto *nodes = new QLabel(guide.scale, choice);
            nodes->setObjectName("methodScale");
            for (auto *label : {shape, nodes}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
            QString tip = choice->toolTip();
            if (!guide.detail.isEmpty()) tip += "\n\n" + guide.detail;
            choice->setToolTip(tip);
            choice->setAccessibleDescription(guide.use + ". " + guide.layout + ". " + nodes->text() + ". " + tip);
            choices.append(choice);
            rows->addWidget(choice);
            connect(choice, &QPushButton::clicked, view, [view, method] { emit view->layoutRequested(method); });
        }
        auto *scaleNote = new QLabel(note, page);
        scaleNote->setWordWrap(true);
        scaleNote->setObjectName("methodScaleNote");
        scaleNote->setToolTip(tr("Routing depends on the circuit structure. These sizes do not guarantee successful simulation."));
        rows->addWidget(scaleNote);
        rows->addStretch();
        families->addWidget(page);
    };
    addFamily(LayoutMethods::combinational,
              tr("≤ marks a recommended size. * Layout example, excluding wire nodes."));
    addFamily(LayoutMethods::sequential,
              tr("* Saved layouts for a circuit with 16 register boundaries."));
    connect(family, &QTabBar::currentChanged, families, &QStackedLayout::setCurrentIndex);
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
        "QWidget#welcome, QWidget#methodPage, QLabel { background: transparent; color: #52647a; font-size: @uiFont; }"
        "QLabel#startTitle { font-size: 24px; font-weight: 600; color: #142b49; }"
        "QLabel#recentTitle, QLabel#methodsTitle { font-size: 15px; font-weight: 500;"
        " color: #253242; padding-top: 8px; }"
        "QPushButton { font-size: @uiFont; min-height: 0; padding: 6px 8px; border-radius: 3px; }"
        "QPushButton#newDesign { background: @primary; color: white; border-color: @primary; }"
        "QPushButton#newDesign:hover { background: @primaryHover; }"
        "QPushButton#recentDesign, QPushButton#startChoice { padding: 0; border: 1px solid transparent;"
        " background: transparent; }"
        "QPushButton#recentDesign:hover, QPushButton#startChoice:hover { background: #eaf3fd; }"
        "QPushButton:focus, QPushButton#recentDesign:focus, QPushButton#startChoice:focus { border: 1px solid @accent; }"
        "QLabel#recentFile { color: #144d81; }"
        "QTabBar { font-size: @uiFont; background: transparent; }"
        "QTabBar::tab { min-width: 0; padding: 5px 4px; background: transparent; color: #52647a;"
        " border: none; border-bottom: 2px solid #e2e7ed; }"
        "QTabBar::tab:hover { background: #eaf3fd; }"
        "QTabBar::tab:selected { color: #144d81; border-bottom-color: @accent; }"
        "QWidget#methodHeader { background: #f3f6fa; border-radius: 3px; }"
        "QLabel#methodScaleNote { padding-top: 6px; }"
        "QLabel#methodScale { color: #144d81; }"
        "QLabel#methodTitle { color: #253242; font-weight: 500; }", scale));
    logo->setPixmap(QIcon(":/icons/ifcn.png").pixmap(px(40), px(40)));
    actions->setSpacing(px(8));
    guideMode = -1;
    for (int i = 0; i < choices.size(); ++i) {
        auto *icon = choices.at(i)->findChild<QLabel *>("methodIcon");
        icon->setPixmap(LayoutMethods::icon(LayoutMethods::all.at(i)).pixmap(px(24), px(24)));
    }
}

void QCADView::StartPanel::arrangeMethods(int available)
{
    const auto px = [this](int n) { return UiScale::px(n, scale); };
    const int gap = px(12), margin = px(7);
    int widths[4]{};
    auto *header = static_cast<QGridLayout *>(guideHeader->layout());
    for (int col = 0; col < 4; ++col)
        widths[col] = header->itemAtPosition(0, col)->widget()->sizeHint().width();
    for (auto *choice : choices) {
        int col = 0;
        for (auto *name : {"methodTitle", "methodHint", "methodLayout", "methodScale"}) {
            const auto *label = choice->findChild<QLabel *>(name);
            const int width = label->fontMetrics().horizontalAdvance(label->text()) + px(3);
            widths[col] = qMax(widths[col], width);
            ++col;
        }
    }
    const int first = widths[0] + px(24) + gap;
    const int room = available - 2 * margin - px(4);
    const int wide = first + widths[1] + widths[2] + widths[3] + 3 * gap;
    const int paired = qMax(first + widths[3] + gap, px(24) + widths[1] + widths[2] + 2 * gap);
    const int mode = room >= wide ? 2 : room >= paired ? 1 : 0;
    if (mode == guideMode) return;
    guideMode = mode;
    guideHeader->setVisible(mode == 2);
    header->setContentsMargins(margin + 1, px(5), margin + 1, px(5));
    header->setHorizontalSpacing(gap);
    header->setColumnMinimumWidth(0, first);
    for (int col = 1; col < 4; ++col) header->setColumnMinimumWidth(col, widths[col]);
    header->setColumnStretch(1, 1);
    header->setColumnStretch(2, 1);

    for (auto *choice : choices) {
        auto *grid = static_cast<QGridLayout *>(choice->layout());
        while (auto *item = grid->takeAt(0)) delete item;
        const int padding = px(mode == 2 ? 5 : 3);
        grid->setContentsMargins(margin, padding, margin, padding);
        grid->setHorizontalSpacing(gap);
        grid->setVerticalSpacing(px(2));
        for (int col = 0; col < 5; ++col) {
            grid->setColumnMinimumWidth(col, 0);
            grid->setColumnStretch(col, 0);
        }
        auto *icon = choice->findChild<QLabel *>("methodIcon");
        auto *name = choice->findChild<QLabel *>("methodTitle");
        auto *use = choice->findChild<QLabel *>("methodHint");
        auto *shape = choice->findChild<QLabel *>("methodLayout");
        auto *nodes = choice->findChild<QLabel *>("methodScale");
        icon->setVisible(mode != 0);
        use->setWordWrap(mode == 0);
        shape->setWordWrap(mode == 0);
        if (mode == 2) {
            grid->addWidget(icon, 0, 0);
            const std::array<QLabel *, 4> labels{name, use, shape, nodes};
            for (int col = 0; col < 4; ++col) {
                grid->addWidget(labels[col], 0, col + 1);
                grid->setColumnMinimumWidth(col + 1, widths[col]);
            }
            grid->setColumnStretch(2, 1);
            grid->setColumnStretch(3, 1);
        } else if (mode == 1) {
            grid->addWidget(icon, 0, 0, 2, 1, Qt::AlignTop);
            grid->addWidget(name, 0, 1, 1, 2);
            grid->addWidget(nodes, 0, 3, Qt::AlignRight);
            grid->addWidget(use, 1, 1);
            grid->addWidget(shape, 1, 2, 1, 2);
            grid->setColumnMinimumWidth(1, widths[1]);
            grid->setColumnStretch(2, 1);
        } else {
            grid->addWidget(name, 0, 0);
            grid->addWidget(nodes, 1, 0);
            grid->addWidget(use, 2, 0);
            grid->addWidget(shape, 3, 0);
            grid->setColumnStretch(0, 1);
        }
    }
}

void QCADView::StartPanel::reflow()
{
    const int target = UiScale::workspacePercent(window()->size());
    if (scale != target) applyScale(target);
    const auto px = [this](int n) { return UiScale::px(n, scale); };
    const int space = width() - style()->pixelMetric(QStyle::PM_ScrollBarExtent) - px(16);
    const int available = qMin(space, px(840));
    const bool compact = height() < px(575) && !sourceReady;
    widget()->layout()->setSpacing(px(compact ? 4 : 8));
    welcome->layout()->setSpacing(px(compact ? 5 : 10));
    int actionWidth = 0;
    for (int i = 0; i < actions->count(); ++i)
        actionWidth = qMax(actionWidth, actions->itemAt(i)->widget()->sizeHint().width());
    actions->setDirection(actionWidth * actions->count() + (actions->count() - 1) * actions->spacing() <= available
                          ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    subtitle->setVisible(available >= px(370));

    arrangeMethods(available);
    auto *layout = widget()->layout();
    welcome->layout()->activate();
    layout->activate();
    const int w = qMax(available, layout->minimumSize().width());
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
