#include "LayoutDialog.h"
#include "layout/SequentialLayout.h"
#include "layout/VerilogHandler.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>

namespace LayoutMethods {
QString title(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular: return QObject::tr("Circuit Placement and Routing Algorithm Design for Random Clocking");
    case LayoutMethod::Fixed2DDWave: return QObject::tr("2DDWave-LGD");
    case LayoutMethod::MaxCompaction2DDWave: return QObject::tr("2DDWave-LGD Max");
    case LayoutMethod::Heuristic: return QObject::tr("Heuristic (GA+A*)");
    case LayoutMethod::MultiAgent: return QObject::tr("Multi-agent");
    case LayoutMethod::RegisterCut: return QObject::tr("Register cut");
    case LayoutMethod::CyclicFeedback: return QObject::tr("Cyclic feedback");
    }
    return {};
}

static QString subtitle(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular: return QObject::tr("Circuit placement and routing");
    case LayoutMethod::Fixed2DDWave: return QObject::tr("Layered graph drawing");
    case LayoutMethod::MaxCompaction2DDWave: return QObject::tr("Relaxed input timing");
    case LayoutMethod::Heuristic: return QObject::tr("USE · RES · 2DDWave");
    case LayoutMethod::MultiAgent: return QObject::tr("Cooperative search");
    case LayoutMethod::RegisterCut: return QObject::tr("Separate D and Q ports");
    case LayoutMethod::CyclicFeedback: return QObject::tr("Route physical feedback");
    }
    return {};
}

QString description(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular:
        return QObject::tr("Search placements and routes, assign clock phases and compact the smallest legal layout.");
    case LayoutMethod::Fixed2DDWave:
        return QObject::tr("Choose Layered Graph Drawing for 2DDWave circuits that require aligned inputs. "
                           "It places gates in layers, routes right and down, then removes spare rows and columns.");
    case LayoutMethod::MaxCompaction2DDWave:
        return QObject::tr("Use Max Compaction to explore smaller 2DDWave layouts with relaxed input timing. "
                           "Check Input sync. Misaligned layouts are for preview only. No physical simulation runs.");
    case LayoutMethod::Heuristic:
        return QObject::tr("Automatic sizing tests clock offsets and can shrink the grid. Manual sizing fixes the grid and clock origin.");
    case LayoutMethod::MultiAgent:
        return QObject::tr("Local agents share placements, routes and clock checks to refine layouts with random clocking. No online service is required.");
    case LayoutMethod::RegisterCut:
        return QObject::tr("Keep D and Q separate and solve the clock constraints across register boundaries.");
    case LayoutMethod::CyclicFeedback:
        return QObject::tr("Reconnect feedback paths and solve the clock phases and initiation interval (II) together.");
    }
    return {};
}

QIcon icon(LayoutMethod method)
{
    QPixmap pixmap(96, 96);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    const QColor blue("#2563eb"), teal("#08847e"), violet("#7953bd"), amber("#ce7215");
    const QColor colors[] = { blue, teal, violet, amber, QColor("#326ca8"), QColor("#087762"), teal };
    const QColor color = colors[static_cast<int>(method)];
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(color.red(), color.green(), color.blue(), 23));
    p.drawRoundedRect(QRectF(0, 0, 48, 48), 10, 10);
    p.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::white);
    if (method == LayoutMethod::Fixed2DDWave || method == LayoutMethod::MaxCompaction2DDWave) {
        const bool compact = method == LayoutMethod::MaxCompaction2DDWave;
        if (compact) {
            p.drawPolyline(QPolygon({{6, 20}, {10, 24}, {6, 28}}));
            p.drawPolyline(QPolygon({{42, 20}, {38, 24}, {42, 28}}));
            p.drawPolyline(QPolygon({{20, 6}, {24, 10}, {28, 6}}));
            p.drawPolyline(QPolygon({{20, 42}, {24, 38}, {28, 42}}));
            p.translate(14, 14);
            p.scale(0.75, 0.75);
        } else {
            p.translate(10.5, 10.5);
        }
        p.setPen(Qt::NoPen);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                p.setBrush(colors[(x + y) % 4]);
                p.drawRoundedRect(QRectF(7*x, 7*y, 5.8, 5.8), 1, 1);
            }
    } else if (method == LayoutMethod::MultiAgent) {
        for (auto point : {QPoint(24, 11), QPoint(12, 33), QPoint(36, 33)}) {
            p.drawLine(QPoint(24, 25), point);
            p.drawEllipse(point, 4, 4);
        }
        p.setBrush(color);
        p.drawEllipse(QPoint(24, 25), 4, 4);
    } else if (method == LayoutMethod::Heuristic) {
        for (int y : {12, 24, 36})
            for (int x : {12, 24, 36}) p.drawPoint(x, y);
        p.drawPolyline(QPolygon({{12, 36}, {12, 24}, {24, 24}, {24, 12}, {36, 12}}));
        p.drawRect(9, 33, 6, 6);
        p.drawRect(33, 9, 6, 6);
    } else if (method == LayoutMethod::RegisterCut) {
        for (int y : {15, 33}) {
            p.drawLine(9, y, 17, y);
            p.drawLine(31, y, 39, y);
            p.drawEllipse(QPoint(17, y), 3, 3);
            p.drawEllipse(QPoint(31, y), 3, 3);
        }
        p.setPen(QPen(color, 2, Qt::DashLine));
        p.drawLine(24, 8, 24, 40);
    } else if (method == LayoutMethod::CyclicFeedback) {
        p.drawRoundedRect(QRectF(10, 14, 28, 20), 5, 5);
        p.drawRect(7, 21, 6, 6);
        p.drawRect(35, 21, 6, 6);
        p.drawPolyline(QPolygon({{22, 9}, {27, 14}, {22, 19}}));
        p.drawPolyline(QPolygon({{26, 29}, {21, 34}, {26, 39}}));
    } else {
        p.drawPolyline(QPolygon({{12, 14}, {24, 14}, {24, 34}, {36, 34}}));
        p.drawLine(12, 34, 24, 34);
        p.drawLine(24, 14, 36, 14);
        for (int y : {14, 34})
            for (int x : {12, 36}) p.drawEllipse(QPoint(x, y), 3, 3);
        p.setBrush(color);
        p.drawEllipse(QPoint(24, 24), 3, 3);
    }
    return QIcon(pixmap);
}

QPushButton *button(LayoutMethod method, QWidget *parent)
{
    auto *button = new QPushButton(parent);
    button->setAccessibleName(title(method));
    button->setToolTip(method == LayoutMethod::Irregular
                       ? title(method) + '\n' + description(method) : description(method));
    button->setAutoDefault(false);
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *grid = new QGridLayout(button);
    grid->setContentsMargins(14, 12, 14, 12);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(3);
    auto *image = new QLabel(button);
    image->setObjectName("methodIcon");
    image->setPixmap(icon(method).pixmap(40, 40));
    auto *name = new QLabel(method == LayoutMethod::Irregular ? QObject::tr("Random Clocking") : title(method), button);
    auto *hint = new QLabel(subtitle(method), button);
    name->setObjectName("methodTitle");
    for (auto *label : {image, name, hint}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    grid->addWidget(image, 0, 0, 2, 1, Qt::AlignVCenter);
    grid->addWidget(name, 0, 1, Qt::AlignBottom);
    grid->addWidget(hint, 1, 1, Qt::AlignTop);
    grid->setColumnStretch(1, 1);
    button->setStyleSheet(QStringLiteral(
        "QPushButton { min-width: 310px; min-height: 70px; padding: 0; background: white; border: 1px solid #d4dfeb; border-radius: 9px; }"
        "QPushButton[compact=true] { min-width: 218px; min-height: 54px; }"
        "QPushButton:hover, QPushButton:focus { background: #f6faff; border-color: #6695e5; }"
        "QPushButton:checked { background: #eef5ff; border: 2px solid #2563eb; }"
        "QLabel { background: transparent; color: #52647a; font-size: 12px; }"
        "QLabel#methodTitle { color: #142b49; font-weight: 600; font-size: 15px; }"
        "QPushButton[compact=true] QLabel#methodTitle { font-size: 13px; }"));
    return button;
}
} // namespace LayoutMethods

LayoutDialog::LayoutDialog(const LayoutOptions &initial, bool hasEditorSource,
                           const QString &editorPath, QWidget *parent)
    : QDialog(parent), settings(initial), hasEditor(hasEditorSource)
{
    setWindowTitle(tr("Place & Route"));
    setObjectName("layoutDialog");
    setStyleSheet(QStringLiteral(
        "QDialog#layoutDialog { background: #f5f8fc; }"
        "QWidget#methodPanel { background: white; border: 1px solid #dbe3ed; border-radius: 9px; }"
        "QStackedWidget, QStackedWidget > QWidget, QLabel, QCheckBox, QRadioButton { background: transparent; }"
        "QLabel#heading { color: #142b49; font-size: 18px; font-weight: 600; }"
        "QLabel#description { color: #52647a; }"
        "QTabBar#circuitFamily::tab { min-width: 90px; padding: 8px 5px; background: #e7edf5; color: #52647a; border: none; border-radius: 6px; }"
        "QTabBar#circuitFamily::tab:selected { background: #1d4ed8; color: white; font-weight: 600; }"
        "QRadioButton::indicator { width: 12px; height: 12px; border: 1px solid #94a3b8; border-radius: 7px; background: white; }"
        "QRadioButton::indicator:checked { width: 6px; height: 6px; border: 4px solid #2563eb; }"
        "QCheckBox::indicator { width: 15px; height: 15px; background: white; border: 1px solid #a7b7c9; border-radius: 4px; }"
        "QCheckBox::indicator:checked { background: #2563eb; border-color: #2563eb; image: url(:/checked.svg); }"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 18, 20, 16);
    outer->setSpacing(16);
    auto *input = new QHBoxLayout;
    input->addWidget(new QLabel(tr("Verilog source"), this));
    source = new QComboBox(this);
    source->setObjectName("layoutSource");
    source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    if (hasEditorSource) {
        const QString name = QFileInfo(editorPath).fileName();
        source->addItem(name.isEmpty() ? tr("Current editor") : tr("Current editor · %1").arg(name));
        source->setItemData(0, tr("Use current text, including unsaved changes"), Qt::ToolTipRole);
    } else {
        source->addItem(tr("Choose a .v file…"));
    }
    source->setEnabled(hasEditor);
    input->addWidget(source, 1);
    auto *browse = new QPushButton(tr("Browse…"), this);
    browse->setAutoDefault(false);
    input->addWidget(browse);
    outer->addLayout(input);
    connect(browse, &QPushButton::clicked, this, [this, editorPath, hasEditorSource] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open Verilog"),
            QFileInfo(selectedFile().isEmpty() ? editorPath : selectedFile()).absolutePath(),
            tr("Verilog source (*.v)"));
        if (path.isEmpty()) return;
        const int index = hasEditorSource ? 1 : 0;
        if (source->count() == index) source->addItem(QString());
        source->setEnabled(true);
        source->setItemText(index, QFileInfo(path).fileName());
        source->setItemData(index, path);
        source->setItemData(index, path, Qt::ToolTipRole);
        source->setCurrentIndex(index);
        updateRunButton();
    });
    connect(source, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &LayoutDialog::updateRunButton);

    auto *body = new QHBoxLayout;
    body->setSpacing(16);
    auto *sidebar = new QVBoxLayout;
    sidebar->setSpacing(10);
    auto *family = new QTabBar(this);
    family->setObjectName("circuitFamily");
    family->setExpanding(true);
    family->setDrawBase(false);
    family->addTab(tr("Combinational"));
    family->addTab(tr("Sequential"));
    auto *lists = new QStackedWidget(this);
    sidebar->addWidget(family);
    sidebar->addWidget(lists, 1);
    body->addLayout(sidebar);
    // Keep each family's selection when switching tabs.
    QPushButton *fixedChoice = nullptr;
    const auto addMethods = [&](const auto &methods) {
        auto *page = new QWidget(lists);
        const int index = lists->addWidget(page);
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        auto *group = new QButtonGroup(page);
        for (auto method : methods) {
            auto *choice = LayoutMethods::button(method, page);
            if (method == LayoutMethod::Fixed2DDWave) fixedChoice = choice;
            choice->setCheckable(true);
            group->addButton(choice, static_cast<int>(method));
            if (method == methods.front() || method == settings.method) choice->setChecked(true);
            layout->addWidget(choice, 1);
            connect(choice, &QPushButton::clicked, this, [this, family, index, method] {
                if (family->currentIndex() == index) selectMethod(method);
                else family->setCurrentIndex(index);
            });
        }
        connect(family, &QTabBar::currentChanged, this, [this, index, group](int current) {
            if (current == index) selectMethod(static_cast<LayoutMethod>(group->checkedId()));
        });
        return layout;
    };
    addMethods(LayoutMethods::combinational);
    auto *sequential = addMethods(LayoutMethods::sequential);
    auto *guide = new QLabel(tr("For single-clock RTL, leave pairs blank. Yosys extracts only the logic driving register D inputs.\n\n"
                                "For cut netlists, auto-detect finds d:q and d0:q0. "
                                "Separate custom pairs with commas."), lists);
    guide->setWordWrap(true);
    guide->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    guide->setStyleSheet("color: #52647a; background: #eaf1fb; border-radius: 8px; padding: 12px;");
    sequential->addWidget(guide);
    connect(family, &QTabBar::currentChanged, lists, &QStackedWidget::setCurrentIndex);

    auto *panel = new QWidget(this);
    panel->setObjectName("methodPanel");
    panel->setMinimumWidth(390);
    auto *right = new QVBoxLayout(panel);
    right->setContentsMargins(20, 18, 20, 18);
    right->setSpacing(10);
    heading = new QLabel(panel);
    heading->setObjectName("heading");
    heading->setWordWrap(true);
    description = new QLabel(panel);
    description->setObjectName("description");
    description->setWordWrap(true);
    right->addWidget(heading);
    right->addWidget(description);
    pages = new QStackedWidget(panel);
    pages->addWidget(searchPage = searchOptions());
    pages->addWidget(heuristicPage = heuristicOptions(fixedChoice));
    pages->addWidget(fixedPage = fixedClockOptions());
    pages->addWidget(sequentialPage = sequentialOptions());
    right->addWidget(pages, 1);
    body->addWidget(panel, 1);
    outer->addLayout(body, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    runButton = buttons->addButton(tr("Run layout"), QDialogButtonBox::AcceptRole);
    runButton->setObjectName("runLayout");
    runButton->setStyleSheet(QStringLiteral(
        "QPushButton:enabled { background: #2563eb; border-color: #2563eb; color: white; font-weight: 600; }"
        "QPushButton:hover { background: #1d4ed8; }"));
    runButton->setDefault(true);
    runButton->setMinimumWidth(126);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *footer = new QHBoxLayout;
    validationError = new QLabel(this);
    validationError->setObjectName("layoutValidationError");
    validationError->setStyleSheet("color: #ae351c;");
    validationError->setWordWrap(true);
    validationError->setTextFormat(Qt::PlainText);
    footer->addWidget(validationError, 1);
    footer->addWidget(buttons);
    outer->addLayout(footer);
    if (initial.method == LayoutMethod::RegisterCut || initial.method == LayoutMethod::CyclicFeedback)
        family->setCurrentIndex(1);
    else
        selectMethod(initial.method);
    resize(820, 570);
}

LayoutDialog::~LayoutDialog()
{
    // QProcess can emit a final error during destruction, after the labels
    // it updates have been deleted by the dialog.
    if (probe && probe->state() != QProcess::NotRunning) {
        probe->disconnect(this);
        probe->kill();
        probe->waitForFinished(1000);
    }
}

QString LayoutDialog::selectedFile() const
{
    return source->currentData().toString();
}

void LayoutDialog::updateRunButton()
{
    const bool hasInput = hasEditor || !selectedFile().isEmpty();
    source->setToolTip(source->currentData(Qt::ToolTipRole).toString());
    const QString issue = pages->currentWidget() == sequentialPage
        ? SequentialLayout::validate(settings) : QString();
    validationError->setText(issue);
    runButton->setEnabled(hasInput && issue.isEmpty()
                          && (pages->currentWidget() != fixedPage || backendReady));
}

void LayoutDialog::selectMethod(LayoutMethod method)
{
    settings.method = method;
    heading->setText(LayoutMethods::title(method));
    description->setText(LayoutMethods::description(method));
    const bool feedback = method == LayoutMethod::CyclicFeedback;
    if (feedback || method == LayoutMethod::RegisterCut) {
        const QSignalBlocker block(sequentialSpacing);
        sequentialSpacing->setValue(feedback ? settings.feedbackSpacing : settings.cutSpacing);
        sequentialClock->setCurrentIndex(feedback ? 1 : 0);
        feedbackOptions->setVisible(feedback);
        pages->setCurrentWidget(sequentialPage);
    } else if (method == LayoutMethod::Fixed2DDWave || method == LayoutMethod::MaxCompaction2DDWave) {
        pages->setCurrentWidget(fixedPage);
        if (!probe) checkBackend();
    } else {
        pages->setCurrentWidget(method == LayoutMethod::Heuristic ? heuristicPage : searchPage);
    }
    updateRunButton();
}

namespace {
QSpinBox *integerInput(QWidget *parent, int minimum, int maximum, int value)
{
    auto *input = new QSpinBox(parent);
    input->setRange(minimum, maximum);
    input->setValue(value);
    return input;
}
}

QWidget *LayoutDialog::searchOptions()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setContentsMargins(0, 10, 0, 0);
    form->setVerticalSpacing(12);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *phases = new QComboBox(page);
    phases->addItem(tr("4 phases"), 4);
    phases->addItem(tr("3 phases"), 3);
    phases->setCurrentIndex(phases->findData(settings.phaseCount));
    auto *attempts = integerInput(page, 8, 600, settings.maxAttempts);
    attempts->setSingleStep(8);
    auto *budget = integerInput(page, 1, 3600, static_cast<int>(settings.timeBudgetSeconds));
    budget->setSuffix(tr(" s"));
    form->addRow(tr("Clock cycle"), phases);
    form->addRow(tr("Search attempts"), attempts);
    form->addRow(tr("Time budget"), budget);
    connect(phases, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, phases] { settings.phaseCount = phases->currentData().toInt(); });
    connect(attempts, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { settings.maxAttempts = n; });
    connect(budget, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { settings.timeBudgetSeconds = n; });
    return page;
}

QWidget *LayoutDialog::sequentialOptions()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setContentsMargins(0, 4, 0, 0);
    form->setVerticalSpacing(9);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *states = new QLineEdit(settings.statePairs, page);
    states->setObjectName("statePairs");
    states->setPlaceholderText(tr("Auto-detect"));
    states->setToolTip(tr("Each pair connects a next-state output D to a state input Q. Separate pairs with commas."));
    form->addRow(tr("State pairs (D:Q)"), states);
    connect(states, &QLineEdit::textChanged, this, [this](const QString &text) {
        settings.statePairs = text;
        updateRunButton();
    });

    auto *intervals = new QLineEdit(settings.iiCandidates, page);
    intervals->setObjectName("iiCandidates");
    intervals->setPlaceholderText(tr("4,8,12,16"));
    intervals->setToolTip(tr("Initiation intervals in clock epochs. Enter positive multiples of four separated by commas."));
    form->addRow(tr("II candidates (×4)"), intervals);
    connect(intervals, &QLineEdit::textChanged, this, [this](const QString &text) {
        settings.iiCandidates = text;
        updateRunButton();
    });

    sequentialClock = new QStackedWidget(page);
    sequentialClock->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *freeClock = new QLabel(tr("Free · 4 phases"), sequentialClock);
    freeClock->setIndent(9);
    sequentialClock->addWidget(freeClock);
    auto *clock = new QComboBox(sequentialClock);
    clock->setObjectName("sequentialClock");
    clock->addItem(tr("Free · 4 phases"), false);
    clock->addItem(tr("USE · 4 phases"), true);
    clock->setCurrentIndex(clock->findData(settings.useFixedClock));
    sequentialClock->addWidget(clock);
    form->addRow(tr("Clock scheme"), sequentialClock);
    connect(clock, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, clock] { settings.useFixedClock = clock->currentData().toBool(); });

    auto *limit = integerInput(page, 1, 4, settings.maxSamePhase);
    limit->setObjectName("maxSamePhase");
    limit->setToolTip(tr("Maximum consecutive tiles with the same phase along a route."));
    form->addRow(tr("Same-phase limit"), limit);
    connect(limit, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        settings.maxSamePhase = value;
        updateRunButton();
    });

    sequentialSpacing = integerInput(page, 2, 99999, settings.cutSpacing);
    sequentialSpacing->setObjectName("sequentialSpacing");
    sequentialSpacing->setSuffix(tr(" tiles"));
    form->addRow(tr("Gate spacing"), sequentialSpacing);
    connect(sequentialSpacing, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (settings.method == LayoutMethod::CyclicFeedback) settings.feedbackSpacing = value;
        else settings.cutSpacing = value;
        updateRunButton();
    });

    feedbackOptions = new QWidget(page);
    feedbackOptions->setObjectName("feedbackOptions");
    feedbackOptions->setStyleSheet("QWidget#feedbackOptions { background: transparent; }");
    auto *checks = new QVBoxLayout(feedbackOptions);
    checks->setContentsMargins(0, 0, 0, 0);
    auto *seed = new QCheckBox(tr("Try feedback-aware placements"), feedbackOptions);
    seed->setObjectName("feedbackPlacementSeeds");
    seed->setChecked(settings.feedbackPlacementSeeds);
    connect(seed, &QCheckBox::toggled, this, [this](bool on) { settings.feedbackPlacementSeeds = on; });
    checks->addWidget(seed);
    auto *align = new QCheckBox(tr("Align state outputs to the same epoch"), feedbackOptions);
    align->setObjectName("alignStateOutputs");
    align->setChecked(settings.alignStateOutputs);
    connect(align, &QCheckBox::toggled, this, [this](bool on) { settings.alignStateOutputs = on; });
    checks->addWidget(align);
    form->addRow(feedbackOptions);
    return page;
}

QWidget *LayoutDialog::heuristicOptions(QPushButton *fixedChoice)
{
    auto *page = new QWidget;
    auto *grid = new QGridLayout(page);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(10);
    auto *schemes = new QButtonGroup(page);
    const QStringList names = {"USE", "RES", "2DDWave"};
    const QStringList images = {":/use.svg", ":/res.svg", ":/2dd.svg"};
    auto *shortcut = new QLabel(tr("For layered graph drawing, <a href=\"lgd\">switch to %1</a>.")
                               .arg(LayoutMethods::title(LayoutMethod::Fixed2DDWave)), page);
    shortcut->setObjectName("lgdShortcut");
    shortcut->setWordWrap(true);
    shortcut->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(shortcut, &QLabel::linkActivated, fixedChoice, &QPushButton::click);
    auto *row = new QHBoxLayout;
    for (int i = 0; i < names.size(); ++i) {
        auto *scheme = new QToolButton(page);
        scheme->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        scheme->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        scheme->setText(names.at(i));
        scheme->setIcon(QIcon(images.at(i)));
        scheme->setIconSize(QSize(48, 48));
        scheme->setMinimumHeight(scheme->iconSize().height() + scheme->fontMetrics().height() + 14);
        scheme->setCheckable(true);
        if (names.at(i) == "2DDWave") {
            scheme->setToolTip(tr("Run GA+A* on the 2DDWave clock grid."));
            shortcut->setVisible(settings.clockScheme == names.at(i));
            connect(scheme, &QToolButton::toggled, shortcut, &QLabel::setVisible);
        }
        scheme->setChecked(settings.clockScheme == names.at(i));
        schemes->addButton(scheme);
        row->addWidget(scheme);
        connect(scheme, &QToolButton::clicked, this, [this, scheme] { settings.clockScheme = scheme->text(); });
    }
    grid->addLayout(row, 0, 0, 1, 2);
    grid->addWidget(shortcut, 1, 0, 1, 2);

    auto *mode = new QHBoxLayout;
    mode->setSpacing(18);
    mode->addWidget(new QLabel(tr("Grid size"), page));
    auto *automatic = new QRadioButton(tr("Automatic"), page);
    auto *manual = new QRadioButton(tr("Manual"), page);
    automatic->setObjectName("automaticGrid");
    manual->setObjectName("manualGrid");
    automatic->setChecked(settings.automaticGrid);
    manual->setChecked(!settings.automaticGrid);
    mode->addWidget(automatic);
    mode->addWidget(manual);
    mode->addStretch();
    grid->addLayout(mode, 2, 0, 1, 2);

    auto *fields = new QStackedWidget(page);
    fields->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const auto addGridPage = [fields] {
        auto *panel = new QWidget;
        auto *layout = new QGridLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setColumnStretch(0, 1);
        layout->setColumnStretch(1, 1);
        fields->addWidget(panel);
        return layout;
    };
    const auto field = [this](QGridLayout *layout, int row, int column, const QString &label,
                              int &value, int minimum, int maximum = 99999) {
        auto *input = integerInput(layout->parentWidget(), minimum, maximum, value);
        auto *name = new QLabel(label, layout->parentWidget());
        name->setBuddy(input);
        layout->addWidget(name, row, column);
        layout->addWidget(input, row + 1, column);
        connect(input, QOverload<int>::of(&QSpinBox::valueChanged), this, [&value](int n) { value = n; });
        return input;
    };
    auto *search = addGridPage();
    auto *goal = new QComboBox(search->parentWidget());
    goal->setObjectName("gridGoal");
    goal->addItem(tr("Minimize area"), false);
    goal->addItem(tr("First legal layout"), true);
    goal->setCurrentIndex(goal->findData(settings.firstFeasible));
    connect(goal, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, goal] { settings.firstFeasible = goal->currentData().toBool(); });
    auto *goalLabel = new QLabel(tr("Search goal"), search->parentWidget());
    goalLabel->setBuddy(goal);
    search->addWidget(goalLabel, 0, 0);
    search->addWidget(goal, 1, 0);
    auto *budget = field(search, 0, 1, tr("Time budget"), settings.gridBudgetSeconds, 1, 3600);
    budget->setObjectName("gridBudgetSeconds");
    budget->setSuffix(tr(" s"));

    auto *dimensions = addGridPage();
    field(dimensions, 0, 0, tr("Grid width"), settings.width, 1)->setObjectName("gridWidth");
    field(dimensions, 0, 1, tr("Grid height"), settings.height, 1)->setObjectName("gridHeight");
    fields->setCurrentIndex(settings.automaticGrid ? 0 : 1);
    connect(automatic, &QRadioButton::toggled, this, [this, fields](bool checked) {
        settings.automaticGrid = checked;
        fields->setCurrentIndex(checked ? 0 : 1);
    });
    grid->addWidget(fields, 3, 0, 1, 2);
    field(grid, 4, 0, tr("Generations"), settings.generations, 1);
    field(grid, 4, 1, tr("Population"), settings.population, 2);
    grid->setRowStretch(6, 1);
    return page;
}

QWidget *LayoutDialog::fixedClockOptions()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(10);
    backendStatus = new QLabel(page);
    backendStatus->setObjectName("backendStatus");
    backendStatus->setWordWrap(true);
    backendStatus->setTextFormat(Qt::PlainText);
    backendStatus->setMargin(9);
    backendStatus->setMinimumHeight(backendStatus->fontMetrics().height() + 18);
    layout->addWidget(backendStatus);
    auto *exports = new QLabel(tr("Optional exports"), page);
    exports->setStyleSheet("font-weight: 600; color: #142b49; padding-top: 6px;");
    layout->addWidget(exports);
    const auto addExport = [this, page, layout](const QString &text, bool &value) {
        auto *check = new QCheckBox(text, page);
        check->setChecked(value);
        connect(check, &QCheckBox::toggled, this, [&value](bool on) { value = on; });
        layout->addWidget(check);
    };
    addExport(tr("Circuit diagrams (SVG)"), settings.generateVisualizations);
    addExport(tr("Final clock layout (LaTeX)"), settings.generateLatex);
    addExport(tr("Intermediate layouts (TeX)"), settings.generateStageSnapshots);
    layout->addStretch();
    return page;
}

void LayoutDialog::checkBackend()
{
    probe = new QProcess(this);
    const auto finish = [this](bool ready, const QString &text) {
        backendReady = ready;
        backendStatus->setStyleSheet(ready
            ? "color: #116552; background: #e6f7f1; border-radius: 6px;"
            : "color: #92400e; background: #fff4de; border-radius: 6px;");
        backendStatus->setText(text);
        backendStatus->updateGeometry();
        updateRunButton();
    };
    if (!VerilogHandler::configureFixedClockProcess(*probe)) {
        finish(false, tr("2DDWave backend missing. Set IFCN_LAYOUT_ROOT to the layout backend directory."));
        return;
    }

    backendStatus->setText(tr("Checking Python and iFCN_Lab…"));
    backendStatus->setToolTip(probe->program());
    connect(probe, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false, tr("Cannot start Python. Check IFCN_LAYOUT_PYTHON."));
    });
    connect(probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, finish](int code, QProcess::ExitStatus status) {
        if (code == 0 && status == QProcess::NormalExit) {
            finish(true, tr("Python backend ready · iFCN_Lab"));
        } else {
            const QString error = QString::fromLocal8Bit(probe->readAllStandardError()).trimmed();
            backendStatus->setToolTip(probe->program() + "\n" + error);
            finish(false, error.contains("iFCN_Lab")
                ? tr("Build iFCN_Lab with IFCN_BUILD_LAYOUT_BINDINGS=ON or set IFCN_LAYOUT_BINDINGS_DIR.")
                : tr("Check the Python dependencies. %1").arg(error.section('\n', -1).left(100)));
        }
    });
    probe->setArguments({"-B", "-c", "from lib import iFCN_Lab; from src.normalGraphDraw import NormalGraphDraw"});
    probe->start();
    QTimer::singleShot(15000, probe, [this] {
        if (probe->state() == QProcess::Running) probe->kill();
    });
}
